#include "editor.h"
#include "facedetections_artifact_utils.h"
#include "editor_effect_presets.h"
#include "history_tab.h"
#include "mask_tab.h"
#include "processing_job_docker.h"
#include "playback_debug.h"
#include "processing_job_manifest.h"
#include "speakers_table.h"
#include "transform_skip_aware_timing.h"

#include <QColorDialog>
#include <QCheckBox>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextCursor>
#include <QVBoxLayout>

#include <algorithm>

using namespace editor;

namespace {

bool inspectorTabRefreshIsHeavyDuringPlayback(const QString& tabName)
{
    const QString normalized = tabName.trimmed();
    return normalized.compare(QStringLiteral("Transcript"), Qt::CaseInsensitive) == 0 ||
           normalized.compare(QStringLiteral("Speakers"), Qt::CaseInsensitive) == 0;
}

QString jobInputLabel(const QJsonObject& manifest)
{
    const QString inputPath =
        manifest.value(QStringLiteral("input")).toObject().value(QStringLiteral("path")).toString();
    return QFileInfo(inputPath).fileName().isEmpty()
        ? inputPath
        : QFileInfo(inputPath).fileName();
}

QString jobProcessLabel(const QJsonObject& manifest)
{
    const QJsonObject process = manifest.value(QStringLiteral("process")).toObject();
    const QJsonObject docker = process.value(QStringLiteral("docker")).toObject();
    const QString containerName = docker.value(QStringLiteral("container_name")).toString();
    if (!containerName.isEmpty()) {
        return QStringLiteral("Docker %1").arg(containerName);
    }
    const QString legacyContainerName = manifest.value(QStringLiteral("docker_container_name")).toString();
    if (!legacyContainerName.isEmpty()) {
        return QStringLiteral("Docker %1").arg(legacyContainerName);
    }
    const QJsonValue pidValue = manifest.value(QStringLiteral("pid"));
    if (pidValue.isDouble()) {
        return QStringLiteral("PID %1").arg(pidValue.toVariant().toLongLong());
    }
    if (manifest.contains(QStringLiteral("exit_code"))) {
        return QStringLiteral("exit %1").arg(manifest.value(QStringLiteral("exit_code")).toInt());
    }
    const QString pauseReason = manifest.value(QStringLiteral("pause_reason")).toString();
    if (!pauseReason.isEmpty()) {
        return pauseReason;
    }
    return QString();
}

bool manifestReferencesDockerProcess(const QJsonObject& manifest)
{
    const QJsonObject process = manifest.value(QStringLiteral("process")).toObject();
    if (process.value(QStringLiteral("type")).toString()
            .compare(QStringLiteral("docker"), Qt::CaseInsensitive) == 0) {
        return true;
    }
    if (!process.value(QStringLiteral("docker")).toObject().isEmpty()) {
        return true;
    }
    return !manifest.value(QStringLiteral("docker_container_name")).toString().trimmed().isEmpty();
}

QString jobStatusLabel(const QJsonObject& manifest,
                       const jcut::jobs::DockerContainerInfo* container)
{
    if (container) {
        return jcut::jobs::dockerContainerIsRunning(*container)
            ? QStringLiteral("running")
            : container->status;
    }
    const QString status = manifest.value(QStringLiteral("status")).toString();
    if (status.compare(QStringLiteral("running"), Qt::CaseInsensitive) == 0 &&
        manifestReferencesDockerProcess(manifest)) {
        return QStringLiteral("stale");
    }
    return status;
}

QString jobProcessLabel(const QJsonObject& manifest,
                        const jcut::jobs::DockerContainerInfo* container)
{
    if (container) {
        const QString name = jcut::jobs::dockerContainerIdentifier(*container);
        return container->status.isEmpty()
            ? QStringLiteral("Docker %1").arg(name)
            : QStringLiteral("Docker %1 (%2)").arg(name, container->status);
    }
    return jobProcessLabel(manifest);
}

QString dockerOperationLabel(const jcut::jobs::DockerContainerInfo& container)
{
    const QString labeled =
        container.labels.value(QStringLiteral("jcut.operation")).toString().trimmed();
    if (!labeled.isEmpty()) return labeled;
    if (container.image.startsWith(QStringLiteral("jcut-birefnet"), Qt::CaseInsensitive) ||
        container.command.contains(QStringLiteral("birefnet_run.py"), Qt::CaseInsensitive)) {
        return QStringLiteral("birefnet");
    }
    if (container.image.startsWith(QStringLiteral("sam3"), Qt::CaseInsensitive) ||
        container.command.contains(QStringLiteral("sam3_run.py"), Qt::CaseInsensitive)) {
        return QStringLiteral("sam3");
    }
    return QStringLiteral("jcut");
}

QString dockerJobRootLabel(const jcut::jobs::DockerContainerInfo& container)
{
    const QString labeled =
        container.labels.value(QStringLiteral("jcut.job_root")).toString().trimmed();
    if (!labeled.isEmpty()) return labeled;
    return container.mounts.value(QStringLiteral("/job")).toString().trimmed();
}

QJsonObject manifestWithDockerProcess(const QJsonObject& manifest,
                                      const jcut::jobs::DockerContainerInfo& container)
{
    QJsonObject patched = manifest;
    QJsonObject process = patched.value(QStringLiteral("process")).toObject();
    QJsonObject docker = process.value(QStringLiteral("docker")).toObject();
    docker.insert(QStringLiteral("container_id"), container.id);
    docker.insert(QStringLiteral("container_name"), container.name);
    docker.insert(QStringLiteral("image"), container.image);
    docker.insert(QStringLiteral("status"), container.status);
    process.insert(QStringLiteral("type"), QStringLiteral("docker"));
    process.insert(QStringLiteral("docker"), docker);
    patched.insert(QStringLiteral("process"), process);
    patched.insert(QStringLiteral("docker_container_name"), container.name);
    return patched;
}

bool canResumeSamJob(const QJsonObject& manifest, bool hasDockerContainer)
{
    if (hasDockerContainer) {
        return false;
    }
    if (manifest.value(QStringLiteral("operation")).toString()
            .compare(QStringLiteral("sam3"), Qt::CaseInsensitive) != 0) {
        return false;
    }
    const QString status = manifest.value(QStringLiteral("status")).toString();
    if (status.compare(QStringLiteral("completed"), Qt::CaseInsensitive) == 0) {
        return false;
    }
    return !manifest.value(QStringLiteral("command")).toArray().isEmpty();
}

void addManifestPath(QStringList* paths, QSet<QString>* seen, const QString& path)
{
    const QString absolute = QFileInfo(path).absoluteFilePath();
    if (absolute.isEmpty() || seen->contains(absolute) || !QFileInfo::exists(absolute)) {
        return;
    }
    seen->insert(absolute);
    paths->append(absolute);
}

void addManifestDir(QStringList* paths, QSet<QString>* seen, const QString& dirPath)
{
    const QDir dir(dirPath);
    if (!dir.exists()) {
        return;
    }
    QDirIterator it(dir.absolutePath(),
                    QStringList{QStringLiteral("manifest.json")},
                    QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        addManifestPath(paths, seen, it.next());
    }
}

const TimelineClip* sourceClipForSelectedMaskMatte(const TimelineWidget* timeline)
{
    if (!timeline) {
        return nullptr;
    }
    const TimelineClip* selected = timeline->selectedClip();
    if (!selected || selected->clipRole != ClipRole::MaskMatte) {
        return selected;
    }
    return clipSelectionContext(selected, timeline->clips()).owner();
}

const TimelineClip* transcriptOwnerForSelection(const TimelineWidget* timeline)
{
    if (!timeline) {
        return nullptr;
    }
    const TimelineClip* selected = timeline->selectedClip();
    if (!selected ||
        (selected->clipRole != ClipRole::SpeakerTitle &&
         selected->clipRole != ClipRole::TranscriptSubtitle)) {
        return selected;
    }
    return clipSelectionContext(selected, timeline->clips()).owner();
}

QString sourceClipIdForSelectedMaskMatte(const TimelineWidget* timeline)
{
    const TimelineClip* clip = sourceClipForSelectedMaskMatte(timeline);
    return clip ? clip->id : QString();
}

bool updateClipAndNormalizeMaskMattes(
    TimelineWidget* timeline,
    const QString& clipId,
    const std::function<void(TimelineClip&)>& updater)
{
    if (!timeline || !timeline->updateClipById(clipId, updater)) {
        return false;
    }
    QVector<TimelineClip> clips = timeline->clips();
    if (normalizeMaskMatteClips(clips)) {
        timeline->setClips(clips);
    }
    return true;
}

} // namespace

void EditorWindow::resumeSamProcessingJob(const QString& manifestPath)
{
    QJsonObject manifest;
    QString error;
    if (!jcut::jobs::readManifest(manifestPath, &manifest, &error)) {
        QMessageBox::warning(this,
                             QStringLiteral("Resume SAM3 Job"),
                             QStringLiteral("Could not read job manifest:\n%1").arg(error));
        return;
    }
    if (!canResumeSamJob(manifest, false)) {
        QMessageBox::information(this,
                                 QStringLiteral("Resume SAM3 Job"),
                                 QStringLiteral("This job is not resumable from the Jobs tab."));
        return;
    }

    const QJsonArray commandArray = manifest.value(QStringLiteral("command")).toArray();
    QStringList command;
    command.reserve(commandArray.size());
    for (const QJsonValue& value : commandArray) {
        command.push_back(value.toString());
    }
    if (command.isEmpty() || command.first().trimmed().isEmpty()) {
        QMessageBox::warning(this,
                             QStringLiteral("Resume SAM3 Job"),
                             QStringLiteral("The job manifest does not contain a launch command."));
        return;
    }

    const QJsonObject artifacts = manifest.value(QStringLiteral("artifacts")).toObject();
    const QJsonObject parameters = manifest.value(QStringLiteral("parameters")).toObject();
    const QString jobRoot = manifest.value(QStringLiteral("job_root")).toString(
        artifacts.value(QStringLiteral("job_root")).toString());
    const QString modelCache = artifacts.value(QStringLiteral("model_cache")).toString();
    const QString runtimeCache = artifacts.value(QStringLiteral("runtime_cache")).toString();
    if (jobRoot.trimmed().isEmpty()) {
        QMessageBox::warning(this,
                             QStringLiteral("Resume SAM3 Job"),
                             QStringLiteral("The job manifest does not contain a SAM3 job root."));
        return;
    }

    QDir().mkpath(jobRoot);
    const QString logPath = QDir(jobRoot).absoluteFilePath(
        QStringLiteral("resume_%1.log")
            .arg(QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd_HHmmss"))));

    QProcess process;
    process.setProgram(command.takeFirst());
    process.setArguments(command);
    process.setWorkingDirectory(QDir::currentPath());
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("SAM3_JOB_DIR"), QFileInfo(jobRoot).absoluteFilePath());
    if (!modelCache.trimmed().isEmpty()) {
        env.insert(QStringLiteral("SAM3_MODEL_CACHE"), QFileInfo(modelCache).absoluteFilePath());
    }
    if (!runtimeCache.trimmed().isEmpty()) {
        env.insert(QStringLiteral("SAM3_RUNTIME_CACHE"), QFileInfo(runtimeCache).absoluteFilePath());
    }
    if (parameters.value(QStringLiteral("docker_root_mode")).toBool(false)) {
        env.insert(QStringLiteral("SAM3_DOCKER_RUN_AS_ROOT"), QStringLiteral("1"));
    }
    process.setProcessEnvironment(env);
    process.setStandardOutputFile(logPath, QIODevice::Append);
    process.setStandardErrorFile(logPath, QIODevice::Append);

    qint64 pid = 0;
    if (!process.startDetached(&pid)) {
        QMessageBox::warning(this,
                             QStringLiteral("Resume SAM3 Job"),
                             QStringLiteral("Failed to start the SAM3 resume process."));
        return;
    }

    jcut::jobs::updateManifestStatus(
        manifestPath,
        QStringLiteral("running"),
        QJsonObject{{QStringLiteral("resume_pid"), static_cast<qint64>(pid)},
                    {QStringLiteral("resume_log"), logPath},
                    {QStringLiteral("resume_started_at_utc"),
                     QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}},
        nullptr);
    refreshProcessingJobsTab();
}

void EditorWindow::refreshInspectorTabByName(const QString& tabName)
{
    const QString normalized = tabName.trimmed();
    auto profile = m_uiActionProfiler.scope(
        QStringLiteral("inspector.refresh_tab"),
        uiActionContext(normalized),
        QJsonObject{{QStringLiteral("tab"), normalized}});
    if (playbackActive() && inspectorTabRefreshIsHeavyDuringPlayback(normalized)) {
        profile.addDetail(QStringLiteral("skipped_reason"), QStringLiteral("heavy_during_playback"));
        return;
    }
    if (normalized.compare(QStringLiteral("Grade"), Qt::CaseInsensitive) == 0) {
        if (m_gradingTab) m_gradingTab->refresh();
    } else if (normalized.compare(QStringLiteral("Opacity"), Qt::CaseInsensitive) == 0) {
        if (m_opacityTab) m_opacityTab->refresh();
    } else if (normalized.compare(QStringLiteral("Effects"), Qt::CaseInsensitive) == 0) {
        if (m_effectsTab) m_effectsTab->refresh();
    } else if (normalized.compare(QStringLiteral("Masks"), Qt::CaseInsensitive) == 0) {
        if (m_maskTab) m_maskTab->refresh();
    } else if (normalized.compare(QStringLiteral("Corrections"), Qt::CaseInsensitive) == 0) {
        if (m_correctionsTab) m_correctionsTab->refresh();
    } else if (normalized.compare(QStringLiteral("Text"), Qt::CaseInsensitive) == 0) {
        if (m_titlesTab) m_titlesTab->refresh();
        if (m_transcriptTab) m_transcriptTab->refresh();
    } else if (normalized.compare(QStringLiteral("Sync"), Qt::CaseInsensitive) == 0) {
        if (m_syncTab) m_syncTab->refresh();
    } else if (normalized.compare(QStringLiteral("Transform"), Qt::CaseInsensitive) == 0 ||
               normalized.compare(QStringLiteral("Keyframes"), Qt::CaseInsensitive) == 0) {
        if (m_videoKeyframeTab) m_videoKeyframeTab->refresh();
    } else if (normalized.compare(QStringLiteral("Warp"), Qt::CaseInsensitive) == 0) {
        if (m_warpKeyframeTab) m_warpKeyframeTab->refresh();
    } else if (normalized.compare(QStringLiteral("Transcript"), Qt::CaseInsensitive) == 0) {
        if (m_transcriptTab) m_transcriptTab->refresh();
    } else if (normalized.compare(QStringLiteral("Speakers"), Qt::CaseInsensitive) == 0) {
        if (m_speakersTab) m_speakersTab->refresh();
        if (m_speakerTranscriptTab) m_speakerTranscriptTab->refresh();
    } else if (normalized.compare(QStringLiteral("Properties"), Qt::CaseInsensitive) == 0) {
        if (m_propertiesTab) m_propertiesTab->refresh();
    } else if (normalized.compare(QStringLiteral("Clips"), Qt::CaseInsensitive) == 0) {
        if (m_clipsTab) m_clipsTab->refresh();
    } else if (normalized.compare(QStringLiteral("History"), Qt::CaseInsensitive) == 0) {
        if (m_historyTab) m_historyTab->refresh();
    } else if (normalized.compare(QStringLiteral("Tracks"), Qt::CaseInsensitive) == 0) {
        if (m_tracksTab) m_tracksTab->refresh();
    } else if (normalized.compare(QStringLiteral("Audio"), Qt::CaseInsensitive) == 0) {
        refreshAudioInspectorViews();
    } else if (normalized.compare(QStringLiteral("Jobs"), Qt::CaseInsensitive) == 0) {
        refreshProcessingJobsTab();
    } else if (normalized.compare(QStringLiteral("Output"), Qt::CaseInsensitive) == 0) {
        if (m_outputTab) m_outputTab->refresh();
    } else if (normalized.compare(QStringLiteral("Pipeline"), Qt::CaseInsensitive) == 0) {
        if (m_pipelineTab) m_pipelineTab->refresh();
    } else if (normalized.compare(QStringLiteral("System"), Qt::CaseInsensitive) == 0) {
        if (m_profileTab) m_profileTab->refresh();
    } else if (normalized.compare(QStringLiteral("Projects"), Qt::CaseInsensitive) == 0) {
        if (m_projectsTab) m_projectsTab->refresh();
    }
}

void EditorWindow::refreshProcessingJobsTab()
{
    if (!m_inspectorPane || !m_inspectorPane->processingJobsTable()) {
        return;
    }

    QStringList manifestPaths;
    QSet<QString> seenPaths;
    const QVector<TimelineClip> clips = m_timeline ? m_timeline->clips() : QVector<TimelineClip>{};
    if (m_explorerPane) {
        const QStringList explorerJobRoots{
            m_explorerPane->currentRootPath(),
            m_explorerPane->galleryPath(),
        };
        for (const QString& root : explorerJobRoots) {
            if (!root.trimmed().isEmpty()) {
                addManifestDir(&manifestPaths,
                               &seenPaths,
                               QDir(root).absoluteFilePath(QStringLiteral(".jcut_jobs")));
            }
        }
    }
    for (const TimelineClip& clip : clips) {
        const QString mediaPath = clip.filePath.trimmed();
        if (mediaPath.isEmpty()) {
            continue;
        }
        const QFileInfo mediaInfo(mediaPath);
        addManifestDir(&manifestPaths,
                       &seenPaths,
                       mediaInfo.dir().absoluteFilePath(QStringLiteral(".jcut_jobs")));
        addManifestPath(&manifestPaths,
                        &seenPaths,
                        QDir(facedetectionsClipSidecarDir(mediaPath, clip.id))
                            .absoluteFilePath(QStringLiteral("manifest.json")));
    }

    struct JobRow {
        QJsonObject manifest;
        QString manifestPath;
        QDateTime updated;
        jcut::jobs::DockerContainerInfo dockerContainer;
        bool hasDockerContainer = false;
    };
    QString dockerError;
    const QVector<jcut::jobs::DockerContainerInfo> dockerContainers =
        jcut::jobs::listDockerContainers(&dockerError);
    QVector<jcut::jobs::DockerContainerInfo> relatedDockerContainers;
    for (const jcut::jobs::DockerContainerInfo& container : dockerContainers) {
        if (jcut::jobs::dockerContainerIsRunning(container) &&
            jcut::jobs::dockerContainerIsJCutRelated(container)) {
            relatedDockerContainers.push_back(container);
        }
    }
    std::sort(relatedDockerContainers.begin(), relatedDockerContainers.end(),
              [](const auto& a, const auto& b) {
                  return jcut::jobs::dockerContainerIdentifier(a) <
                         jcut::jobs::dockerContainerIdentifier(b);
              });
    QVector<JobRow> rows;
    rows.reserve(manifestPaths.size());
    for (const QString& path : manifestPaths) {
        QJsonObject manifest;
        if (!jcut::jobs::readManifest(path, &manifest, nullptr) ||
            manifest.value(QStringLiteral("schema")).toString() != QStringLiteral("jcut_processing_job_v1")) {
            continue;
        }
        JobRow row{
            manifest,
            path,
            QDateTime::fromString(
                manifest.value(QStringLiteral("updated_at_utc")).toString(),
                Qt::ISODate),
        };
        if (const jcut::jobs::DockerContainerInfo* container =
                jcut::jobs::findDockerContainerForManifest(manifest, dockerContainers)) {
            row.dockerContainer = *container;
            row.hasDockerContainer = true;
            row.manifest = manifestWithDockerProcess(row.manifest, *container);
            if (jcut::jobs::dockerContainerIsRunning(*container)) {
                const QString manifestContainerName =
                    jcut::jobs::dockerContainerNameFromManifest(manifest);
                const bool manifestNeedsDockerPatch =
                    manifest.value(QStringLiteral("status")).toString() != QStringLiteral("running") ||
                    manifestContainerName != container->name ||
                    jcut::jobs::dockerContainerIdFromManifest(manifest) != container->id;
                if (manifestNeedsDockerPatch) {
                    jcut::jobs::updateManifestStatus(path, QStringLiteral("running"), row.manifest, nullptr);
                }
            }
        }
        rows.push_back(row);
    }
    std::sort(rows.begin(), rows.end(), [](const JobRow& a, const JobRow& b) {
        return a.updated > b.updated;
    });

    int runningCount = 0;
    int queuedCount = 0;
    for (const JobRow& row : rows) {
        const QString status = jobStatusLabel(
            row.manifest,
            row.hasDockerContainer ? &row.dockerContainer : nullptr);
        if (status.compare(QStringLiteral("running"), Qt::CaseInsensitive) == 0) {
            ++runningCount;
        } else if (status.compare(QStringLiteral("prepared"), Qt::CaseInsensitive) == 0 ||
                   status.compare(QStringLiteral("queued"), Qt::CaseInsensitive) == 0) {
            ++queuedCount;
        }
    }

    if (QLabel* label = m_inspectorPane->processingJobsSummaryLabel()) {
        QString text = QStringLiteral("%1 job(s) found. Running: %2. Queued/prepared: %3.")
                           .arg(rows.size())
                           .arg(runningCount)
                           .arg(queuedCount);
        if (!dockerError.isEmpty()) {
            text += QStringLiteral(" Docker unavailable: %1.").arg(dockerError);
        }
        label->setText(text);
    }

    QTableWidget* table = m_inspectorPane->processingJobsTable();
    QSignalBlocker blocker(table);
    table->clearContents();
    table->setRowCount(rows.size());

    for (int rowIndex = 0; rowIndex < rows.size(); ++rowIndex) {
        const JobRow& row = rows.at(rowIndex);
        const QJsonObject& manifest = row.manifest;
        const QString operation = manifest.value(QStringLiteral("operation")).toString();
        const QString status = jobStatusLabel(
            manifest,
            row.hasDockerContainer ? &row.dockerContainer : nullptr);
        const QString updated = row.updated.isValid()
            ? row.updated.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))
            : manifest.value(QStringLiteral("updated_at_utc")).toString();
        const QString process = jobProcessLabel(
            manifest,
            row.hasDockerContainer ? &row.dockerContainer : nullptr);

        const QStringList values{
            operation,
            status,
            jobInputLabel(manifest),
            updated,
            process,
            QDir::toNativeSeparators(row.manifestPath),
        };
        for (int col = 0; col < values.size(); ++col) {
            auto* item = new QTableWidgetItem(values.at(col));
            item->setToolTip(values.at(col));
            table->setItem(rowIndex, col, item);
        }
        auto* actionsWidget = new QWidget(table);
        auto* actionsLayout = new QHBoxLayout(actionsWidget);
        actionsLayout->setContentsMargins(0, 0, 0, 0);
        actionsLayout->setSpacing(6);

        auto* logButton = new QPushButton(QStringLiteral("Open Log"), actionsWidget);
        logButton->setObjectName(QStringLiteral("jobs.open_log"));
        logButton->setEnabled(row.hasDockerContainer);
        logButton->setToolTip(row.hasDockerContainer
                                  ? QStringLiteral("Open this job's Docker log.")
                                  : QStringLiteral("No Docker container was found for this job."));
        connect(logButton, &QPushButton::clicked, this, [this, manifestPath = row.manifestPath]() {
            showProcessingJobLog(manifestPath);
        });

        auto* resumeButton = new QPushButton(QStringLiteral("Resume"), actionsWidget);
        resumeButton->setObjectName(QStringLiteral("jobs.resume"));
        const bool resumeEnabled = canResumeSamJob(manifest, row.hasDockerContainer);
        resumeButton->setEnabled(resumeEnabled);
        resumeButton->setToolTip(resumeEnabled
                                     ? QStringLiteral("Resume this SAM3 job from existing outputs.")
                                     : QStringLiteral("This job cannot be resumed from here."));
        connect(resumeButton, &QPushButton::clicked, this, [this, manifestPath = row.manifestPath]() {
            resumeSamProcessingJob(manifestPath);
        });

        auto* killButton = new QPushButton(QStringLiteral("Kill Job"), actionsWidget);
        killButton->setObjectName(QStringLiteral("jobs.kill"));
        const bool killEnabled = row.hasDockerContainer &&
            jcut::jobs::dockerContainerIsRunning(row.dockerContainer) &&
            jcut::jobs::dockerContainerIsJCutRelated(row.dockerContainer);
        killButton->setEnabled(killEnabled);
        killButton->setToolTip(
            killEnabled
                ? QStringLiteral("Immediately terminate this job's JCut Docker container.")
                : QStringLiteral("No running JCut Docker container was found for this job."));
        connect(killButton, &QPushButton::clicked, this,
                [this,
                 identifier = jcut::jobs::dockerContainerIdentifier(row.dockerContainer),
                 manifestPath = row.manifestPath]() {
                    killProcessingDockerContainer(identifier, manifestPath);
                });

        actionsLayout->addWidget(logButton);
        actionsLayout->addWidget(resumeButton);
        actionsLayout->addWidget(killButton);
        actionsLayout->addStretch(1);
        table->setCellWidget(rowIndex, 6, actionsWidget);
    }

    if (QLabel* dockerLabel = m_inspectorPane->processingDockerSummaryLabel()) {
        dockerLabel->setText(
            relatedDockerContainers.isEmpty()
                ? QStringLiteral("No related Docker instances are running.")
                : QStringLiteral("%1 related JCut Docker instance(s) running.")
                      .arg(relatedDockerContainers.size()));
    }
    if (QTableWidget* dockerTable = m_inspectorPane->processingDockerTable()) {
        QSignalBlocker dockerBlocker(dockerTable);
        dockerTable->clearContents();
        dockerTable->setRowCount(relatedDockerContainers.size());
        for (int rowIndex = 0; rowIndex < relatedDockerContainers.size(); ++rowIndex) {
            const auto& container = relatedDockerContainers.at(rowIndex);
            const QString identifier =
                jcut::jobs::dockerContainerIdentifier(container);
            const QStringList values{
                dockerOperationLabel(container),
                identifier,
                container.image,
                container.status,
                QDir::toNativeSeparators(dockerJobRootLabel(container)),
            };
            for (int column = 0; column < values.size(); ++column) {
                auto* item = new QTableWidgetItem(values.at(column));
                item->setToolTip(values.at(column));
                dockerTable->setItem(rowIndex, column, item);
            }
            auto* killButton = new QPushButton(QStringLiteral("Kill"), dockerTable);
            killButton->setObjectName(QStringLiteral("jobs.docker.kill"));
            killButton->setToolTip(
                QStringLiteral("Immediately terminate this JCut Docker container."));
            connect(killButton, &QPushButton::clicked, this,
                    [this, identifier]() {
                        killProcessingDockerContainer(identifier);
                    });
            dockerTable->setCellWidget(rowIndex, 5, killButton);
        }
    }
}

void EditorWindow::killProcessingDockerContainer(const QString& identifier,
                                                 const QString& manifestPath)
{
    QString dockerError;
    const QVector<jcut::jobs::DockerContainerInfo> containers =
        jcut::jobs::listDockerContainers(&dockerError);
    const auto found = std::find_if(
        containers.cbegin(), containers.cend(), [&identifier](const auto& container) {
            return container.name.compare(identifier, Qt::CaseInsensitive) == 0 ||
                   container.id == identifier || container.id.startsWith(identifier);
        });
    if (found == containers.cend() ||
        !jcut::jobs::dockerContainerIsRunning(*found)) {
        QMessageBox::information(
            this, QStringLiteral("Kill Processing Job"),
            dockerError.isEmpty()
                ? QStringLiteral("The Docker container is no longer running.")
                : QStringLiteral("Could not refresh Docker state: %1").arg(dockerError));
        refreshProcessingJobsTab();
        return;
    }
    if (!jcut::jobs::dockerContainerIsJCutRelated(*found)) {
        QMessageBox::warning(
            this, QStringLiteral("Kill Processing Job"),
            QStringLiteral("JCut refused to terminate an unrelated Docker container."));
        return;
    }

    QMessageBox confirmation(QMessageBox::Warning,
                             QStringLiteral("Kill Processing Job"),
                             QStringLiteral("Immediately terminate Docker container %1?")
                                 .arg(identifier),
                             QMessageBox::NoButton,
                             this);
    confirmation.setObjectName(QStringLiteral("jobs.kill.confirmation"));
    auto* killButton = confirmation.addButton(
        QStringLiteral("Kill"), QMessageBox::DestructiveRole);
    killButton->setObjectName(QStringLiteral("jobs.kill.confirm"));
    auto* cancelButton = confirmation.addButton(
        QStringLiteral("Cancel"), QMessageBox::RejectRole);
    cancelButton->setObjectName(QStringLiteral("jobs.kill.cancel"));
    confirmation.setDefaultButton(cancelButton);
    confirmation.exec();
    if (confirmation.clickedButton() != killButton) return;

    if (!jcut::jobs::killDockerContainer(*found, &dockerError)) {
        QMessageBox::warning(
            this, QStringLiteral("Kill Processing Job"),
            QStringLiteral("Could not kill Docker container %1:\n%2")
                .arg(identifier, dockerError));
        refreshProcessingJobsTab();
        return;
    }
    if (!manifestPath.trimmed().isEmpty()) {
        jcut::jobs::updateManifestStatus(
            manifestPath,
            QStringLiteral("canceled"),
            QJsonObject{
                {QStringLiteral("termination_reason"), QStringLiteral("user_killed_from_jobs_tab")},
                {QStringLiteral("terminated_at_utc"),
                 QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
            },
            nullptr);
    }
    refreshProcessingJobsTab();
}

void EditorWindow::showProcessingJobLog(const QString& manifestPath)
{
    QJsonObject manifest;
    QString error;
    if (!jcut::jobs::readManifest(manifestPath, &manifest, &error)) {
        QMessageBox::warning(this,
                             QStringLiteral("Open Job Log"),
                             QStringLiteral("Could not read job manifest:\n%1").arg(error));
        return;
    }

    QString dockerError;
    const QVector<jcut::jobs::DockerContainerInfo> containers =
        jcut::jobs::listDockerContainers(&dockerError);
    const jcut::jobs::DockerContainerInfo* container =
        jcut::jobs::findDockerContainerForManifest(manifest, containers);
    if (!container) {
        QMessageBox::warning(this,
                             QStringLiteral("Open Job Log"),
                             dockerError.isEmpty()
                                 ? QStringLiteral("No Docker container was found for this job.")
                                 : QStringLiteral("No Docker container was found for this job.\n\nDocker: %1")
                                       .arg(dockerError));
        return;
    }

    const QString identifier = jcut::jobs::dockerContainerIdentifier(*container);
    auto* dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QStringLiteral("Job Log  %1").arg(identifier));
    dialog->resize(960, 620);

    auto* layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto* title = new QLabel(
        QStringLiteral("%1\n%2")
            .arg(QDir::toNativeSeparators(manifestPath),
                 QStringLiteral("docker logs %1%2")
                     .arg(jcut::jobs::dockerContainerIsRunning(*container)
                              ? QStringLiteral("-f ")
                              : QString(),
                          identifier)),
        dialog);
    title->setWordWrap(true);
    title->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(title);

    auto* output = new QPlainTextEdit(dialog);
    output->setReadOnly(true);
    output->setLineWrapMode(QPlainTextEdit::NoWrap);
    output->setStyleSheet(QStringLiteral(
        "QPlainTextEdit { background: #05080c; color: #d6e2ee; border: 1px solid #24303c; "
        "border-radius: 8px; font-family: monospace; font-size: 12px; }"));
    layout->addWidget(output, 1);

    auto* autoScrollBox = new QCheckBox(QStringLiteral("Auto-scroll"), dialog);
    autoScrollBox->setChecked(true);
    auto* closeButton = new QPushButton(QStringLiteral("Close"), dialog);
    auto* buttonRow = new QHBoxLayout;
    buttonRow->addWidget(autoScrollBox);
    buttonRow->addStretch(1);
    buttonRow->addWidget(closeButton);
    layout->addLayout(buttonRow);

    auto* process = new QProcess(dialog);
    process->setProcessChannelMode(QProcess::MergedChannels);
    const QString docker = QStandardPaths::findExecutable(QStringLiteral("docker"));
    if (docker.isEmpty()) {
        output->setPlainText(QStringLiteral("[process error] docker was not found in PATH\n"));
        process->deleteLater();
    } else {
        QStringList args{QStringLiteral("logs"), QStringLiteral("--tail=200")};
        if (jcut::jobs::dockerContainerIsRunning(*container)) {
            args << QStringLiteral("-f");
        }
        args << identifier;
        process->setProgram(docker);
        process->setArguments(args);
        const auto appendOutput = [output, autoScrollBox](QString text) {
            if (text.isEmpty()) {
                return;
            }
            text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
            if (autoScrollBox->isChecked()) {
                output->moveCursor(QTextCursor::End);
            }
            output->insertPlainText(text);
            if (autoScrollBox->isChecked()) {
                output->moveCursor(QTextCursor::End);
            }
        };
        connect(process, &QProcess::readyReadStandardOutput, dialog, [process, appendOutput]() {
            appendOutput(QString::fromLocal8Bit(process->readAllStandardOutput()));
        });
        connect(process, &QProcess::errorOccurred, dialog, [appendOutput](QProcess::ProcessError processError) {
            appendOutput(QStringLiteral("\n[process error] %1\n").arg(static_cast<int>(processError)));
        });
        connect(process,
                qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                dialog,
                [appendOutput](int exitCode, QProcess::ExitStatus exitStatus) {
                    appendOutput(QStringLiteral("\n[log stream finished] exitCode=%1 status=%2\n")
                                     .arg(exitCode)
                                     .arg(exitStatus == QProcess::NormalExit
                                              ? QStringLiteral("normal")
                                              : QStringLiteral("crashed")));
                });
        process->start();
    }

    connect(closeButton, &QPushButton::clicked, dialog, &QDialog::close);
    connect(dialog, &QDialog::finished, dialog, [process](int) {
        if (process && process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(1000);
        }
    });
    dialog->show();
}

void EditorWindow::refreshCurrentInspectorTab()
{
    QElapsedTimer timer;
    timer.start();
    if (!m_inspectorPane || !m_inspectorPane->tabs()) {
        return;
    }
    const int index = m_inspectorPane->tabs()->currentIndex();
    if (index < 0) {
        return;
    }
    refreshInspectorTabByName(m_inspectorPane->tabs()->tabText(index));
    const qint64 elapsedMs = timer.elapsed();
    m_lastInspectorRefreshDurationMs.store(elapsedMs);
    qint64 maxDuration = m_maxInspectorRefreshDurationMs.load();
    while (elapsedMs > maxDuration &&
           !m_maxInspectorRefreshDurationMs.compare_exchange_weak(maxDuration, elapsedMs)) {
    }
    if (elapsedMs >= m_slowSeekWarnThresholdMs) {
        m_inspectorRefreshSlowCount.fetch_add(1);
    }
}

void EditorWindow::scheduleDeferredInspectorRefresh(int delayMs)
{
    const int normalizedDelayMs = qBound(0, delayMs, 1000);
    m_deferredInspectorRefreshTimer.start(normalizedDelayMs);
}

void EditorWindow::syncAudioTabTimelineWaveforms()
{
    if (!m_timeline) {
        return;
    }

    bool audioTabActive = false;
    if (m_inspectorPane && m_inspectorPane->tabs()) {
        QTabWidget* tabs = m_inspectorPane->tabs();
        const int index = tabs->currentIndex();
        audioTabActive =
            index >= 0 &&
            tabs->tabText(index).compare(QStringLiteral("Audio"), Qt::CaseInsensitive) == 0;
    }
    m_timeline->setAudioTabWaveformsVisible(audioTabActive);
}

bool EditorWindow::anyClipTranscriptNormalizeEnabled() const
{
    if (!m_timeline) {
        return false;
    }
    for (const TimelineClip& clip : m_timeline->clips()) {
        if (!clip.hasAudio || !clip.audioEnabled || !clip.audioDynamicsSet) {
            continue;
        }
        const auto settings =
            jcut::audio::normalizedDynamicsSettingsCore(clip.audioDynamics);
        if (settings.transcriptNormalizeEnabled) {
            return true;
        }
    }
    return false;
}

void EditorWindow::refreshAudioDynamicsControlsForClip(
    const TimelineClip* clip)
{
    const bool hasAudioClip =
        clip && (clip->mediaType == ClipMediaType::Audio || clip->hasAudio);
    const bool controlsEnabled = hasAudioClip && m_featureAudioDynamicsTools;
    PreviewSurface::AudioDynamicsSettings settings;
    if (hasAudioClip && clip->audioDynamicsSet) {
        settings = jcut::audio::normalizedDynamicsSettingsCore(
            clip->audioDynamics);
    }
    m_previewAudioDynamics = settings;
    if (m_preview) {
        m_preview->setAudioDynamicsSettings(settings);
    }

    if (m_audioAmplifyEnabledCheckBox) {
        QSignalBlocker block(m_audioAmplifyEnabledCheckBox);
        m_audioAmplifyEnabledCheckBox->setChecked(settings.amplifyEnabled);
        m_audioAmplifyEnabledCheckBox->setEnabled(controlsEnabled);
    }
    if (m_audioAmplifyDbSpin) {
        QSignalBlocker block(m_audioAmplifyDbSpin);
        m_audioAmplifyDbSpin->setValue(settings.amplifyDb);
        m_audioAmplifyDbSpin->setEnabled(controlsEnabled);
    }
    if (m_audioNormalizeEnabledCheckBox) {
        QSignalBlocker block(m_audioNormalizeEnabledCheckBox);
        m_audioNormalizeEnabledCheckBox->setChecked(settings.normalizeEnabled);
        m_audioNormalizeEnabledCheckBox->setEnabled(controlsEnabled);
    }
    if (m_audioNormalizeTargetDbSpin) {
        QSignalBlocker block(m_audioNormalizeTargetDbSpin);
        m_audioNormalizeTargetDbSpin->setValue(settings.normalizeTargetDb);
        m_audioNormalizeTargetDbSpin->setEnabled(controlsEnabled);
    }
    if (m_audioStereoToMonoCheckBox) {
        QSignalBlocker block(m_audioStereoToMonoCheckBox);
        m_audioStereoToMonoCheckBox->setChecked(settings.stereoToMonoEnabled);
        m_audioStereoToMonoCheckBox->setEnabled(controlsEnabled);
    }
    if (m_audioSelectiveNormalizeEnabledCheckBox) {
        QSignalBlocker block(m_audioSelectiveNormalizeEnabledCheckBox);
        m_audioSelectiveNormalizeEnabledCheckBox->setChecked(
            settings.selectiveNormalizeEnabled);
        m_audioSelectiveNormalizeEnabledCheckBox->setEnabled(controlsEnabled);
    }
    if (m_audioSelectiveNormalizeMinSecondsSpin) {
        QSignalBlocker block(m_audioSelectiveNormalizeMinSecondsSpin);
        m_audioSelectiveNormalizeMinSecondsSpin->setValue(
            settings.selectiveNormalizeMinSegmentSeconds);
        m_audioSelectiveNormalizeMinSecondsSpin->setEnabled(controlsEnabled);
    }
    if (m_audioSelectiveNormalizePeakDbSpin) {
        QSignalBlocker block(m_audioSelectiveNormalizePeakDbSpin);
        m_audioSelectiveNormalizePeakDbSpin->setValue(
            settings.selectiveNormalizePeakDb);
        m_audioSelectiveNormalizePeakDbSpin->setEnabled(controlsEnabled);
    }
    if (m_audioSelectiveNormalizePassesSpin) {
        QSignalBlocker block(m_audioSelectiveNormalizePassesSpin);
        m_audioSelectiveNormalizePassesSpin->setValue(
            settings.selectiveNormalizePasses);
        m_audioSelectiveNormalizePassesSpin->setEnabled(controlsEnabled);
    }
    if (m_audioSelectiveNormalizeOverlayVisibleCheckBox) {
        QSignalBlocker block(m_audioSelectiveNormalizeOverlayVisibleCheckBox);
        m_audioSelectiveNormalizeOverlayVisibleCheckBox->setChecked(
            settings.selectiveNormalizeOverlayVisible);
        m_audioSelectiveNormalizeOverlayVisibleCheckBox->setEnabled(
            controlsEnabled);
    }
    if (m_audioTranscriptNormalizeEnabledCheckBox) {
        QSignalBlocker block(m_audioTranscriptNormalizeEnabledCheckBox);
        m_audioTranscriptNormalizeEnabledCheckBox->setChecked(
            settings.transcriptNormalizeEnabled);
        m_audioTranscriptNormalizeEnabledCheckBox->setEnabled(controlsEnabled);
    }
    if (m_audioWaveformPreviewProcessedCheckBox) {
        QSignalBlocker block(m_audioWaveformPreviewProcessedCheckBox);
        m_audioWaveformPreviewProcessedCheckBox->setChecked(
            settings.waveformPreviewPostProcessing);
        m_audioWaveformPreviewProcessedCheckBox->setEnabled(controlsEnabled);
    }
    if (m_audioPeakReductionEnabledCheckBox) {
        QSignalBlocker block(m_audioPeakReductionEnabledCheckBox);
        m_audioPeakReductionEnabledCheckBox->setChecked(
            settings.peakReductionEnabled);
        m_audioPeakReductionEnabledCheckBox->setEnabled(controlsEnabled);
    }
    if (m_audioPeakThresholdDbSpin) {
        QSignalBlocker block(m_audioPeakThresholdDbSpin);
        m_audioPeakThresholdDbSpin->setValue(settings.peakThresholdDb);
        m_audioPeakThresholdDbSpin->setEnabled(controlsEnabled);
    }
    if (m_audioLimiterEnabledCheckBox) {
        QSignalBlocker block(m_audioLimiterEnabledCheckBox);
        m_audioLimiterEnabledCheckBox->setChecked(settings.limiterEnabled);
        m_audioLimiterEnabledCheckBox->setEnabled(controlsEnabled);
    }
    if (m_audioLimiterThresholdDbSpin) {
        QSignalBlocker block(m_audioLimiterThresholdDbSpin);
        m_audioLimiterThresholdDbSpin->setValue(settings.limiterThresholdDb);
        m_audioLimiterThresholdDbSpin->setEnabled(controlsEnabled);
    }
    if (m_audioCompressorEnabledCheckBox) {
        QSignalBlocker block(m_audioCompressorEnabledCheckBox);
        m_audioCompressorEnabledCheckBox->setChecked(settings.compressorEnabled);
        m_audioCompressorEnabledCheckBox->setEnabled(controlsEnabled);
    }
    if (m_audioCompressorThresholdDbSpin) {
        QSignalBlocker block(m_audioCompressorThresholdDbSpin);
        m_audioCompressorThresholdDbSpin->setValue(
            settings.compressorThresholdDb);
        m_audioCompressorThresholdDbSpin->setEnabled(controlsEnabled);
    }
    if (m_audioCompressorRatioSpin) {
        QSignalBlocker block(m_audioCompressorRatioSpin);
        m_audioCompressorRatioSpin->setValue(settings.compressorRatio);
        m_audioCompressorRatioSpin->setEnabled(controlsEnabled);
    }
    if (m_audioSoftClipEnabledCheckBox) {
        QSignalBlocker block(m_audioSoftClipEnabledCheckBox);
        m_audioSoftClipEnabledCheckBox->setChecked(settings.softClipEnabled);
        m_audioSoftClipEnabledCheckBox->setEnabled(controlsEnabled);
    }
}

void EditorWindow::refreshAudioInspectorViews()
{
    if (!m_audioCurrentSpeakerTitleLabel || !m_audioCurrentSpeakerDetailsLabel || !m_timeline) {
        return;
    }

    if (m_audioShowWaveformCheckBox) {
        const int selectedTrackIndex = m_timeline->selectedTrackIndex();
        const TimelineTrack* selectedTrack = m_timeline->selectedTrack();
        int audioClipCount = 0;
        if (selectedTrackIndex >= 0) {
            for (const TimelineClip& timelineClip : m_timeline->clips()) {
                if (timelineClip.trackIndex == selectedTrackIndex && timelineClip.hasAudio) {
                    ++audioClipCount;
                }
            }
        }
        const bool hasAudioTrack =
            selectedTrack && selectedTrackIndex >= 0 && m_timeline->trackHasAudioClips(selectedTrackIndex);
        QSignalBlocker block(m_audioShowWaveformCheckBox);
        m_audioShowWaveformCheckBox->setChecked(
            selectedTrack ? selectedTrack->audioWaveformVisible : m_audioWaveformVisible);
        m_audioShowWaveformCheckBox->setEnabled(hasAudioTrack);
        m_audioShowWaveformCheckBox->setToolTip(
            hasAudioTrack
                ? QStringLiteral("Show timeline waveforms for the selected track while the Audio tab is active.")
                : QStringLiteral("Select a track with audio clips to control its timeline waveform overlay."));
        if (m_inspectorPane && m_inspectorPane->audioTrackTitleLabel() &&
            m_inspectorPane->audioTrackDetailsLabel()) {
            if (selectedTrack && selectedTrackIndex >= 0) {
                const QString trackName = selectedTrack->name.trimmed().isEmpty()
                    ? QStringLiteral("Track %1").arg(selectedTrackIndex + 1)
                    : selectedTrack->name.trimmed();
                m_inspectorPane->audioTrackTitleLabel()->setText(
                    QStringLiteral("%1").arg(trackName));
                m_inspectorPane->audioTrackDetailsLabel()->setText(
                    QStringLiteral("%1 audio clip%2 • waveform %3")
                        .arg(audioClipCount)
                        .arg(audioClipCount == 1 ? QString() : QStringLiteral("s"))
                        .arg(selectedTrack->audioWaveformVisible
                                 ? QStringLiteral("shown")
                                 : QStringLiteral("hidden")));
            } else {
                m_inspectorPane->audioTrackTitleLabel()->setText(QStringLiteral("No track selected"));
                m_inspectorPane->audioTrackDetailsLabel()->setText(QStringLiteral("0 audio clips"));
            }
        }
    }

    const TimelineClip *clip = m_timeline->selectedClip();
    if (!clip || !(clip->mediaType == ClipMediaType::Audio || clip->hasAudio)) {
        refreshAudioDynamicsControlsForClip(nullptr);
        m_audioCurrentSpeakerTitleLabel->setText(QStringLiteral("No audio clip selected"));
        m_audioCurrentSpeakerDetailsLabel->setText(
            QStringLiteral("Select an audio-backed clip to inspect the speaker at the current playhead."));
        return;
    }
    refreshAudioDynamicsControlsForClip(clip);
    if (clip->clipRole == ClipRole::Beat) {
        if (m_beatPresetCombo && !clip->beatRhythmId.trimmed().isEmpty()) {
            const int presetIndex = m_beatPresetCombo->findData(clip->beatRhythmId);
            if (presetIndex >= 0 && presetIndex != m_beatPresetCombo->currentIndex()) {
                QSignalBlocker block(m_beatPresetCombo);
                m_beatPresetCombo->setCurrentIndex(presetIndex);
            }
        }
        if (m_beatBarsSpin) {
            QSignalBlocker block(m_beatBarsSpin);
            m_beatBarsSpin->setValue(qBound(1, clip->beatBars, 64));
        }
        if (m_beatSwingSpin) {
            QSignalBlocker block(m_beatSwingSpin);
            m_beatSwingSpin->setValue(qBound<qreal>(-0.95, clip->beatSwing, 0.95));
        }
        if (m_beatVolumeSpin) {
            QSignalBlocker block(m_beatVolumeSpin);
            m_beatVolumeSpin->setValue(qBound<qreal>(0.0, clip->beatVolume, 4.0));
        }
    }

    const QString transcriptPath = activeTranscriptPathForClip(*clip);
    if (transcriptPath.trimmed().isEmpty()) {
        m_audioCurrentSpeakerTitleLabel->setText(QStringLiteral("No speaker information"));
        m_audioCurrentSpeakerDetailsLabel->setText(
            QStringLiteral("The selected clip does not have an active transcript with speaker metadata."));
        return;
    }

    const int64_t clipStartSample = clipTimelineStartSamples(*clip);
    const int64_t clipEndSample = clipStartSample + frameToSamples(clip->durationFrames);
    if (m_transportTimelineSample < clipStartSample || m_transportTimelineSample >= clipEndSample) {
        m_audioCurrentSpeakerTitleLabel->setText(QStringLiteral("Playhead outside selected clip"));
        m_audioCurrentSpeakerDetailsLabel->setText(
            QStringLiteral("Move the playhead into the selected clip to inspect the active speaker."));
        return;
    }

    const std::shared_ptr<const TranscriptRuntimeDocument> runtimeDocument =
        loadTranscriptRuntimeDocument(transcriptPath);
    if (!runtimeDocument || runtimeDocument->sections.isEmpty()) {
        m_audioCurrentSpeakerTitleLabel->setText(QStringLiteral("No speaker information"));
        m_audioCurrentSpeakerDetailsLabel->setText(
            QStringLiteral("The active transcript did not provide any speaker-tagged transcript sections."));
        return;
    }

    const int64_t sourceFrame = transcriptFrameForClipAtTimelineSample(
        *clip,
        m_transportTimelineSample,
        m_timeline->renderSyncMarkers());
    const QString speakerTitle =
        transcriptSpeakerTitleForSourceFrame(
            transcriptPath,
            runtimeDocument->sections,
            sourceFrame,
            TranscriptOverlayTiming{m_transcriptPrependMs, m_transcriptPostpendMs, m_transcriptOffsetMs}).trimmed();
    if (speakerTitle.isEmpty()) {
        m_audioCurrentSpeakerTitleLabel->setText(QStringLiteral("No current speaker"));
        m_audioCurrentSpeakerDetailsLabel->setText(
            QStringLiteral("No speaker-tagged transcript segment is active at the current playhead."));
        return;
    }

    const SpeakerProfile profile =
        transcriptSpeakerProfileForSourceFrame(
            transcriptPath,
            runtimeDocument->sections,
            sourceFrame,
            TranscriptOverlayTiming{m_transcriptPrependMs, m_transcriptPostpendMs, m_transcriptOffsetMs});
    m_audioCurrentSpeakerTitleLabel->setText(speakerTitle);

    QStringList details;
    if (!profile.description.trimmed().isEmpty()) {
        details.push_back(profile.description.trimmed());
    }
    if (!profile.speakerId.trimmed().isEmpty() &&
        profile.speakerId.trimmed().compare(speakerTitle, Qt::CaseSensitive) != 0) {
        details.push_back(QStringLiteral("Speaker ID: %1").arg(profile.speakerId.trimmed()));
    }
    if (details.isEmpty()) {
        details.push_back(QStringLiteral("Speaker metadata is available, but no description is set."));
    }
    m_audioCurrentSpeakerDetailsLabel->setText(details.join(QStringLiteral("\n")));
}

void EditorWindow::refreshTimelineStructureInspectorViews()
{
    if (m_clipsTab) {
        m_clipsTab->refresh();
    }
    if (m_propertiesTab) {
        m_propertiesTab->refresh();
    }
    if (m_tracksTab) {
        m_tracksTab->refresh();
    }
    if (m_historyTab) {
        m_historyTab->refresh();
    }
    refreshCurrentInspectorTab();
}

void EditorWindow::refreshTimelineSelectionInspectorViews()
{
    if (m_transcriptTab) {
        m_transcriptTab->refresh();
    }
    if (m_speakerTranscriptTab) {
        m_speakerTranscriptTab->refresh();
    }
    if (m_outputTab) {
        m_outputTab->refresh();
    }
    if (m_profileTab) {
        m_profileTab->refresh();
    }
    if (m_gradingTab) {
        m_gradingTab->refresh();
    }
    if (m_bypassGradingCheckBox) {
        const TimelineClip* clip = m_timeline ? m_timeline->selectedClip() : nullptr;
        const TimelineTrack* track =
            clip && m_timeline && clip->trackIndex >= 0 && clip->trackIndex < m_timeline->tracks().size()
                ? &m_timeline->tracks().at(clip->trackIndex)
                : nullptr;
        QSignalBlocker blocker(m_bypassGradingCheckBox);
        m_bypassGradingCheckBox->setEnabled(clip && clipHasVisuals(*clip));
        m_bypassGradingCheckBox->setChecked(track ? track->gradingPreviewEnabled : false);
        m_bypassGradingCheckBox->setToolTip(QStringLiteral(
            "Show grading for this track in the editor preview. Export grading is unchanged."));
    }
    if (m_effectsTab) {
        m_effectsTab->refresh();
    }
    if (m_maskTab) {
        m_maskTab->refresh();
    }
    if (m_titlesTab) {
        m_titlesTab->refresh();
    }
    if (m_videoKeyframeTab) {
        m_videoKeyframeTab->refresh();
    }
    if (m_warpKeyframeTab) {
        m_warpKeyframeTab->refresh();
    }
    refreshCurrentInspectorTab();
}

void EditorWindow::refreshPreviewTransformInspectorViews()
{
    if (m_videoKeyframeTab) {
        m_videoKeyframeTab->refresh();
    }
    if (m_titlesTab) {
        m_titlesTab->refresh();
    }
    if (m_transcriptTab) {
        m_transcriptTab->refresh();
    }
    if (m_speakerTranscriptTab) {
        m_speakerTranscriptTab->refresh();
    }
    refreshCurrentInspectorTab();
}

void EditorWindow::refreshTranscriptDerivedInspectorViews(bool includeHistoryTab)
{
    if (m_transcriptTab) {
        m_transcriptTab->refresh();
    }
    if (m_speakerTranscriptTab) {
        m_speakerTranscriptTab->refresh();
    }
    if (m_speakersTab) {
        m_speakersTab->refresh();
    }
    if (includeHistoryTab && m_historyTab) {
        m_historyTab->refresh();
    }
}

void EditorWindow::refreshSpeechFilterInspectorViews()
{
    if (m_transcriptTab) {
        m_transcriptTab->refresh();
    }
    if (m_speakerTranscriptTab) {
        m_speakerTranscriptTab->refresh();
    }
}

void EditorWindow::createOutputTab()
{
    m_outputTab = std::make_unique<OutputTab>(
        OutputTab::Widgets{
            m_outputWidthSpin, m_outputHeightSpin, m_outputFpsSpin,
            m_exportStartSpin, m_exportEndSpin,
            m_outputFormatCombo,
            m_outputRangeSummaryLabel, m_renderUseProxiesCheckBox,
            m_outputPlaybackCacheFallbackCheckBox, m_outputLeadPrefetchEnabledCheckBox,
            m_outputLeadPrefetchCountSpin, m_outputPlaybackWindowAheadSpin, m_outputVisibleQueueReserveSpin,
            m_outputPrefetchMaxQueueDepthSpin, m_outputPrefetchMaxInflightSpin,
            m_outputPrefetchMaxPerTickSpin, m_outputPrefetchSkipVisiblePendingThresholdSpin,
            m_outputDecoderLaneCountSpin, m_outputDecodeModeCombo,
            m_outputDeterministicPipelineCheckBox, m_outputResetPipelineDefaultsButton,
            m_autosaveIntervalMinutesSpin, m_autosaveMaxBackupsSpin,
            m_inspectorPane ? m_inspectorPane->historyMaxEntriesSpin() : nullptr,
            m_inspectorPane ? m_inspectorPane->historyMaxMegabytesSpin() : nullptr,
            m_incrementalRenderCheckBox, m_exportFirstThirtySecondsCheckBox,
            m_segmentPrewarmAutotuneCheckBox,
            m_instagramSafeAreaGuidesCheckBox,
            m_alignmentGridGuidesCheckBox, m_createImageSequenceCheckBox, m_imageSequenceFormatCombo,
            m_renderCachePathLabel, m_clearRenderCacheButton,
            m_masterOutputAudioDelayMsSpin,
            m_masterOutputSubtitleOffsetMsSpin, m_renderButton},
        OutputTab::Dependencies{
            [this]() { return m_timeline != nullptr; },
            [this]() { return m_timeline && !m_timeline->clips().isEmpty(); },
            [this]() -> int64_t { return m_timeline ? m_timeline->totalFrames() : 0; },
            [this]() -> int64_t { return m_timeline ? m_timeline->exportStartFrame() : 0; },
            [this]() -> int64_t { return m_timeline ? m_timeline->exportEndFrame() : 0; },
            [this]() -> double { return m_exportPlaybackSpeed; },
            [this]() { return effectivePlaybackRanges(); },
            [this]() { return speechFilterPlaybackEnabled(); },
            [this](int64_t startFrame, int64_t endFrame) { if (m_timeline) m_timeline->setExportRange(startFrame, endFrame); },
            [this](const QSize& size) { if (m_preview) m_preview->setOutputSize(size); },
            [this]() { setPlaybackActive(false); },
            [this](const jcut::render::RenderRequestCore& request,
                   const QVector<ExportRangeSegment>& exportRanges) {
                renderTimelineFromOutputRequestCore(request, exportRanges);
            },
            [this]() { return m_lastRenderOutputPath; },
            [this](const QString& path) {
                m_lastRenderOutputPath = path;
                scheduleSaveState();
            },
            [this]() { return m_autosaveIntervalMinutes; },
            [this](int minutes) {
                m_autosaveIntervalMinutes = qBound(1, minutes, 120);
                m_autosaveTimer.setInterval(m_autosaveIntervalMinutes * 60 * 1000);
            },
            [this]() { return m_autosaveMaxBackups; },
            [this](int maxBackups) {
                m_autosaveMaxBackups = qBound(1, maxBackups, 200);
            },
            [this]() { return m_historyMaxEntries; },
            [this](int entries) {
                m_historyMaxEntries = qBound(10, entries, 500);
                this->trimHistoryToConfiguredLimits();
            },
            [this]() { return m_historyMaxMegabytes; },
            [this](int megabytes) {
                m_historyMaxMegabytes = qBound(1, megabytes, 256);
                this->trimHistoryToConfiguredLimits();
            },
            [this]() { scheduleSaveState(); },
            [this]() { pushHistorySnapshot(); }});
    m_outputTab->wire();
    if (m_renderUseProxiesCheckBox) {
        connect(m_renderUseProxiesCheckBox, &QCheckBox::toggled, this, [this](bool checked) {
            if (m_preview) {
                m_preview->setUseProxyMedia(checked);
                if (m_timeline) {
                    m_preview->setTimelineClips(m_timeline->clips());
                }
            }
        });
    }
}

void EditorWindow::createProfileTab()
{
    m_profileTab = std::make_unique<ProfileTab>(
        ProfileTab::Widgets{
            m_profileSummaryTable,
            m_profileBenchmarkButton,
            m_inspectorPane ? m_inspectorPane->profileH26xThreadingModeCombo() : nullptr},
        ProfileTab::Dependencies{
            [this]() { return profilingSnapshot(); },
            [this](TimelineClip* clipOut) { return profileBenchmarkClip(clipOut); },
            [this](const TimelineClip& clip) {
                TimelineClip effectivePreviewClip = clip;
                if (!(m_renderUseProxiesCheckBox && m_renderUseProxiesCheckBox->isChecked())) {
                    effectivePreviewClip.useProxy = false;
                    effectivePreviewClip.proxyPath.clear();
                }
                return playbackMediaPathForClip(effectivePreviewClip);
            },
            [this]() { if (m_inspectorPane) m_inspectorPane->refreshTab(QStringLiteral("System")); },
            [this]() { scheduleSaveState(); }});
    m_profileTab->wire();
}

void EditorWindow::createPipelineTab()
{
    m_pipelineTab = std::make_unique<PipelineTab>(
        PipelineTab::Widgets{
            m_inspectorPane ? m_inspectorPane->pipelinePreviewHost() : nullptr,
            m_inspectorPane ? m_inspectorPane->pipelineStageList() : nullptr},
        PipelineTab::Dependencies{
            [this]() {
                return m_preview ? m_preview->livePipelineSnapshots()
                                 : QVector<PreviewSurface::PipelineStageSnapshot>{};
            }});
}

void EditorWindow::createProjectsTab()
{
    m_projectsTab = std::make_unique<ProjectsTab>(
        ProjectsTab::Widgets{
            m_projectSectionLabel,
            m_projectPathLabel,
            m_projectsList,
            m_newProjectButton,
            m_saveProjectAsButton,
            m_renameProjectButton},
        ProjectsTab::Dependencies{
            m_projectManager.get(),
            [this](const QString& projectId) { switchToProject(projectId); },
            [this]() { createProject(); },
            [this]() { saveProjectAs(); },
            [this](const QString& projectId) { renameProject(projectId); },
            [this](const QString& projectId) { openProjectInNewWindow(projectId); },
        });
    m_projectsTab->wire();
}

void EditorWindow::createTranscriptTab()
{
    TranscriptTab::Widgets transcriptWidgets{};
    transcriptWidgets.transcriptInspectorClipLabel = m_transcriptInspectorClipLabel;
    transcriptWidgets.transcriptInspectorDetailsLabel = m_transcriptInspectorDetailsLabel;
    transcriptWidgets.transcriptTable = m_transcriptTable;
    transcriptWidgets.transcriptOverlayEnabledCheckBox = m_transcriptOverlayEnabledCheckBox;
    transcriptWidgets.transcriptPlacementModeCombo = m_transcriptPlacementModeCombo;
    transcriptWidgets.transcriptBackgroundVisibleCheckBox = m_inspectorPane->transcriptBackgroundVisibleCheckBox();
    transcriptWidgets.transcriptBackgroundOpacitySpin = m_inspectorPane->transcriptBackgroundOpacitySpin();
    transcriptWidgets.transcriptBackgroundCornerRadiusSpin = m_inspectorPane->transcriptBackgroundCornerRadiusSpin();
    transcriptWidgets.transcriptTextOpacitySpin = m_inspectorPane->transcriptTextOpacitySpin();
    transcriptWidgets.transcriptBackgroundPaddingSpin = m_inspectorPane->transcriptBackgroundPaddingSpin();
    transcriptWidgets.transcriptBackgroundFrameCheckBox = m_inspectorPane->transcriptBackgroundFrameCheckBox();
    transcriptWidgets.transcriptBackgroundFrameColorButton = m_inspectorPane->transcriptBackgroundFrameColorButton();
    transcriptWidgets.transcriptBackgroundFrameOpacitySpin = m_inspectorPane->transcriptBackgroundFrameOpacitySpin();
    transcriptWidgets.transcriptBackgroundFrameWidthSpin = m_inspectorPane->transcriptBackgroundFrameWidthSpin();
    transcriptWidgets.transcriptBackgroundFrameGapSpin = m_inspectorPane->transcriptBackgroundFrameGapSpin();
    transcriptWidgets.transcriptTextColorButton = m_inspectorPane->transcriptTextColorButton();
    transcriptWidgets.transcriptBackgroundColorButton = m_inspectorPane->transcriptBackgroundColorButton();
    transcriptWidgets.transcriptHighlightColorButton = m_inspectorPane->transcriptHighlightColorButton();
    transcriptWidgets.transcriptShadowEnabledCheckBox = m_inspectorPane->transcriptShadowEnabledCheckBox();
    transcriptWidgets.transcriptShadowColorButton = m_inspectorPane->transcriptShadowColorButton();
    transcriptWidgets.transcriptShadowOpacitySpin = m_inspectorPane->transcriptShadowOpacitySpin();
    transcriptWidgets.transcriptShadowOffsetXSpin = m_inspectorPane->transcriptShadowOffsetXSpin();
    transcriptWidgets.transcriptShadowOffsetYSpin = m_inspectorPane->transcriptShadowOffsetYSpin();
    transcriptWidgets.transcriptOutlineEnabledCheckBox = m_inspectorPane->transcriptOutlineEnabledCheckBox();
    transcriptWidgets.transcriptOutlineColorButton = m_inspectorPane->transcriptOutlineColorButton();
    transcriptWidgets.transcriptOutlineWidthSpin = m_inspectorPane->transcriptOutlineWidthSpin();
    transcriptWidgets.transcriptOutlineOpacitySpin = m_inspectorPane->transcriptOutlineOpacitySpin();
    transcriptWidgets.transcriptTextExtrudeModeCombo = m_inspectorPane->transcriptTextExtrudeModeCombo();
    transcriptWidgets.transcriptTextExtrudeDepthSpin = m_inspectorPane->transcriptTextExtrudeDepthSpin();
    transcriptWidgets.transcriptTextExtrudeBevelSpin = m_inspectorPane->transcriptTextExtrudeBevelSpin();
    transcriptWidgets.transcriptSubtitleEffectPresetCombo = m_inspectorPane->transcriptSubtitleEffectPresetCombo();
    transcriptWidgets.transcriptSubtitleEffectRowsSpin = m_inspectorPane->transcriptSubtitleEffectRowsSpin();
    transcriptWidgets.transcriptSubtitleEffectSpeedSpin = m_inspectorPane->transcriptSubtitleEffectSpeedSpin();
    transcriptWidgets.transcriptSubtitleEffectScaleSpin = m_inspectorPane->transcriptSubtitleEffectScaleSpin();
    transcriptWidgets.transcriptShowSpeakerTitleCheckBox = m_inspectorPane->transcriptShowSpeakerTitleCheckBox();
    transcriptWidgets.transcriptHighlightCurrentWordCheckBox = m_inspectorPane->transcriptHighlightCurrentWordCheckBox();
    transcriptWidgets.transcriptMaxLinesSpin = m_transcriptMaxLinesSpin;
    transcriptWidgets.transcriptMaxCharsSpin = m_transcriptMaxCharsSpin;
    transcriptWidgets.transcriptAutoScrollCheckBox = m_transcriptAutoScrollCheckBox;
    transcriptWidgets.transcriptFollowCurrentWordCheckBox = m_transcriptFollowCurrentWordCheckBox;
    transcriptWidgets.transcriptOverlayWidthSpin = m_transcriptOverlayWidthSpin;
    transcriptWidgets.transcriptOverlayHeightSpin = m_transcriptOverlayHeightSpin;
    transcriptWidgets.transcriptFontFamilyCombo = m_transcriptFontFamilyCombo;
    transcriptWidgets.transcriptFontSizeSpin = m_transcriptFontSizeSpin;
    transcriptWidgets.transcriptBoldCheckBox = m_transcriptBoldCheckBox;
    transcriptWidgets.transcriptItalicCheckBox = m_transcriptItalicCheckBox;
    transcriptWidgets.transcriptPrependMsSpin = m_transcriptPrependMsSpin;
    transcriptWidgets.transcriptPostpendMsSpin = m_transcriptPostpendMsSpin;
    transcriptWidgets.transcriptOffsetMsSpin = m_inspectorPane->transcriptOffsetMsSpin();
    transcriptWidgets.speechFilterEnabledCheckBox = m_speechFilterEnabledCheckBox;
    transcriptWidgets.speechFilterFadeModeCombo = m_speechFilterFadeModeCombo;
    transcriptWidgets.speechFilterFadeSamplesSpin = m_speechFilterFadeSamplesSpin;
    transcriptWidgets.transcriptUnifiedEditModeCheckBox = m_inspectorPane->transcriptUnifiedEditModeCheckBox();
    transcriptWidgets.transcriptSearchFilterLineEdit = m_inspectorPane->transcriptSearchFilterLineEdit();
    transcriptWidgets.transcriptSpeakerFilterCombo = m_inspectorPane->transcriptSpeakerFilterCombo();
    transcriptWidgets.transcriptScriptVersionCombo = m_inspectorPane->transcriptScriptVersionCombo();
    transcriptWidgets.transcriptNewVersionButton = m_inspectorPane->transcriptNewVersionButton();
    transcriptWidgets.transcriptDeleteVersionButton = m_inspectorPane->transcriptDeleteVersionButton();
    transcriptWidgets.transcriptExportTextButton = m_inspectorPane->transcriptExportTextButton();
    transcriptWidgets.transcriptShowExcludedLinesCheckBox = m_inspectorPane->transcriptShowExcludedLinesCheckBox();

    m_transcriptTab = std::make_unique<TranscriptTab>(
        transcriptWidgets,
        TranscriptTab::Dependencies{
            [this]() { return transcriptOwnerForSelection(m_timeline); },
            [this](const QString& id, const std::function<void(TimelineClip&)>& updater) {
                return m_timeline->updateClipById(id, updater);
            },
            [this]() { scheduleSaveState(); },
            [this]() { pushHistorySnapshot(); },
            [this]() { if (m_inspectorPane) m_inspectorPane->refreshTab(QStringLiteral("Transcript")); },
            [this]() {
                if (!m_preview || !m_timeline) {
                    return;
                }
                if (const TimelineClip* clip = transcriptOwnerForSelection(m_timeline)) {
                    m_preview->invalidateTranscriptOverlayCache(clip->filePath);
                } else {
                    m_preview->invalidateTranscriptOverlayCache();
                }
                m_preview->setTimelineTracks(m_timeline->tracks());
                m_preview->setTimelineClips(m_timeline->clips());
            },
            [this]() { return effectivePlaybackRanges(); },
            [this](int64_t frame) { setCurrentFrame(frame); },
            [this]() { return playbackActive(); },
            [this]() {
                const QString format = m_outputFormatCombo
                    ? m_outputFormatCombo->currentData().toString()
                    : QStringLiteral("mp4");
                return format.trimmed().isEmpty() ? QStringLiteral("mp4") : format.trimmed();
            },
            [this]() {
                return std::isfinite(m_exportPlaybackSpeed) && m_exportPlaybackSpeed > 0.001
                    ? m_exportPlaybackSpeed
                    : 1.0;
            },
            [this](const QString& sourceClipId) {
                if (m_timeline) {
                    m_timeline->syncTranscriptSubtitleChildForSource(sourceClipId);
                }
            }});
    m_transcriptTab->wire();
    m_transcriptTab->setManualSelectionHoldMs(m_transcriptManualSelectionHoldMs);

    connect(m_transcriptTab.get(), &TranscriptTab::transcriptDocumentChanged, this, [this]() {
        QString liveTranscriptPath;
        QJsonDocument liveTranscriptDocument;
        if (m_transcriptTab->activeTranscriptDocumentSnapshot(
                nullptr, &liveTranscriptPath, &liveTranscriptDocument)) {
            publishTranscriptDocumentToRuntimeCaches(
                liveTranscriptPath, liveTranscriptDocument);
            m_transcriptEngine.setLiveTranscriptDocument(
                liveTranscriptPath, liveTranscriptDocument);
        } else {
            m_transcriptEngine.invalidateCache();
        }
        invalidatePlaybackRangeCaches();
        const QVector<ExportRangeSegment> ranges = effectivePlaybackRanges();
        if (m_preview) {
            if (const TimelineClip* clip = m_timeline ? m_timeline->selectedClip() : nullptr) {
                m_preview->invalidateTranscriptOverlayCache(clip->filePath);
            } else {
                m_preview->invalidateTranscriptOverlayCache();
            }
        }
        if (m_preview) {
            m_preview->setPlaybackTimingContext(speechFilterPlaybackTimingContext(ranges));
            m_preview->setExportRanges(ranges);
        }
        if (m_audioEngine) {
            m_audioEngine->setExportRanges(ranges);
            m_audioEngine->setSpeechFilterFadeSamples(m_speechFilterFadeSamples);
            m_audioEngine->setSpeechFilterFadeMode(m_speechFilterFadeMode);
            m_audioEngine->setSpeechFilterCurveStrength(m_speechFilterCurveStrength);
            m_audioEngine->setPlaybackWarpMode(m_playbackAudioWarpMode);
            m_audioEngine->setPlaybackRate(effectiveAudioWarpRate());
            m_audioEngine->setTranscriptNormalizeEnabled(anyClipTranscriptNormalizeEnabled());
            m_audioEngine->setAudioDynamicsSettings({});
        }
        scheduleTranscriptNormalizeRangeRefresh(50);
        refreshTranscriptDerivedInspectorViews(true);
    });

    connect(m_transcriptTab.get(), &TranscriptTab::speechFilterParametersChanged, this, [this]() {
        m_speechFilterEnabled = m_transcriptTab->speechFilterEnabled();
        refreshSpeechFilterFadeParameterVisibility();
        m_transcriptPrependMs = m_transcriptPrependMsSpin ? qMax(0, m_transcriptPrependMsSpin->value()) : 150;
        m_transcriptPostpendMs = m_transcriptPostpendMsSpin ? qMax(0, m_transcriptPostpendMsSpin->value()) : 70;
        m_transcriptOffsetMs =
            m_inspectorPane->transcriptOffsetMsSpin() ? m_inspectorPane->transcriptOffsetMsSpin()->value() : 0;
        if (m_preview) {
            m_preview->setTranscriptOverlayTimingPaddingMs(
                m_transcriptPrependMs, m_transcriptPostpendMs, m_transcriptOffsetMs);
        }
        m_speechFilterFadeSamples = m_transcriptTab->speechFilterFadeSamples();
        m_transcriptEngine.invalidateCache();
        invalidatePlaybackRangeCaches();
        const QVector<ExportRangeSegment> ranges = effectivePlaybackRanges();
        if (m_preview) {
            m_preview->setPlaybackTimingContext(speechFilterPlaybackTimingContext(ranges));
            m_preview->setExportRanges(ranges);
        }
        if (m_audioEngine) {
            m_audioEngine->setExportRanges(ranges);
            m_audioEngine->setSpeechFilterFadeSamples(m_speechFilterFadeSamples);
            m_audioEngine->setSpeechFilterFadeMode(m_speechFilterFadeMode);
            m_audioEngine->setSpeechFilterCurveStrength(m_speechFilterCurveStrength);
            m_audioEngine->setPlaybackWarpMode(m_playbackAudioWarpMode);
            m_audioEngine->setPlaybackRate(effectiveAudioWarpRate());
            m_audioEngine->setTranscriptNormalizeEnabled(anyClipTranscriptNormalizeEnabled());
            m_audioEngine->setAudioDynamicsSettings({});
        }
        scheduleTranscriptNormalizeRangeRefresh(50);
        if (m_timeline && m_preview) {
            const bool duringPlayback = m_playbackTimer.isActive();
            setCurrentPlaybackSample(m_transportTimelineSample, duringPlayback, duringPlayback);
        }
        refreshSpeechFilterInspectorViews();
    });
}

void EditorWindow::createSpeakersTab()
{
    m_speakerTranscriptTable = m_inspectorPane->speakerTranscriptTable();
    TranscriptTab::Widgets speakerTranscriptWidgets;
    speakerTranscriptWidgets.transcriptTable = m_speakerTranscriptTable;
    m_speakerTranscriptTab = std::make_unique<TranscriptTab>(
        speakerTranscriptWidgets,
        TranscriptTab::Dependencies{
            [this]() { return transcriptOwnerForSelection(m_timeline); },
            [this](const QString& id, const std::function<void(TimelineClip&)>& updater) {
                return m_timeline && m_timeline->updateClipById(id, updater);
            },
            [this]() { scheduleSaveState(); },
            [this]() { pushHistorySnapshot(); },
            [this]() { if (m_inspectorPane) m_inspectorPane->refreshTab(QStringLiteral("Speakers")); },
            [this]() {
                if (m_preview && m_timeline) {
                    m_preview->setTimelineTracks(m_timeline->tracks());
                    m_preview->setTimelineClips(m_timeline->clips());
                }
            },
            [this]() { return effectivePlaybackRanges(); },
            [this](int64_t frame) { setCurrentFrame(frame); },
            [this]() { return playbackActive(); }});
    m_speakerTranscriptTab->wire();
    m_speakerTranscriptTab->setManualSelectionHoldMs(m_transcriptManualSelectionHoldMs);
    connect(m_speakerTranscriptTab.get(), &TranscriptTab::transcriptDocumentChanged, this, [this]() {
        m_transcriptEngine.invalidateCache();
        invalidatePlaybackRangeCaches();
        const QVector<ExportRangeSegment> ranges = effectivePlaybackRanges();
        if (m_preview) {
            if (const TimelineClip* clip = m_timeline ? m_timeline->selectedClip() : nullptr) {
                m_preview->invalidateTranscriptOverlayCache(clip->filePath);
            } else {
                m_preview->invalidateTranscriptOverlayCache();
            }
            m_preview->setPlaybackTimingContext(speechFilterPlaybackTimingContext(ranges));
            m_preview->setExportRanges(ranges);
        }
        if (m_audioEngine) {
            m_audioEngine->setExportRanges(ranges);
            m_audioEngine->setSpeechFilterFadeSamples(m_speechFilterFadeSamples);
            m_audioEngine->setSpeechFilterFadeMode(m_speechFilterFadeMode);
            m_audioEngine->setSpeechFilterCurveStrength(m_speechFilterCurveStrength);
            m_audioEngine->setPlaybackWarpMode(m_playbackAudioWarpMode);
            m_audioEngine->setPlaybackRate(effectiveAudioWarpRate());
            m_audioEngine->setTranscriptNormalizeEnabled(anyClipTranscriptNormalizeEnabled());
            m_audioEngine->setAudioDynamicsSettings({});
        }
        scheduleTranscriptNormalizeRangeRefresh(50);
        refreshTranscriptDerivedInspectorViews(true);
    });

    m_speakersTab = std::make_unique<SpeakersTab>(
        SpeakersTab::Widgets{
            m_inspectorPane->speakersInspectorClipLabel(),
            m_inspectorPane->speakersInspectorDetailsLabel(),
            m_inspectorPane->speakersTable(),
            m_inspectorPane->speakerHideUnidentifiedCheckBox(),
            m_inspectorPane->speakerShowContiguousSectionsCheckBox(),
            m_inspectorPane->speakerApplyTrackToAllMatchingSectionsCheckBox(),
            m_inspectorPane->speakerSectionMinimumWordsSpin(),
            m_inspectorPane->speakerExportSelectedSectionsButton(),
            m_inspectorPane->speakerExportLongSectionsButton(),
            m_inspectorPane->speakerCreateTitleClipsButton(),
            m_inspectorPane->speakerOverlayCreateTitleClipsButton(),
            m_inspectorPane->speakerOverlayFlyInStyleCombo(),
            m_inspectorPane->speakerOverlayFlyInDelaySpin(),
            m_inspectorPane->speakerOverlayFlyInDurationSpin(),
            m_inspectorPane->speakerOverlayShowAtSectionEndCheckBox(),
            m_inspectorPane->speakerOverlayRespectSpeechFilterTimingCheckBox(),
            m_inspectorPane->speakerOverlayCadenceSpin(),
            m_inspectorPane->speakerOverlayFlyInTimeSpin(),
            m_inspectorPane->speakerOverlayWrapRadiusSpin(),
            m_inspectorPane->speakerOverlayWrapDepthSpin(),
            m_inspectorPane->speakerOverlayWrapStartAngleSpin(),
            m_inspectorPane->speakerOverlayWrapEndAngleSpin(),
            m_inspectorPane->speakerOverlayWrapPitchSpin(),
            m_inspectorPane->speakerOverlayWrapRollSpin(),
            m_inspectorPane->speakerOverlayRotationXSpin(),
            m_inspectorPane->speakerOverlayRotationYSpin(),
            m_inspectorPane->speakerOverlayRotationZSpin(),
            m_inspectorPane->speakerOverlayTitle3DTransformCheckBox(),
            m_inspectorPane->speakerOverlayEndRotationXSpin(),
            m_inspectorPane->speakerOverlayEndRotationYSpin(),
            m_inspectorPane->speakerOverlayEndRotationZSpin(),
            m_inspectorPane->speakerOverlayDepthStartSpin(),
            m_inspectorPane->speakerOverlayDepthEndSpin(),
            m_inspectorPane->speakerOverlay3DScaleStartSpin(),
            m_inspectorPane->speakerOverlay3DScaleEndSpin(),
            m_inspectorPane->speakerOverlayWarpXStartSpin(),
            m_inspectorPane->speakerOverlayWarpXEndSpin(),
            m_inspectorPane->speakerOverlayWarpYStartSpin(),
            m_inspectorPane->speakerOverlayWarpYEndSpin(),
            m_inspectorPane->speakerOverlayWarpPerspectiveStartSpin(),
            m_inspectorPane->speakerOverlayWarpPerspectiveEndSpin(),
            m_inspectorPane->speakerOverlayPerspectiveModeCombo(),
            m_inspectorPane->speakerOverlayTitleFontSizeSpin(),
            m_inspectorPane->speakerOverlayTitleAutoFitCheckBox(),
            m_inspectorPane->speakerOverlayTitleBoxWidthSpin(),
            m_inspectorPane->speakerCurrentSpeakerBackgroundVisibleCheckBox(),
            m_inspectorPane->speakerOverlayTitleTextMaterialCombo(),
            m_inspectorPane->speakerOverlayTitleBorderMaterialCombo(),
            m_inspectorPane->speakerOverlayTitleTextPatternPathEdit(),
            m_inspectorPane->speakerOverlayTitleBorderPatternPathEdit(),
            m_inspectorPane->speakerOverlayTitlePatternScaleSpin(),
            m_inspectorPane->speakerOverlayTitleExtrudeCheckBox(),
            m_inspectorPane->speakerOverlayTitleExtrudeModeCombo(),
            m_inspectorPane->speakerOverlayTitleExtrudeDepthSpin(),
            m_inspectorPane->speakerOverlayTitleBevelScaleSpin(),
            m_inspectorPane->speakerShowCurrentSpeakerNameCheckBox(),
            m_inspectorPane->speakerShowCurrentSpeakerOrganizationCheckBox(),
            m_inspectorPane->speakerSectionsTable(),
            m_inspectorPane->selectedSpeakerPopup(),
            m_inspectorPane->selectedSpeakerIdLabel(),
            m_inspectorPane->selectedSpeakerNameEdit(),
            m_inspectorPane->selectedSpeakerOrganizationEdit(),
            m_inspectorPane->selectedSpeakerLogoPathEdit(),
            m_inspectorPane->selectedSpeakerPrimaryColorEdit(),
            m_inspectorPane->selectedSpeakerSecondaryColorEdit(),
            m_inspectorPane->selectedSpeakerAccentColorEdit(),
            m_inspectorPane->selectedSpeakerGradingEnabledCheckBox(),
            m_inspectorPane->selectedSpeakerBrightnessSpin(),
            m_inspectorPane->selectedSpeakerContrastSpin(),
            m_inspectorPane->selectedSpeakerSaturationSpin(),
            m_inspectorPane->selectedSpeakerFaceDetectionsList(),
            m_inspectorPane->speakerPlayheadFaceDetectionsList(),
            m_inspectorPane->speakerShowPlayheadFaceDetectionsCheckBox(),
            m_inspectorPane->selectedSpeakerPreviousSentenceButton(),
            m_inspectorPane->selectedSpeakerNextSentenceButton(),
            m_inspectorPane->selectedSpeakerNextSectionButton(),
            m_inspectorPane->selectedSpeakerRandomSentenceButton(),
            m_inspectorPane->speakerCurrentSentenceLabel(),
            m_inspectorPane->speakerRunAutoTrackButton(),
            m_inspectorPane->speakerViewFacestreamButton(),
            m_inspectorPane->speakerFacestreamSettingsButton(),
            m_inspectorPane->speakerRefreshTrackAvatarsButton(),
            m_inspectorPane->speakerEnableTrackingButton(),
            m_inspectorPane->speakerDisableTrackingButton(),
            m_inspectorPane->speakerDeletePointstreamButton(),
            m_inspectorPane->speakerGuideButton(),
            m_inspectorPane->speakerPrecropFacesButton(),
            m_inspectorPane->speakerAiFindNamesButton(),
            m_inspectorPane->speakerAiFindOrganizationsButton(),
            m_inspectorPane->speakerAiCleanAssignmentsButton(),
            m_inspectorPane->speakerTrackingStatusLabel(),
            m_inspectorPane->speakerFramingTargetXSpin(),
            m_inspectorPane->speakerFramingTargetYSpin(),
            m_inspectorPane->speakerFramingTargetBoxSpin(),
            m_inspectorPane->speakerSectionRotationSpin(),
            m_inspectorPane->speakerFramingZoomEnabledCheckBox(),
            m_inspectorPane->speakerFramingCenterSmoothingFramesSpin(),
            m_inspectorPane->speakerFramingZoomSmoothingFramesSpin(),
            m_inspectorPane->speakerFramingSmoothingModeCombo(),
            m_inspectorPane->speakerFramingCenterSmoothingStrengthSpin(),
            m_inspectorPane->speakerFramingZoomSmoothingStrengthSpin(),
            m_inspectorPane->speakerFramingGapHoldFramesSpin(),
            m_inspectorPane->speakerApplyFramingToClipCheckBox(),
            m_inspectorPane->speakerFramingEnabledKeyframeTable(),
            m_inspectorPane->speakerClipFramingStatusLabel(),
            m_inspectorPane->speakerRefsChipLabel(),
            m_inspectorPane->speakerPointstreamChipLabel(),
            m_inspectorPane->speakerTrackingChipButton(),
            m_inspectorPane->speakerStabilizeChipButton(),
            m_inspectorPane->speakerShowFaceDetectionsBoxesCheckBox(),
            m_inspectorPane->speakerFaceDetectionsTable(),
            m_inspectorPane->speakerFaceDetectionsDetailsEdit(),
            m_inspectorPane->speakerDetectionsAvailableCheckBox(),
            m_inspectorPane->speakerTracksAvailableCheckBox(),
            m_inspectorPane->speakerRawDetectionTable(),
            m_inspectorPane->speakerRawDetectionDetailsEdit()},
        SpeakersTab::Dependencies{
            [this]() { return transcriptOwnerForSelection(m_timeline); },
            [this]() { scheduleSaveState(); },
            [this]() { pushHistorySnapshot(); },
            [this]() { if (m_inspectorPane) m_inspectorPane->refreshTab(QStringLiteral("Speakers")); },
            [this]() -> int64_t { return m_timeline ? m_timeline->currentFrame() : 0; },
            [this](int64_t frame) { setCurrentFrame(frame); },
            [this]() -> QVector<RenderSyncMarker> {
                return m_timeline ? m_timeline->renderSyncMarkers() : QVector<RenderSyncMarker>{};
            },
            [this]() -> QVector<TimelineClip> {
                return m_timeline ? m_timeline->clips() : QVector<TimelineClip>{};
            },
            [this](const QString& clipId, const std::function<void(TimelineClip&)>& updater) -> bool {
                return m_timeline && m_timeline->updateClipById(clipId, updater);
            },
            [this](const QString& sourceClipId, const QVector<TimelineClip>& titleClips) -> GeneratedClipPlacementResult {
                if (!m_timeline) {
                    return {};
                }
                GeneratedClipPlacementResult result = m_timeline->replaceGeneratedClipsForSource(
                    sourceClipId,
                    ClipRole::SpeakerTitle,
                    titleClips,
                    QStringLiteral("Transcript • Speaker Introductions"));
                if (!result.changed) {
                    return result;
                }
                // Generated introductions are immutable children of the
                // transcript clip. Preserve the parent selection so edits stay
                // at the generator-parameter boundary.
                m_timeline->setSelectedClipId(sourceClipId);
                if (m_preview) {
                    m_preview->setTimelineTracks(m_timeline->tracks());
                    m_preview->setTimelineClips(m_timeline->clips());
                    m_preview->asWidget()->update();
                }
                if (m_audioEngine) {
                    m_audioEngine->setTimelineTracks(m_timeline->tracks());
                    m_audioEngine->setTimelineClips(m_timeline->clips());
                }
                scheduleSaveState();
                return result;
            },
            [this](const QString& clipId) -> bool {
                if (!m_timeline || clipId.trimmed().isEmpty()) {
                    return false;
                }
                m_timeline->setSelectedClipId(clipId);
                return m_timeline->selectedClipId() == clipId;
            },
            [this]() -> QSize {
                return m_preview ? m_preview->outputSize() : QSize(1080, 1920);
            },
            [this](QString* pathOut, QJsonDocument* documentOut) -> bool {
                return m_transcriptTab && m_transcriptTab->activeTranscriptDocumentSnapshot(
                    nullptr, pathOut, documentOut);
            },
            [this]() {
                if (!m_preview || !m_timeline) {
                    return;
                }
                m_preview->setTimelineClips(m_timeline->clips());
                m_preview->asWidget()->update();
            },
            [this](const QSet<int>& trackIds) {
                if (m_preview) {
                    m_preview->setSelectedSpeakerAssignedFaceTrackIds(trackIds);
                }
            },
            {},
            [this]() -> bool { return m_playbackTimer.isActive(); },
            [this](QString* errorOut) -> bool {
                refreshAiIntegrationState();
                if (!m_featureAiSpeakerCleanup) {
                    if (errorOut) {
                        *errorOut = QStringLiteral("AI speaker actions disabled by feature flag.");
                    }
                    return false;
                }
                if (!m_aiIntegrationEnabled) {
                    if (errorOut) {
                        *errorOut = m_aiIntegrationStatus;
                    }
                    return false;
                }
                if (m_aiAuthToken.trimmed().isEmpty()) {
                    if (errorOut) {
                        *errorOut = QStringLiteral("AI login required. Use top-right Log In.");
                    }
                    return false;
                }
                return true;
            },
            [this](const QStringList& speakerIds) {
                exportVideoForSpeakersOnSelectedClip(speakerIds);
            },
            [this](const QString& speakerId,
                   int64_t startFrame,
                   int64_t endFrame,
                   const QString& snippet,
                   const QString& speakerDisplayName,
                   int sectionOrdinal) {
                exportVideoForSpeakerSectionOnSelectedClip(
                    speakerId, startFrame, endFrame, snippet, speakerDisplayName, sectionOrdinal);
            },
            [this](const QVector<SpeakerSectionExportItem>& sections,
                   bool selectedOnly,
                   int minimumWords) {
                exportVideoForSpeakerSectionsOnSelectedClip(
                    sections, selectedOnly, minimumWords);
            },
            [this](bool suppressed) {
                if (m_audioEngine) {
                    m_audioEngine->setBackgroundDecodeSuppressed(suppressed);
                }
            }});
    connect(m_transcriptTab.get(),
            &TranscriptTab::activeTranscriptSnapshotChanged,
            this,
            [this]() {
                if (m_speakersTab) {
                    m_speakersTab->refreshSpeakerTitleControlState();
                }
            });
    m_speakersTab->wire();
    if (m_inspectorPane) {
        if (SpeakersTable* speakersTable =
                qobject_cast<SpeakersTable*>(m_inspectorPane->speakersTable())) {
            connect(speakersTable, &SpeakersTable::columnVisibilityChanged, this, [this]() {
                scheduleSaveState();
            });
        }
    }

    auto syncFaceDetectionsAssignmentMode = [this]() {
        if (!m_preview) {
            return;
        }
        bool speakersTabActive = false;
        if (m_inspectorPane && m_inspectorPane->tabs()) {
            QTabWidget* tabs = m_inspectorPane->tabs();
            const int index = tabs->currentIndex();
            speakersTabActive =
                index >= 0 &&
                tabs->tabText(index).compare(QStringLiteral("Speakers"), Qt::CaseInsensitive) == 0;
        }
        m_preview->setFaceDetectionsAssignmentInteractionEnabled(speakersTabActive);
    };
    if (m_inspectorPane && m_inspectorPane->tabs()) {
        connect(m_inspectorPane->tabs(), &QTabWidget::currentChanged, this,
                [syncFaceDetectionsAssignmentMode](int) { syncFaceDetectionsAssignmentMode(); });
    }
    if (m_inspectorPane && m_inspectorPane->speakersSubtabs()) {
        connect(m_inspectorPane->speakersSubtabs(), &QTabWidget::currentChanged, this,
                [syncFaceDetectionsAssignmentMode](int) { syncFaceDetectionsAssignmentMode(); });
    }
    syncFaceDetectionsAssignmentMode();

    connect(m_speakersTab.get(), &SpeakersTab::transcriptDocumentChanged, this, [this]() {
        m_transcriptEngine.invalidateCache();
        invalidatePlaybackRangeCaches();
        const QVector<ExportRangeSegment> ranges = effectivePlaybackRanges();
        if (m_preview) {
            if (const TimelineClip* clip = m_timeline ? m_timeline->selectedClip() : nullptr) {
                m_preview->invalidateTranscriptOverlayCache(clip->filePath);
            } else {
                m_preview->invalidateTranscriptOverlayCache();
            }
        }
        if (m_preview) {
            m_preview->setPlaybackTimingContext(speechFilterPlaybackTimingContext(ranges));
            m_preview->setExportRanges(ranges);
        }
        if (m_audioEngine) {
            m_audioEngine->setExportRanges(ranges);
            m_audioEngine->setSpeechFilterFadeSamples(m_speechFilterFadeSamples);
            m_audioEngine->setSpeechFilterFadeMode(m_speechFilterFadeMode);
            m_audioEngine->setSpeechFilterCurveStrength(m_speechFilterCurveStrength);
            m_audioEngine->setPlaybackWarpMode(m_playbackAudioWarpMode);
            m_audioEngine->setPlaybackRate(effectiveAudioWarpRate());
            m_audioEngine->setTranscriptNormalizeEnabled(anyClipTranscriptNormalizeEnabled());
            m_audioEngine->setAudioDynamicsSettings({});
        }
        scheduleTranscriptNormalizeRangeRefresh(50);
        refreshTranscriptDerivedInspectorViews(true);
    });
}

void EditorWindow::createGradingTab()
{
    m_gradingTab = std::make_unique<GradingTab>(
        GradingTab::Widgets{
            m_gradingPathLabel, m_brightnessSpin, m_contrastSpin,
            m_saturationSpin,
            // Shadows/Midtones/Highlights
            m_shadowsRSpin, m_shadowsGSpin, m_shadowsBSpin,
            m_midtonesRSpin, m_midtonesGSpin, m_midtonesBSpin,
            m_highlightsRSpin, m_highlightsGSpin, m_highlightsBSpin,
            m_gradingKeyframeTable,
            m_gradingAutoScrollCheckBox, m_gradingFollowCurrentCheckBox,
            m_gradingKeyAtPlayheadButton,
            m_inspectorPane->gradingResetButton(),
            m_inspectorPane->gradingNormalizeCurvesButton(),
            m_inspectorPane->gradingAutoOpposeButton(),
            m_inspectorPane->gradingCurveChannelCombo(),
            m_inspectorPane->gradingCurveThreePointLockCheckBox(),
            m_inspectorPane->gradingCurveSmoothingCheckBox(),
            m_inspectorPane->gradingHistogramWidget(),
            m_inspectorPane->gradingSourceColorLabel()},
        GradingTab::Dependencies{
            [this]() { return m_timeline ? m_timeline->selectedClip() : nullptr; },
            [this]() { return m_timeline ? m_timeline->selectedClip() : nullptr; },
            [this](const QString& id, const std::function<void(TimelineClip&)>& updater) {
                return m_timeline->updateClipById(id, updater);
            },
            [this](const TimelineClip& clip) { return clip.filePath; },
            [this](const TimelineClip& clip) { return clipHasVisuals(clip); },
            [this]() { scheduleSaveState(); },
            [this]() { pushHistorySnapshot(); },
            [this]() { if (m_inspectorPane) m_inspectorPane->refreshTab(QStringLiteral("Grade")); },
            [this]() { m_preview->setTimelineTracks(m_timeline->tracks()); m_preview->setTimelineClips(m_timeline->clips()); },
            [this]() -> int64_t { return m_timeline ? m_timeline->currentFrame() : 0; },
            [this]() -> int64_t { return m_timeline && m_timeline->selectedClip() ? m_timeline->selectedClip()->startFrame : 0; },
            [this]() -> QString { return m_timeline ? m_timeline->selectedClipId() : QString(); },
            [this](int64_t frame) { setCurrentFrame(frame); },
            {},
            {},
            [this]() -> QImage {
                if (!m_preview || !m_timeline) {
                    return QImage();
                }
                const QString clipId = m_timeline->selectedClipId();
                if (clipId.isEmpty()) {
                    return QImage();
                }
                return m_preview->latestPresentedFrameImageForClip(clipId);
            },
            [this]() -> bool {
                return !playbackActive();
            },
            [this](const QString& actionId, qint64 elapsedMs, const QJsonObject& details) {
                m_uiActionProfiler.record(actionId,
                                          elapsedMs,
                                          uiActionContext(QStringLiteral("Grade")),
                                          details);
            }});
    m_gradingTab->wire();
}

void EditorWindow::createOpacityTab()
{
    m_opacityTab = std::make_unique<OpacityTab>(
        OpacityTab::Widgets{
            m_inspectorPane->opacityPathLabel(),
            m_opacitySpin,
            m_inspectorPane->opacityKeyframeTable(),
            m_inspectorPane->opacityAutoScrollCheckBox(),
            m_inspectorPane->opacityFollowCurrentCheckBox(),
            m_inspectorPane->opacityKeyAtPlayheadButton(),
            m_inspectorPane->opacityFadeInButton(),
            m_inspectorPane->opacityFadeOutButton(),
            m_inspectorPane->opacityFadeDurationSpin()},
        OpacityTab::Dependencies{
            [this]() { return m_timeline ? m_timeline->selectedClip() : nullptr; },
            [this]() { return m_timeline ? m_timeline->selectedClip() : nullptr; },
            [this](const QString& id, const std::function<void(TimelineClip&)>& updater) {
                return m_timeline->updateClipById(id, updater);
            },
            [this](const TimelineClip& clip) { return clip.filePath; },
            [this](const TimelineClip& clip) { return clipHasVisuals(clip); },
            [this]() { scheduleSaveState(); },
            [this]() { pushHistorySnapshot(); },
            [this]() { if (m_inspectorPane) m_inspectorPane->refreshTab(QStringLiteral("Opacity")); },
            [this]() { m_preview->setTimelineTracks(m_timeline->tracks()); m_preview->setTimelineClips(m_timeline->clips()); },
            [this]() -> int64_t { return m_timeline ? m_timeline->currentFrame() : 0; },
            [this]() -> int64_t { return m_timeline && m_timeline->selectedClip() ? m_timeline->selectedClip()->startFrame : 0; },
            [this]() -> QString { return m_timeline ? m_timeline->selectedClipId() : QString(); },
            [this](int64_t frame) { setCurrentFrame(frame); },
            {},
            {}});
    m_opacityTab->wire();
}

void EditorWindow::createEffectsTab()
{
    m_effectsTab = std::make_unique<EffectsTab>(
        EffectsTab::Widgets{
            m_inspectorPane->effectsPathLabel(),
            m_inspectorPane->edgeFillEffectCombo(),
            m_inspectorPane->edgeFillPixelsSpin(),
            m_inspectorPane->edgeFillPowerSpin(),
            m_inspectorPane->edgeFillOpacitySpin(),
            m_inspectorPane->edgeFillBrightnessSpin(),
            m_inspectorPane->edgeFillSaturationSpin(),
            m_inspectorPane->effectPresetCategoryCombo(),
            m_inspectorPane->effectPresetCombo(),
            m_inspectorPane->effectPresetPreviousButton(),
            m_inspectorPane->effectPresetNextButton(),
            m_inspectorPane->effectPresetSpecificHelpLabel(),
            m_inspectorPane->smoothEdgeCurveTable(),
            m_inspectorPane->effectRowsSpin(),
            m_inspectorPane->effectSpeedSpin(),
            m_inspectorPane->effectScaleSpin(),
            m_inspectorPane->effectAlternateDirectionCheck(),
            m_inspectorPane->effectSpeechSyncCheck(),
            m_inspectorPane->effectEnabledCheck(),
            m_inspectorPane->effectKeyframeOnButton(),
            m_inspectorPane->effectKeyframeOffButton(),
            m_inspectorPane->effectParameterKeyframeButton(),
            m_inspectorPane->effectKeyframeRemoveButton(),
            m_inspectorPane->effectKeyframesLabel(),
            m_inspectorPane->effectKeyframeTable(),
            m_inspectorPane->effectModulationModeCombo(),
            m_inspectorPane->effectModulationTargetCombo(),
            m_inspectorPane->effectModulationAmountSpin(),
            m_inspectorPane->effectModulationRateSpin(),
            m_inspectorPane->effectModulationPhaseSpin(),
            m_inspectorPane->differenceReferenceFramesSpin(),
            m_inspectorPane->differenceThresholdSpin(),
            m_inspectorPane->differenceSoftnessSpin(),
            m_inspectorPane->temporalEchoCountSpin(),
            m_inspectorPane->temporalEchoSpacingSpin(),
            m_inspectorPane->temporalEchoDecaySpin(),
            m_inspectorPane->tilingPatternCombo(),
            m_inspectorPane->tilingSpacingSpin(),
            m_inspectorPane->tilingWrapCheck(),
            m_inspectorPane->maskBoundingBoxSection(),
            m_inspectorPane->tilingUseMaskBoundsCheck(),
            m_inspectorPane->tilingMaskIslandSigmaSpin(),
            m_inspectorPane->maskBoundingBoxPreviewCheck(),
            m_inspectorPane->directionalEchoControlsWidget(),
            m_inspectorPane->directionalEchoDirectionDial(),
            m_inspectorPane->directionalEchoDirectionValueLabel(),
            m_inspectorPane->directionalEchoSpreadDial(),
            m_inspectorPane->directionalEchoSpreadValueLabel(),
            m_inspectorPane->directionalEchoHueDial(),
            m_inspectorPane->directionalEchoHueValueLabel(),
            m_inspectorPane->directionalEchoSummaryLabel(),
            m_inspectorPane->stepRepeatFillControlsWidget(),
            m_inspectorPane->stepRepeatFillGuideScaleDial(),
            m_inspectorPane->stepRepeatFillGuideScaleValueLabel(),
            m_inspectorPane->stepRepeatFillLumaMatchDial(),
            m_inspectorPane->stepRepeatFillLumaMatchValueLabel(),
            m_inspectorPane->stepRepeatFillHueMatchDial(),
            m_inspectorPane->stepRepeatFillHueMatchValueLabel(),
            m_inspectorPane->stepRepeatFillSummaryLabel(),
            nullptr},
        EffectsTab::Dependencies{
            [this]() { return m_timeline ? m_timeline->selectedClip() : nullptr; },
            [this]() { return m_timeline ? m_timeline->selectedTrackIndex() : -1; },
            [this](int trackIndex) -> const TimelineTrack* {
                if (!m_timeline || trackIndex < 0 || trackIndex >= m_timeline->tracks().size()) {
                    return nullptr;
                }
                return &m_timeline->tracks().at(trackIndex);
            },
            [this](const TimelineClip& clip) { return clip.filePath; },
            [this](const QString& id, const std::function<void(TimelineClip&)>& updater) {
                return m_timeline->updateClipById(id, updater);
            },
            [this](int trackIndex, const std::function<void(TimelineTrack&)>& updater) {
                return m_timeline && m_timeline->updateTrackByIndex(trackIndex, updater);
            },
            [this]() { m_preview->setTimelineTracks(m_timeline->tracks()); m_preview->setTimelineClips(m_timeline->clips()); },
            [this]() { if (m_inspectorPane) m_inspectorPane->refreshTab(QStringLiteral("Effects")); },
            [this]() { scheduleSaveState(); },
            [this]() { pushHistorySnapshot(); },
            [this](const TimelineClip& clip) { return clipHasVisuals(clip); },
            [this]() -> int64_t {
                return m_timeline ? m_timeline->currentFrame() : 0;
            },
            [this](int64_t frame) { setCurrentFrame(frame); }});
    m_effectsTab->wire();
}

void EditorWindow::createMaskTab()
{
    m_maskTab = std::make_unique<MaskTab>(
        MaskTab::Widgets{
            m_inspectorPane->maskClipLabel(),
            m_inspectorPane->maskEnabledCheck(),
            m_inspectorPane->maskFramesDirEdit(),
            m_inspectorPane->maskSidecarCombo(),
            m_inspectorPane->maskBrowseButton(),
            m_inspectorPane->maskNewPromptButton(),
            m_inspectorPane->maskBiRefNetRefineButton(),
            m_inspectorPane->maskBiRefNetGuideRadiusSpin(),
            m_inspectorPane->maskFuzzyRemoveButton(),
            m_inspectorPane->maskFuzzySpatialReachSpin(),
            m_inspectorPane->maskFuzzyTemporalReachSpin(),
            m_inspectorPane->maskFuzzyStatusLabel(),
            m_inspectorPane->maskZLevelSpin(),
            m_inspectorPane->maskShapeFeatherSpin(),
            m_inspectorPane->maskShapeFeatherFalloffCombo(),
            m_inspectorPane->maskShapeFeatherPowerSpin(),
            m_inspectorPane->maskEdgeGrayAmountSpin(),
            m_inspectorPane->maskEdgeGrayWidthSpin(),
            m_inspectorPane->maskEdgeGrayGammaSpin(),
            m_inspectorPane->maskDilateSpin(),
            m_inspectorPane->maskErodeSpin(),
            m_inspectorPane->maskBlurSpin(),
            m_inspectorPane->maskTemporalStabilizeCheck(),
            m_inspectorPane->maskTemporalStabilizeStrengthSpin(),
            m_inspectorPane->maskTemporalStabilizeMotionRadiusSpin(),
            m_inspectorPane->maskInvertCheck(),
            m_inspectorPane->maskShowOnlyCheck(),
            m_inspectorPane->maskOpacitySpin(),
            m_inspectorPane->maskForegroundLayerCheck(),
            m_inspectorPane->maskRepeatEnabledCheck(),
            m_inspectorPane->maskRepeatDeltaXSpin(),
            m_inspectorPane->maskRepeatDeltaYSpin(),
            m_inspectorPane->maskShadowEnabledCheck(),
            m_inspectorPane->maskShadowRadiusSpin(),
            m_inspectorPane->maskShadowOffsetXSpin(),
            m_inspectorPane->maskShadowOffsetYSpin(),
            m_inspectorPane->maskShadowOpacitySpin()},
        MaskTab::Dependencies{
            [this]() { return m_timeline ? m_timeline->selectedClip() : nullptr; },
            [this](const QString& id, const std::function<void(TimelineClip&)>& updater) {
                return updateClipAndNormalizeMaskMattes(m_timeline, id, updater);
            },
            [this]() { m_preview->setTimelineTracks(m_timeline->tracks()); m_preview->setTimelineClips(m_timeline->clips()); },
            [this]() { if (m_inspectorPane) m_inspectorPane->refreshTab(QStringLiteral("Masks")); },
            [this]() { scheduleSaveState(); },
            [this]() { pushHistorySnapshot(); },
            [this](const TimelineClip& clip) { return clipHasVisuals(clip); },
            [this](QWidget* parent, const QString& currentPath) {
                return QFileDialog::getExistingDirectory(
                    parent ? parent : this,
                    QStringLiteral("Choose Mask Frames Directory"),
                    currentPath.trimmed().isEmpty() ? QDir::homePath() : currentPath,
                    QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
            },
            [this](const QString& clipId) { openSamDetectorWindow(clipId); },
            [this](const QString& sourceClipId,
                   const QString& guidanceDirectory,
                   int guidanceGateRadius) {
                openBiRefNetDetectorWindow(
                    sourceClipId, guidanceDirectory, guidanceGateRadius);
            },
            [this](const QString& sourceClipId, const QString& stableSidecarId) {
                return m_timeline
                    ? maskMatteChildIdForSidecar(
                          m_timeline->clips(), sourceClipId, stableSidecarId)
                    : QString();
            },
            [this](const QString& sourceClipId, const QString& sidecarDirectory) {
                if (!m_timeline ||
                    !m_timeline->createOrReplaceMaskMatteForSidecar(
                        sourceClipId, sidecarDirectory, true)) {
                    return QString();
                }
                QString childId = maskMatteChildIdForSidecar(
                    m_timeline->clips(),
                    sourceClipId,
                    editor::masks::stableMaskSidecarId(sidecarDirectory));
                if (!childId.isEmpty()) {
                    return childId;
                }
                const TimelineClip* selected = m_timeline->selectedClip();
                return selected &&
                               selected->clipRole == ClipRole::MaskMatte &&
                               selected->linkedSourceClipId.trimmed() ==
                                   sourceClipId.trimmed()
                    ? selected->id
                    : QString();
            },
            [this](const QString& clipId) {
                if (m_timeline) {
                    m_timeline->setSelectedClipId(clipId);
                }
            },
            [this]() {
                if (!m_inspectorPane || !m_inspectorPane->tabs()) {
                    return false;
                }
                const int index = m_inspectorPane->tabs()->currentIndex();
                return index >= 0 &&
                       m_inspectorPane->tabs()->tabText(index).compare(
                           QStringLiteral("Masks"), Qt::CaseInsensitive) == 0;
            },
            [this](bool enabled) {
                if (m_preview) m_preview->setMaskFuzzyRemoveMode(enabled);
            }});
    m_maskTab->wire();
}

void EditorWindow::createCorrectionsTab()
{
    m_correctionsTab = std::make_unique<CorrectionsTab>(
        CorrectionsTab::Widgets{
            m_inspectorPane->correctionsClipLabel(),
            m_inspectorPane->correctionsStatusLabel(),
            m_inspectorPane->correctionsEnabledCheck(),
            m_inspectorPane->correctionsPolygonTable(),
            m_inspectorPane->correctionsVertexTable(),
            m_inspectorPane->correctionsDrawModeCheck(),
            m_inspectorPane->correctionsDrawPolygonButton(),
            m_inspectorPane->correctionsClosePolygonButton(),
            m_inspectorPane->correctionsCancelDraftButton(),
            m_inspectorPane->correctionsDeleteLastButton(),
            m_inspectorPane->correctionsClearAllButton()},
        CorrectionsTab::Dependencies{
            [this]() { return m_timeline ? m_timeline->selectedClip() : nullptr; },
            [this](const QString& id, const std::function<void(TimelineClip&)>& updater) {
                return m_timeline ? m_timeline->updateClipById(id, updater) : false;
            },
            [this]() {
                if (m_preview && m_timeline) {
                    m_preview->setTimelineTracks(m_timeline->tracks());
                    m_preview->setTimelineClips(m_timeline->clips());
                }
            },
            [this]() { if (m_inspectorPane) m_inspectorPane->refreshTab(QStringLiteral("Corrections")); },
            [this]() { scheduleSaveState(); },
            [this]() { pushHistorySnapshot(); },
            [this](const TimelineClip& clip) { return clipHasVisuals(clip); },
            [this]() { return m_correctionsEnabled; },
            [this](bool enabled) {
                m_correctionsEnabled = enabled;
                if (m_preview) {
                    m_preview->setCorrectionsEnabled(enabled);
                    if (m_timeline) {
                        m_preview->setTimelineClips(m_timeline->clips());
                    }
                }
                scheduleSaveState();
                pushHistorySnapshot();
            },
            [this](bool enabled) { if (m_preview) m_preview->setCorrectionDrawMode(enabled); },
            [this](int polygonIndex) {
                if (m_preview) {
                    m_preview->setSelectedCorrectionPolygon(polygonIndex);
                }
            },
            [this](const QVector<QPointF>& points) {
                if (m_preview) {
                    m_preview->setCorrectionDraftPoints(points);
                }
            },
            [this](TimelineWidget::ToolMode mode) { if (m_timeline) m_timeline->setToolMode(mode); },
            [this]() -> TimelineWidget::ToolMode { return m_timeline ? m_timeline->toolMode() : TimelineWidget::ToolMode::Select; }});
    m_correctionsTab->wire();
}

void EditorWindow::createTextTab()
{
    m_titlesTab = std::make_unique<TitlesTab>(
        TitlesTab::Widgets{
            m_inspectorPane->titlesInspectorClipLabel(),
            m_inspectorPane->titlesInspectorDetailsLabel(),
            m_inspectorPane->titleKeyframeTable(),
            m_inspectorPane->titleTextEdit(),
            m_inspectorPane->titleImagePathEdit(),
            m_inspectorPane->titleImageBrowseButton(),
            m_inspectorPane->titleImageArcFitCheck(),
            m_inspectorPane->titleImageArcPaddingSpin(),
            m_inspectorPane->titleImageScaleSpin(),
            m_inspectorPane->titleXSpin(),
            m_inspectorPane->titleYSpin(),
            m_inspectorPane->titleFontSizeSpin(),
            m_inspectorPane->titleOpacitySpin(),
            m_inspectorPane->titleSurfaceBrightnessSpin(),
            m_inspectorPane->titleHideReverseFacingCheck(),
            m_inspectorPane->titleFontCombo(),
            m_inspectorPane->titleBoldCheck(),
            m_inspectorPane->titleItalicCheck(),
            m_inspectorPane->titleColorButton(),
            m_inspectorPane->titleShadowEnabledCheck(),
            m_inspectorPane->titleShadowColorButton(),
            m_inspectorPane->titleShadowOpacitySpin(),
            m_inspectorPane->titleShadowOffsetXSpin(),
            m_inspectorPane->titleShadowOffsetYSpin(),
            m_inspectorPane->titleWindowEnabledCheck(),
            m_inspectorPane->titleWindowColorButton(),
            m_inspectorPane->titleWindowOpacitySpin(),
            m_inspectorPane->titleWindowPaddingSpin(),
            m_inspectorPane->titleWindowFrameEnabledCheck(),
            m_inspectorPane->titleWindowFrameColorButton(),
            m_inspectorPane->titleWindowFrameOpacitySpin(),
            m_inspectorPane->titleWindowFrameWidthSpin(),
            m_inspectorPane->titleWindowFrameGapSpin(),
            m_inspectorPane->titleTextMaterialCombo(),
            m_inspectorPane->titleWindowFrameMaterialCombo(),
            m_inspectorPane->titleTextPatternPathEdit(),
            m_inspectorPane->titleWindowFramePatternPathEdit(),
            m_inspectorPane->titleTextPatternScaleSpin(),
            m_inspectorPane->titleWindowFramePatternScaleSpin(),
            m_inspectorPane->titleTextExtrudeModeCombo(),
            m_inspectorPane->titleTextExtrudeDepthSpin(),
            m_inspectorPane->titleTextExtrudeBevelSpin(),
            m_inspectorPane->titleTextExtrudeQualitySpin(),
            m_inspectorPane->titleLifetimeAnimationCombo(),
            m_inspectorPane->titleLifetimeAnimationAmountSpin(),
            m_inspectorPane->applyTitleLifetimeAnimationButton(),
            m_inspectorPane->titleAutoScrollCheck(),
            m_inspectorPane->addTitleKeyframeButton(),
            m_inspectorPane->removeTitleKeyframeButton(),
            m_inspectorPane->titleCenterHorizontalButton(),
            m_inspectorPane->titleCenterVerticalButton()},
        TitlesTab::Dependencies{
            [this]() { return m_timeline ? m_timeline->selectedClip() : nullptr; },
            [this]() { return m_timeline ? m_timeline->selectedClip() : nullptr; },
            [this](const QString& id, const std::function<void(TimelineClip&)>& updater) {
                return m_timeline->updateClipById(id, updater);
            },
            [this](const TimelineClip& clip) { return clip.filePath; },
            [this](const TimelineClip& clip) { return clipHasVisuals(clip); },
            [this]() { scheduleSaveState(); },
            [this]() { pushHistorySnapshot(); },
            [this]() {
                if (m_inspectorPane) {
                    m_inspectorPane->refreshTab(QStringLiteral("Text"));
                    m_inspectorPane->refreshTab(QStringLiteral("Transform"));
                }
            },
            [this]() { m_preview->setTimelineTracks(m_timeline->tracks()); m_preview->setTimelineClips(m_timeline->clips()); },
            [this]() -> int64_t { return m_timeline ? m_timeline->currentFrame() : 0; },
            [this]() -> int64_t { return m_timeline && m_timeline->selectedClip() ? m_timeline->selectedClip()->startFrame : 0; },
            [this]() -> QString { return m_timeline ? m_timeline->selectedClipId() : QString(); },
            [this](int64_t frame) { setCurrentFrame(frame); },
            {},
            {}});
    m_titlesTab->wire();
}

void EditorWindow::createVideoKeyframeTab()
{
    m_videoKeyframeTab = std::make_unique<VideoKeyframeTab>(
        VideoKeyframeTab::Widgets{
            m_keyframesInspectorClipLabel, m_keyframesInspectorDetailsLabel,
            m_videoKeyframeTable, m_videoTranslationXSpin, m_videoTranslationYSpin,
            m_videoRotationSpin, m_videoScaleXSpin, m_videoScaleYSpin,
            m_inspectorPane->speakerOverlayTitle3DTransformCheckBox(),
            m_inspectorPane->speakerOverlayRotationXSpin(),
            m_inspectorPane->speakerOverlayRotationYSpin(),
            m_inspectorPane->speakerOverlayRotationZSpin(),
            m_inspectorPane->speakerOverlayDepthStartSpin(),
            m_inspectorPane->speakerOverlay3DScaleStartSpin(),
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            m_videoInterpolationCombo, m_mirrorHorizontalCheckBox,
            m_mirrorVerticalCheckBox, m_lockVideoScaleCheckBox,
            m_inspectorPane->sourceTransformLockCheckBox(),
            m_keyframeSpaceCheckBox, m_keyframeSkipAwareTimingCheckBox, m_keyframesAutoScrollCheckBox,
            m_keyframesFollowCurrentCheckBox, m_addVideoKeyframeButton, m_removeVideoKeyframeButton,
            m_centerTransformXButton, m_centerTransformYButton,
            m_flipHorizontalButton},
        VideoKeyframeTab::Dependencies{
            [this]() { return sourceClipForSelectedMaskMatte(m_timeline); },
            [this]() { return sourceClipForSelectedMaskMatte(m_timeline); },
            [this](const QString& id, const std::function<void(TimelineClip&)>& updater) {
                const TimelineClip* selected = m_timeline ? m_timeline->selectedClip() : nullptr;
                if (selected && selected->clipRole == ClipRole::TranscriptSubtitle &&
                    selected->id == id) {
                    return m_timeline->updateTranscriptSubtitleTransformById(id, updater);
                }
                return updateClipAndNormalizeMaskMattes(m_timeline, id, updater);
            },
            [this](const TimelineClip& clip) { return clip.filePath; },
            [this](const TimelineClip& clip) { return clipHasVisuals(clip); },
            [this]() { scheduleSaveState(); },
            [this]() { pushHistorySnapshot(); },
            [this]() { if (m_inspectorPane) m_inspectorPane->refreshTab(QStringLiteral("Transform")); },
            [this]() { m_preview->setTimelineTracks(m_timeline->tracks()); m_preview->setTimelineClips(m_timeline->clips()); },
            [this]() -> int64_t { return m_timeline ? m_timeline->currentFrame() : 0; },
            [this]() -> int64_t {
                const TimelineClip* clip = sourceClipForSelectedMaskMatte(m_timeline);
                return clip ? clip->startFrame : 0;
            },
            [this]() -> QString { return sourceClipIdForSelectedMaskMatte(m_timeline); },
            [this](int64_t frame) { setCurrentFrame(frame); },
            {},
            {}});
    m_videoKeyframeTab->wire();
}

void EditorWindow::createWarpKeyframeTab()
{
    m_warpKeyframeTab = std::make_unique<WarpKeyframeTab>(
        WarpKeyframeTab::Widgets{
            m_inspectorPane->warpInspectorClipLabel(),
            m_inspectorPane->warpInspectorDetailsLabel(),
            m_inspectorPane->warpKeyframeTable(),
            m_inspectorPane->speakerOverlayWarpXStartSpin(),
            m_inspectorPane->speakerOverlayWarpYStartSpin(),
            m_inspectorPane->speakerOverlayWarpPerspectiveStartSpin(),
            m_inspectorPane->surfaceWarpModeCombo(),
            m_inspectorPane->surfaceWarpAmountSpin(),
            m_inspectorPane->surfaceWarpRadiusSpin(),
            m_inspectorPane->surfaceWarpPhaseSpin(),
            m_inspectorPane->surfaceWarpSegmentsSpin(),
            m_inspectorPane->surfaceWarpBackground360CheckBox(),
            m_inspectorPane->warpInterpolationCombo(),
            m_inspectorPane->warpKeyframeSpaceCheckBox(),
            m_inspectorPane->warpKeyframeSkipAwareTimingCheckBox(),
            m_inspectorPane->warpKeyframesAutoScrollCheckBox(),
            m_inspectorPane->warpKeyframesFollowCurrentCheckBox(),
            m_inspectorPane->addWarpKeyframeButton(),
            m_inspectorPane->removeWarpKeyframeButton()},
        WarpKeyframeTab::Dependencies{
            [this]() { return sourceClipForSelectedMaskMatte(m_timeline); },
            [this]() { return sourceClipForSelectedMaskMatte(m_timeline); },
            [this](const QString& id, const std::function<void(TimelineClip&)>& updater) {
                return updateClipAndNormalizeMaskMattes(m_timeline, id, updater);
            },
            [this](const TimelineClip& clip) { return clip.filePath; },
            [this](const TimelineClip& clip) { return clipHasVisuals(clip); },
            [this]() { scheduleSaveState(); },
            [this]() { pushHistorySnapshot(); },
            [this]() { if (m_inspectorPane) m_inspectorPane->refreshTab(QStringLiteral("Warp")); },
            [this]() { m_preview->setTimelineTracks(m_timeline->tracks()); m_preview->setTimelineClips(m_timeline->clips()); },
            [this]() -> int64_t { return m_timeline ? m_timeline->currentFrame() : 0; },
            [this]() -> int64_t {
                const TimelineClip* clip = sourceClipForSelectedMaskMatte(m_timeline);
                return clip ? clip->startFrame : 0;
            },
            [this]() -> QString { return sourceClipIdForSelectedMaskMatte(m_timeline); },
            [this](int64_t frame) { setCurrentFrame(frame); },
            {},
            {}});
    m_warpKeyframeTab->wire();
}

void EditorWindow::createClipsTab()
{
    m_clipsTab = std::make_unique<ClipsTab>(
        ClipsTab::Widgets{m_inspectorPane->clipsTable()},
        ClipsTab::Dependencies{
            [this]() { return m_timeline ? m_timeline->clips() : QVector<TimelineClip>{}; },
            [this]() { return m_timeline ? m_timeline->tracks() : QVector<TimelineTrack>{}; },
            [this](const QString& clipId) { return m_timeline ? m_timeline->deleteClipById(clipId) : false; },
            [this](const QString& clipId) { if (m_timeline) m_timeline->setSelectedClipId(clipId); },
            [this](const QString& clipId, const std::function<void(TimelineClip&)>& updater) {
                return m_timeline ? m_timeline->updateClipById(clipId, updater) : false;
            },
            [this](int trackIndex, const std::function<void(TimelineTrack&)>& updater) {
                return m_timeline ? m_timeline->updateTrackByIndex(trackIndex, updater) : false;
            },
            [this]() { pushHistorySnapshot(); },
            [this]() { scheduleSaveState(); },
            [this](const QString& clipId) { openSamDetectorWindow(clipId); },
            [this](const QString& clipId) { openBiRefNetDetectorWindow(clipId); }});
    m_clipsTab->wire();
}

void EditorWindow::createHistoryTab()
{
    m_historyTab = std::make_unique<HistoryTab>(
        HistoryTab::Widgets{m_inspectorPane->historyTable()},
        HistoryTab::Dependencies{
            [this]() -> QJsonArray { return m_historyEntries; },
            [this]() -> int { return m_historyIndex; },
            [this](int index) { restoreToHistoryIndex(index); },
            [this]() { pushHistorySnapshot(); }});
    m_historyTab->wire();
}

void EditorWindow::createSyncTab()
{
    m_syncTab = std::make_unique<SyncTab>(
        SyncTab::Widgets{
            m_syncInspectorClipLabel,
            m_syncInspectorDetailsLabel,
            m_syncTable,
            m_clearAllSyncPointsButton},
        SyncTab::Dependencies{
            [this]() -> const TimelineClip* { return m_timeline ? m_timeline->selectedClip() : nullptr; },
            [this]() -> QVector<RenderSyncMarker> { return m_timeline ? m_timeline->renderSyncMarkers() : QVector<RenderSyncMarker>{}; },
            [this](const QVector<RenderSyncMarker>& markers) { if (m_timeline) m_timeline->setRenderSyncMarkers(markers); },
            [this]() -> int64_t { return m_timeline ? m_timeline->currentFrame() : 0; },
            [this](int64_t frame) { setCurrentFrame(frame); },
            [this](const QString& clipId) { return clipLabelForId(clipId); },
            [this](const QString& clipId) { return clipColorForId(clipId); },
            [this]() { scheduleSaveState(); },
            [this]() { pushHistorySnapshot(); },
            [this](int markerCount) -> bool {
                const int response = QMessageBox::question(
                    this,
                    QStringLiteral("Clear All Sync Points"),
                    QStringLiteral("Remove all %1 sync points from the timeline?").arg(markerCount),
                    QMessageBox::Yes | QMessageBox::No,
                    QMessageBox::No);
                return response == QMessageBox::Yes;
            },
            [this]() {
                QMessageBox::information(this,
                                         QStringLiteral("Clear Sync Points"),
                                         QStringLiteral("There are no sync points to clear."));
            }});
    m_syncTab->wire();
}

void EditorWindow::createTracksTab()
{
    m_tracksTab = std::make_unique<TracksTab>(
        TracksTab::Widgets{m_inspectorPane ? m_inspectorPane->tracksTable() : nullptr},
        TracksTab::Dependencies{
            [this]() -> QVector<TimelineTrack> { return m_timeline ? m_timeline->tracks() : QVector<TimelineTrack>{}; },
            [this](int trackIndex) -> bool { return m_timeline ? m_timeline->trackHasVisualClips(trackIndex) : false; },
            [this](int trackIndex) -> TrackVisualMode { return m_timeline ? m_timeline->trackVisualMode(trackIndex) : TrackVisualMode::Enabled; },
            [this](int trackIndex) -> bool { return m_timeline ? m_timeline->trackHasAudioClips(trackIndex) : false; },
            [this](int trackIndex) -> bool { return m_timeline ? m_timeline->trackAudioEnabled(trackIndex) : false; },
            [this](int trackIndex, TrackVisualMode mode) -> bool { return m_timeline ? m_timeline->updateTrackVisualMode(trackIndex, mode) : false; },
            [this](int trackIndex, bool enabled) -> bool { return m_timeline ? m_timeline->updateTrackAudioEnabled(trackIndex, enabled) : false; },
            [this](int trackIndex, qreal gain) -> bool {
                return m_timeline ? m_timeline->updateTrackByIndex(trackIndex, [gain](TimelineTrack& track) {
                    track.audioGain = qBound<qreal>(0.0, gain, 4.0);
                }) : false;
            },
            [this](int trackIndex, bool muted) -> bool {
                return m_timeline ? m_timeline->updateTrackByIndex(trackIndex, [muted](TimelineTrack& track) {
                    track.audioMuted = muted;
                }) : false;
            },
            [this](int trackIndex, bool solo) -> bool {
                return m_timeline ? m_timeline->updateTrackByIndex(trackIndex, [solo](TimelineTrack& track) {
                    track.audioSolo = solo;
                }) : false;
            },
            [this]() { if (m_inspectorPane) m_inspectorPane->refreshTab(QStringLiteral("Tracks")); },
            [this]() { scheduleSaveState(); },
            [this]() { pushHistorySnapshot(); }});
    m_tracksTab->wire();
}

void EditorWindow::createPropertiesTab()
{
    m_propertiesTab = std::make_unique<PropertiesTab>(
        PropertiesTab::Widgets{
            m_clipInspectorClipLabel,
            m_clipProxyUsageLabel,
            m_clipPlaybackSourceLabel,
            m_clipOriginalInfoLabel,
            m_clipProxyInfoLabel,
            m_clipPlaybackRateSpin,
            m_clipZLevelSpin,
            m_clipAutomaticZCheckBox,
            m_trackInspectorLabel,
            m_trackInspectorDetailsLabel,
            m_trackNameEdit,
            m_trackHeightSpin,
            m_trackVisualModeCombo,
            m_trackAudioEnabledCheckBox,
            m_trackCrossfadeSecondsSpin,
            m_trackCrossfadeButton},
        PropertiesTab::Dependencies{
            [this]() -> const TimelineClip* { return m_timeline ? m_timeline->selectedClip() : nullptr; },
            [this]() -> const TimelineTrack* { return m_timeline ? m_timeline->selectedTrack() : nullptr; },
            [this]() -> int { return m_timeline ? m_timeline->selectedTrackIndex() : -1; },
            [this]() -> QVector<TimelineClip> { return m_timeline ? m_timeline->clips() : QVector<TimelineClip>{}; },
            [this](const TimelineClip& clip) { return playbackProxyPathForClip(clip); },
            [this](const TimelineClip& clip) {
                TimelineClip effectivePreviewClip = clip;
                if (!(m_renderUseProxiesCheckBox && m_renderUseProxiesCheckBox->isChecked())) {
                    effectivePreviewClip.useProxy = false;
                    effectivePreviewClip.proxyPath.clear();
                }
                return playbackMediaPathForClip(effectivePreviewClip);
            },
            [this](const TimelineClip& clip, const MediaProbeResult* knownProbe) { return clipFileInfoSummary(clip.filePath, knownProbe); },
            [this](const QString& path) { return clipFileInfoSummary(path); },
            [this](const TimelineClip& clip) { return defaultProxyOutputPath(clip); }});
}

void EditorWindow::setupTabs()
{
    createOutputTab();
    createPipelineTab();
    createProfileTab();
    createProjectsTab();
    createTranscriptTab();
    createSpeakersTab();
    createGradingTab();
    createOpacityTab();
    createEffectsTab();
    createMaskTab();
    createCorrectionsTab();
    createTextTab();
    createVideoKeyframeTab();
    createWarpKeyframeTab();
    createClipsTab();
    createHistoryTab();
    createSyncTab();
    createTracksTab();
    createPropertiesTab();

    // Ensure correction draw mode is disabled when Corrections tab is not selected
    if (m_inspectorPane && m_inspectorPane->tabs()) {
        connect(m_inspectorPane->tabs(), &QTabWidget::currentChanged, this,
                [this](int index) {
            const QString tabName = m_inspectorPane->tabs()->tabText(index);
            syncAudioTabTimelineWaveforms();
            if (m_preview) {
                const bool isCorrectionsTab = tabName.compare(QStringLiteral("Corrections"), Qt::CaseInsensitive) == 0;
                const bool isTextTab = tabName.compare(QStringLiteral("Text"), Qt::CaseInsensitive) == 0;
                if (!isCorrectionsTab && m_preview->correctionDrawMode()) {
                    m_preview->setCorrectionDrawMode(false);
                    if (m_correctionsTab) {
                        m_correctionsTab->stopDrawing();
                    }
                }
                m_preview->setTitleOverlayInteractionOnly(isTextTab);

            }

            refreshInspectorTabByName(tabName);
        });
        syncAudioTabTimelineWaveforms();
        m_processingJobsRefreshTimer.setInterval(2000);
        connect(&m_processingJobsRefreshTimer, &QTimer::timeout, this, [this]() {
            if (!m_inspectorPane || !m_inspectorPane->tabs()) {
                return;
            }
            const int index = m_inspectorPane->tabs()->currentIndex();
            if (index >= 0 &&
                m_inspectorPane->tabs()->tabText(index).compare(QStringLiteral("Jobs"), Qt::CaseInsensitive) == 0) {
                refreshProcessingJobsTab();
            }
        });
        m_processingJobsRefreshTimer.start();
    }
    if (m_inspectorPane && m_inspectorPane->speakersSubtabs()) {
        connect(m_inspectorPane->speakersSubtabs(), &QTabWidget::currentChanged, this,
                [this](int) {
            if (!m_inspectorPane || !m_inspectorPane->tabs()) {
                return;
            }
            const QString inspectorTabName =
                m_inspectorPane->tabs()->tabText(m_inspectorPane->tabs()->currentIndex());
            if (inspectorTabName.compare(QStringLiteral("Speakers"), Qt::CaseInsensitive) == 0 &&
                m_speakersTab) {
                const QString speakersSubtabName =
                    m_inspectorPane->speakersSubtabs()->tabText(
                        m_inspectorPane->speakersSubtabs()->currentIndex());
                m_speakersTab->refreshForSubtab(speakersSubtabName);
            }
        });
    }
}

void EditorWindow::setupInspectorRefreshRouting()
{
    connect(m_inspectorPane, &InspectorPane::refreshCurrentTabRequested, this, [this]() {
        QElapsedTimer refreshTimer;
        refreshTimer.start();
        refreshCurrentInspectorTab();

        const qint64 elapsedMs = refreshTimer.elapsed();
        m_lastInspectorRefreshDurationMs.store(elapsedMs);
        qint64 maxDuration = m_maxInspectorRefreshDurationMs.load();
        while (elapsedMs > maxDuration &&
               !m_maxInspectorRefreshDurationMs.compare_exchange_weak(maxDuration, elapsedMs)) {
        }
        constexpr qint64 kSlowInspectorRefreshThresholdMs = 30;
        if (elapsedMs >= kSlowInspectorRefreshThresholdMs) {
            m_inspectorRefreshSlowCount.fetch_add(1);
            if (debugPlaybackWarnEnabled()) {
                qWarning().noquote()
                    << QStringLiteral("[PLAYBACK WARN] slow inspector refresh: %1 ms")
                           .arg(elapsedMs);
            }
        } else if (debugPlaybackVerboseEnabled()) {
            playbackTrace(QStringLiteral("EditorWindow::setupInspectorRefreshRouting.refresh"),
                          QStringLiteral("elapsed_ms=%1").arg(elapsedMs));
        }
    });
    connect(m_inspectorPane, &InspectorPane::refreshTabRequested, this, [this](const QString& tabName) {
        QElapsedTimer refreshTimer;
        refreshTimer.start();
        refreshInspectorTabByName(tabName);

        const qint64 elapsedMs = refreshTimer.elapsed();
        m_lastInspectorRefreshDurationMs.store(elapsedMs);
        qint64 maxDuration = m_maxInspectorRefreshDurationMs.load();
        while (elapsedMs > maxDuration &&
               !m_maxInspectorRefreshDurationMs.compare_exchange_weak(maxDuration, elapsedMs)) {
        }
        constexpr qint64 kSlowInspectorRefreshThresholdMs = 30;
        if (elapsedMs >= kSlowInspectorRefreshThresholdMs) {
            m_inspectorRefreshSlowCount.fetch_add(1);
            if (debugPlaybackWarnEnabled()) {
                qWarning().noquote()
                    << QStringLiteral("[PLAYBACK WARN] slow inspector refresh: %1 ms")
                           .arg(elapsedMs);
            }
        } else if (debugPlaybackVerboseEnabled()) {
            playbackTrace(QStringLiteral("EditorWindow::setupInspectorRefreshRouting.refresh"),
                          QStringLiteral("elapsed_ms=%1").arg(elapsedMs));
        }
    });
}
