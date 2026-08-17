#include "output_tab.h"
#include "debug_controls.h"
#include "output_export_range_limit.h"
#include "render_runtime_controls.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QWidget>

#include <cmath>

#include "render.h"
#include "timeline_fps.h"

namespace {

double normalizedExportSpeed(double speed)
{
    return std::isfinite(speed) && speed > 0.001 ? speed : 1.0;
}

QString exportSpeedSuffix(double speed)
{
    QString value = QString::number(normalizedExportSpeed(speed), 'f', 3);
    while (value.contains(QLatin1Char('.')) && value.endsWith(QLatin1Char('0'))) {
        value.chop(1);
    }
    if (value.endsWith(QLatin1Char('.'))) {
        value.chop(1);
    }
    return QStringLiteral("_%1x").arg(value);
}

QString stripExportSpeedSuffix(QString baseName)
{
    static const QRegularExpression speedSuffixPattern(
        QStringLiteral("_[0-9]+(?:\\.[0-9]+)?x$"));
    baseName.remove(speedSuffixPattern);
    return baseName.trimmed().isEmpty() ? QStringLiteral("render") : baseName;
}

QString baseNameWithExportSpeed(const QString& baseName, double speed)
{
    return stripExportSpeedSuffix(baseName) + exportSpeedSuffix(speed);
}

bool isSafeRenderCacheRoot(const QString& path)
{
    const QFileInfo info(path);
    const QString absolutePath = info.absoluteFilePath();
    return !absolutePath.isEmpty() &&
           QDir(absolutePath).isAbsolute() &&
           info.fileName().endsWith(QStringLiteral(".jcut-render-cache")) &&
           info.fileName().size() > QStringLiteral(".jcut-render-cache").size();
}

QWidget* outputDialogParent(const OutputTab::Widgets& widgets)
{
    if (widgets.renderButton && widgets.renderButton->window()) {
        return widgets.renderButton->window();
    }
    if (widgets.outputFormatCombo && widgets.outputFormatCombo->window()) {
        return widgets.outputFormatCombo->window();
    }
    if (widgets.outputWidthSpin && widgets.outputWidthSpin->window()) {
        return widgets.outputWidthSpin->window();
    }
    return nullptr;
}

QString chooseRenderOutputPath(QWidget* parent,
                               const QString& title,
                               const QString& defaultPath,
                               const QString& outputFormat)
{
    QFileDialog dialog(parent, title, defaultPath);
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setNameFilter(
        QStringLiteral("Video Files (*.%1);;All Files (*)").arg(outputFormat));
    dialog.selectFile(defaultPath);
    dialog.setOption(QFileDialog::DontUseNativeDialog, true);
    if (dialog.exec() != QDialog::Accepted) {
        return QString();
    }
    const QStringList selectedFiles = dialog.selectedFiles();
    return selectedFiles.isEmpty() ? QString() : selectedFiles.constFirst();
}

} // namespace

OutputTab::OutputTab(const Widgets& widgets, const Dependencies& deps, QObject* parent)
    : QObject(parent)
    , m_widgets(widgets)
    , m_deps(deps)
{
    // Initialize output format combo box with video formats only
    if (m_widgets.outputFormatCombo) {
        m_widgets.outputFormatCombo->clear();
        // Video formats only - no image formats
        m_widgets.outputFormatCombo->addItem("MP4", "mp4");
        m_widgets.outputFormatCombo->addItem("MOV", "mov");
        m_widgets.outputFormatCombo->addItem("AVI", "avi");
        m_widgets.outputFormatCombo->addItem("MKV", "mkv");
        m_widgets.outputFormatCombo->addItem("WebM", "webm");
        // Set default to MP4
        m_widgets.outputFormatCombo->setCurrentIndex(0);
    }
    
    // Initialize image sequence format combo box
    if (m_widgets.imageSequenceFormatCombo) {
        m_widgets.imageSequenceFormatCombo->clear();
        m_widgets.imageSequenceFormatCombo->addItem("PNG (lossless)", "png");
        m_widgets.imageSequenceFormatCombo->addItem("JPEG", "jpeg");
        m_widgets.imageSequenceFormatCombo->addItem("WEBP", "webp");
        m_widgets.imageSequenceFormatCombo->setCurrentIndex(0);
        // Initially disabled until checkbox is checked
        m_widgets.imageSequenceFormatCombo->setEnabled(false);
    }
    
    // Set checkbox label if not already set
    if (m_widgets.incrementalRenderCheckBox) {
        m_widgets.incrementalRenderCheckBox->setText(
            QStringLiteral("Incremental chunked render"));
        m_widgets.incrementalRenderCheckBox->setToolTip(
            QStringLiteral("Render resumable encoded chunks and assemble "
                           "them into the final video. Disable for one "
                           "continuous export without chunk checkpoints."));
    }
    if (m_widgets.exportFirstThirtySecondsCheckBox) {
        m_widgets.exportFirstThirtySecondsCheckBox->setText(
            QStringLiteral("Export first 30 seconds only"));
        m_widgets.exportFirstThirtySecondsCheckBox->setToolTip(
            QStringLiteral("Limit this export to the first 30 seconds of final output. "
                           "Timeline export ranges are not modified."));
    }
    if (m_widgets.segmentPrewarmAutotuneCheckBox) {
        m_widgets.segmentPrewarmAutotuneCheckBox->setText(
            QStringLiteral("Auto-tune segment prewarming"));
        m_widgets.segmentPrewarmAutotuneCheckBox->setChecked(
            render_detail::renderSegmentDecodeLookaheadAutotuneEnabled());
        m_widgets.segmentPrewarmAutotuneCheckBox->setToolTip(
            QStringLiteral("Adjust export decode lookahead from observed "
                           "segment-boundary waits. Changes apply to an active "
                           "render at subsequent segment boundaries."));
    }
    if (m_widgets.instagramSafeAreaGuidesCheckBox) {
        m_widgets.instagramSafeAreaGuidesCheckBox->setText(
            QStringLiteral("Render Instagram 250px safe-area guides"));
        m_widgets.instagramSafeAreaGuidesCheckBox->setToolTip(
            QStringLiteral("Draw top and bottom horizontal guide lines 250 output pixels from the frame edge. "
                           "Disabled is pipeline passthrough."));
        m_widgets.instagramSafeAreaGuidesCheckBox->setChecked(false);
    }
    if (m_widgets.alignmentGridGuidesCheckBox) {
        m_widgets.alignmentGridGuidesCheckBox->setText(
            QStringLiteral("Render 3x3 alignment grid"));
        m_widgets.alignmentGridGuidesCheckBox->setToolTip(
            QStringLiteral("Draw 3x3 output-space alignment guide lines in preview and export. "
                           "Disabled is pipeline passthrough."));
        m_widgets.alignmentGridGuidesCheckBox->setChecked(false);
    }
    if (m_widgets.createImageSequenceCheckBox) {
        m_widgets.createImageSequenceCheckBox->setText("Create intermediate image sequence");
    }
    updateIncrementalRenderAvailability();
}

void OutputTab::wire()
{
    if (m_widgets.outputWidthSpin) {
        connect(m_widgets.outputWidthSpin, qOverload<int>(&QSpinBox::valueChanged),
                this, &OutputTab::onOutputWidthChanged);
    }
    if (m_widgets.outputHeightSpin) {
        connect(m_widgets.outputHeightSpin, qOverload<int>(&QSpinBox::valueChanged),
                this, &OutputTab::onOutputHeightChanged);
    }
    if (m_widgets.outputFpsSpin) {
        connect(m_widgets.outputFpsSpin, qOverload<double>(&QDoubleSpinBox::valueChanged),
                this, &OutputTab::onOutputFpsChanged);
    }
    if (m_widgets.exportStartSpin) {
        connect(m_widgets.exportStartSpin, qOverload<int>(&QSpinBox::valueChanged),
                this, &OutputTab::onExportStartChanged);
    }
    if (m_widgets.exportEndSpin) {
        connect(m_widgets.exportEndSpin, qOverload<int>(&QSpinBox::valueChanged),
                this, &OutputTab::onExportEndChanged);
    }
    if (m_widgets.outputFormatCombo) {
        connect(m_widgets.outputFormatCombo, qOverload<int>(&QComboBox::currentIndexChanged),
                this, &OutputTab::onOutputFormatChanged);
    }
    if (m_widgets.renderUseProxiesCheckBox) {
        connect(m_widgets.renderUseProxiesCheckBox, &QCheckBox::toggled,
                this, &OutputTab::onRenderUseProxiesToggled);
    }
    if (m_widgets.incrementalRenderCheckBox) {
        connect(m_widgets.incrementalRenderCheckBox, &QCheckBox::toggled,
                this, &OutputTab::onIncrementalRenderToggled);
    }
    if (m_widgets.exportFirstThirtySecondsCheckBox) {
        connect(m_widgets.exportFirstThirtySecondsCheckBox, &QCheckBox::toggled,
                this, &OutputTab::onExportFirstThirtySecondsToggled);
    }
    if (m_widgets.segmentPrewarmAutotuneCheckBox) {
        connect(m_widgets.segmentPrewarmAutotuneCheckBox, &QCheckBox::toggled,
                this, &OutputTab::onSegmentPrewarmAutotuneToggled);
    }
    if (m_widgets.masterOutputAudioDelayMsSpin) {
        connect(m_widgets.masterOutputAudioDelayMsSpin,
                qOverload<int>(&QSpinBox::valueChanged),
                this,
                &OutputTab::onMasterOutputAudioDelayMsChanged);
    }
    if (m_widgets.masterOutputSubtitleOffsetMsSpin) {
        connect(m_widgets.masterOutputSubtitleOffsetMsSpin,
                qOverload<int>(&QSpinBox::valueChanged),
                this,
                &OutputTab::onMasterOutputSubtitleOffsetMsChanged);
    }
    if (m_widgets.outputPlaybackCacheFallbackCheckBox) {
        connect(m_widgets.outputPlaybackCacheFallbackCheckBox, &QCheckBox::toggled,
                this, &OutputTab::onOutputPlaybackCacheFallbackToggled);
    }
    if (m_widgets.outputLeadPrefetchEnabledCheckBox) {
        connect(m_widgets.outputLeadPrefetchEnabledCheckBox, &QCheckBox::toggled,
                this, &OutputTab::onOutputLeadPrefetchEnabledToggled);
    }
    if (m_widgets.outputLeadPrefetchCountSpin) {
        connect(m_widgets.outputLeadPrefetchCountSpin, qOverload<int>(&QSpinBox::valueChanged),
                this, &OutputTab::onOutputLeadPrefetchCountChanged);
    }
    if (m_widgets.outputPlaybackWindowAheadSpin) {
        connect(m_widgets.outputPlaybackWindowAheadSpin, qOverload<int>(&QSpinBox::valueChanged),
                this, &OutputTab::onOutputPlaybackWindowAheadChanged);
    }
    if (m_widgets.outputVisibleQueueReserveSpin) {
        connect(m_widgets.outputVisibleQueueReserveSpin, qOverload<int>(&QSpinBox::valueChanged),
                this, &OutputTab::onOutputVisibleQueueReserveChanged);
    }
    if (m_widgets.outputPrefetchMaxQueueDepthSpin) {
        connect(m_widgets.outputPrefetchMaxQueueDepthSpin, qOverload<int>(&QSpinBox::valueChanged),
                this, &OutputTab::onOutputPrefetchMaxQueueDepthChanged);
    }
    if (m_widgets.outputPrefetchMaxInflightSpin) {
        connect(m_widgets.outputPrefetchMaxInflightSpin, qOverload<int>(&QSpinBox::valueChanged),
                this, &OutputTab::onOutputPrefetchMaxInflightChanged);
    }
    if (m_widgets.outputPrefetchMaxPerTickSpin) {
        connect(m_widgets.outputPrefetchMaxPerTickSpin, qOverload<int>(&QSpinBox::valueChanged),
                this, &OutputTab::onOutputPrefetchMaxPerTickChanged);
    }
    if (m_widgets.outputPrefetchSkipVisiblePendingThresholdSpin) {
        connect(m_widgets.outputPrefetchSkipVisiblePendingThresholdSpin, qOverload<int>(&QSpinBox::valueChanged),
                this, &OutputTab::onOutputPrefetchSkipVisiblePendingThresholdChanged);
    }
    if (m_widgets.outputDecoderLaneCountSpin) {
        connect(m_widgets.outputDecoderLaneCountSpin, qOverload<int>(&QSpinBox::valueChanged),
                this, &OutputTab::onOutputDecoderLaneCountChanged);
    }
    if (m_widgets.outputDecodeModeCombo) {
        connect(m_widgets.outputDecodeModeCombo, qOverload<int>(&QComboBox::currentIndexChanged),
                this, &OutputTab::onOutputDecodeModeChanged);
    }
    if (m_widgets.outputDeterministicPipelineCheckBox) {
        connect(m_widgets.outputDeterministicPipelineCheckBox, &QCheckBox::toggled,
                this, &OutputTab::onOutputDeterministicPipelineToggled);
    }
    if (m_widgets.instagramSafeAreaGuidesCheckBox) {
        connect(m_widgets.instagramSafeAreaGuidesCheckBox, &QCheckBox::toggled,
                this, [this](bool checked) {
                    if (m_deps.scheduleSaveState) {
                        m_deps.scheduleSaveState();
                    }
                });
    }
    if (m_widgets.alignmentGridGuidesCheckBox) {
        connect(m_widgets.alignmentGridGuidesCheckBox, &QCheckBox::toggled,
                this, [this](bool checked) {
                    if (m_deps.scheduleSaveState) {
                        m_deps.scheduleSaveState();
                    }
                });
    }
    if (m_widgets.outputResetPipelineDefaultsButton) {
        connect(m_widgets.outputResetPipelineDefaultsButton, &QPushButton::clicked,
                this, &OutputTab::onOutputResetPipelineDefaultsClicked);
    }
    if (m_widgets.autosaveIntervalMinutesSpin) {
        connect(m_widgets.autosaveIntervalMinutesSpin, qOverload<int>(&QSpinBox::valueChanged),
                this, &OutputTab::onAutosaveIntervalMinutesChanged);
    }
    if (m_widgets.autosaveMaxBackupsSpin) {
        connect(m_widgets.autosaveMaxBackupsSpin, qOverload<int>(&QSpinBox::valueChanged),
                this, &OutputTab::onAutosaveMaxBackupsChanged);
    }
    if (m_widgets.historyMaxEntriesSpin) {
        connect(m_widgets.historyMaxEntriesSpin, qOverload<int>(&QSpinBox::valueChanged),
                this, &OutputTab::onHistoryMaxEntriesChanged);
    }
    if (m_widgets.historyMaxMegabytesSpin) {
        connect(m_widgets.historyMaxMegabytesSpin, qOverload<int>(&QSpinBox::valueChanged),
                this, &OutputTab::onHistoryMaxMegabytesChanged);
    }
    if (m_widgets.createImageSequenceCheckBox) {
        connect(m_widgets.createImageSequenceCheckBox, &QCheckBox::toggled,
                this, [this](bool checked) {
                    if (m_widgets.imageSequenceFormatCombo) {
                        m_widgets.imageSequenceFormatCombo->setEnabled(checked);
                    }
                    if (m_deps.scheduleSaveState) {
                        m_deps.scheduleSaveState();
                    }
                });
    }
    if (m_widgets.imageSequenceFormatCombo) {
        connect(m_widgets.imageSequenceFormatCombo, qOverload<int>(&QComboBox::currentIndexChanged),
                this, [this](int) {
                    if (m_deps.scheduleSaveState) {
                        m_deps.scheduleSaveState();
                    }
                });
    }
    if (m_widgets.renderButton) {
        connect(m_widgets.renderButton, &QPushButton::clicked,
                this, &OutputTab::onRenderClicked);
    }
    if (m_widgets.clearRenderCacheButton) {
        connect(m_widgets.clearRenderCacheButton, &QPushButton::clicked,
                this, &OutputTab::onClearRenderCacheClicked);
    }
}

void OutputTab::refresh()
{
    if (m_updating ||
        !m_widgets.outputWidthSpin ||
        !m_widgets.outputHeightSpin ||
        !m_widgets.exportStartSpin ||
        !m_widgets.exportEndSpin) {
        return;
    }

    m_updating = true;

    const bool hasTimeline = m_deps.hasTimeline && m_deps.hasTimeline();
    const QVector<ExportRangeSegment> ranges =
        m_deps.effectivePlaybackRanges ? m_deps.effectivePlaybackRanges() : QVector<ExportRangeSegment>{};
    const int64_t startFrame = ranges.isEmpty() ? 0 : ranges.constFirst().startFrame;
    const int64_t endFrame = ranges.isEmpty() ? 0 : ranges.constLast().endFrame;

    {
        QSignalBlocker startBlocker(m_widgets.exportStartSpin);
        QSignalBlocker endBlocker(m_widgets.exportEndSpin);
        m_widgets.exportStartSpin->setEnabled(hasTimeline);
        m_widgets.exportEndSpin->setEnabled(hasTimeline);
        m_widgets.exportStartSpin->setValue(static_cast<int>(startFrame));
        m_widgets.exportEndSpin->setValue(static_cast<int>(endFrame));
    }
    if (m_widgets.autosaveIntervalMinutesSpin && m_deps.autosaveIntervalMinutes) {
        QSignalBlocker blocker(m_widgets.autosaveIntervalMinutesSpin);
        m_widgets.autosaveIntervalMinutesSpin->setValue(m_deps.autosaveIntervalMinutes());
    }
    if (m_widgets.autosaveMaxBackupsSpin && m_deps.autosaveMaxBackups) {
        QSignalBlocker blocker(m_widgets.autosaveMaxBackupsSpin);
        m_widgets.autosaveMaxBackupsSpin->setValue(m_deps.autosaveMaxBackups());
    }
    if (m_widgets.historyMaxEntriesSpin && m_deps.historyMaxEntries) {
        QSignalBlocker blocker(m_widgets.historyMaxEntriesSpin);
        m_widgets.historyMaxEntriesSpin->setValue(m_deps.historyMaxEntries());
    }
    if (m_widgets.historyMaxMegabytesSpin && m_deps.historyMaxMegabytes) {
        QSignalBlocker blocker(m_widgets.historyMaxMegabytesSpin);
        m_widgets.historyMaxMegabytesSpin->setValue(m_deps.historyMaxMegabytes());
    }
    if (m_widgets.outputPlaybackCacheFallbackCheckBox) {
        QSignalBlocker blocker(m_widgets.outputPlaybackCacheFallbackCheckBox);
        m_widgets.outputPlaybackCacheFallbackCheckBox->setChecked(editor::debugPlaybackCacheFallbackEnabled());
    }
    if (m_widgets.segmentPrewarmAutotuneCheckBox) {
        QSignalBlocker blocker(m_widgets.segmentPrewarmAutotuneCheckBox);
        m_widgets.segmentPrewarmAutotuneCheckBox->setChecked(
            render_detail::renderSegmentDecodeLookaheadAutotuneEnabled());
    }
    if (m_widgets.outputLeadPrefetchEnabledCheckBox) {
        QSignalBlocker blocker(m_widgets.outputLeadPrefetchEnabledCheckBox);
        m_widgets.outputLeadPrefetchEnabledCheckBox->setChecked(editor::debugLeadPrefetchEnabled());
    }
    if (m_widgets.outputLeadPrefetchCountSpin) {
        QSignalBlocker blocker(m_widgets.outputLeadPrefetchCountSpin);
        m_widgets.outputLeadPrefetchCountSpin->setValue(editor::debugLeadPrefetchCount());
        if (m_widgets.outputLeadPrefetchEnabledCheckBox) {
            m_widgets.outputLeadPrefetchCountSpin->setEnabled(
                m_widgets.outputLeadPrefetchEnabledCheckBox->isChecked());
        }
    }
    if (m_widgets.outputPlaybackWindowAheadSpin) {
        QSignalBlocker blocker(m_widgets.outputPlaybackWindowAheadSpin);
        m_widgets.outputPlaybackWindowAheadSpin->setValue(editor::debugPlaybackWindowAhead());
    }
    if (m_widgets.outputVisibleQueueReserveSpin) {
        QSignalBlocker blocker(m_widgets.outputVisibleQueueReserveSpin);
        m_widgets.outputVisibleQueueReserveSpin->setValue(editor::debugVisibleQueueReserve());
    }
    if (m_widgets.outputPrefetchMaxQueueDepthSpin) {
        QSignalBlocker blocker(m_widgets.outputPrefetchMaxQueueDepthSpin);
        m_widgets.outputPrefetchMaxQueueDepthSpin->setValue(editor::debugPrefetchMaxQueueDepth());
    }
    if (m_widgets.outputPrefetchMaxInflightSpin) {
        QSignalBlocker blocker(m_widgets.outputPrefetchMaxInflightSpin);
        m_widgets.outputPrefetchMaxInflightSpin->setValue(editor::debugPrefetchMaxInflight());
    }
    if (m_widgets.outputPrefetchMaxPerTickSpin) {
        QSignalBlocker blocker(m_widgets.outputPrefetchMaxPerTickSpin);
        m_widgets.outputPrefetchMaxPerTickSpin->setValue(editor::debugPrefetchMaxPerTick());
    }
    if (m_widgets.outputPrefetchSkipVisiblePendingThresholdSpin) {
        QSignalBlocker blocker(m_widgets.outputPrefetchSkipVisiblePendingThresholdSpin);
        m_widgets.outputPrefetchSkipVisiblePendingThresholdSpin->setValue(editor::debugPrefetchSkipVisiblePendingThreshold());
    }
    if (m_widgets.outputDecoderLaneCountSpin) {
        QSignalBlocker blocker(m_widgets.outputDecoderLaneCountSpin);
        m_widgets.outputDecoderLaneCountSpin->setValue(editor::debugDecoderLaneCount());
    }
    if (m_widgets.outputDecodeModeCombo) {
        QSignalBlocker blocker(m_widgets.outputDecodeModeCombo);
        const QString decodeMode = editor::decodePreferenceToString(editor::debugDecodePreference());
        const int index = m_widgets.outputDecodeModeCombo->findData(decodeMode);
        if (index >= 0) {
            m_widgets.outputDecodeModeCombo->setCurrentIndex(index);
        }
    }
    if (m_widgets.outputDeterministicPipelineCheckBox) {
        QSignalBlocker blocker(m_widgets.outputDeterministicPipelineCheckBox);
        m_widgets.outputDeterministicPipelineCheckBox->setChecked(
            editor::debugDeterministicPipelineEnabled());
    }

    updateRangeSummary();
    updateRenderCacheStatus();
    updateRenderButtonState();
    updateIncrementalRenderAvailability();
    m_updating = false;
}

void OutputTab::applyRangeFromInspector()
{
    if (m_updating ||
        !m_deps.hasTimeline || !m_deps.hasTimeline() ||
        !m_widgets.exportStartSpin ||
        !m_widgets.exportEndSpin ||
        !m_deps.setExportRange) {
        return;
    }

    const int64_t startFrame = qMin<int64_t>(m_widgets.exportStartSpin->value(),
                                             m_widgets.exportEndSpin->value());
    const int64_t endFrame = qMax<int64_t>(m_widgets.exportStartSpin->value(),
                                           m_widgets.exportEndSpin->value());
    m_deps.setExportRange(startFrame, endFrame);
    refresh();
}

void OutputTab::renderFromInspector()
{
    if (!m_deps.hasTimeline || !m_deps.hasTimeline() ||
        !m_deps.hasClips || !m_deps.hasClips() ||
        !m_deps.renderTimeline) {
        return;
    }

    if (m_deps.stopPlayback) {
        m_deps.stopPlayback();
    }

    jcut::render::RenderRequestCore request;
    request.outputFormat = (m_widgets.outputFormatCombo
        ? m_widgets.outputFormatCombo->currentData().toString()
        : QStringLiteral("mp4")).toStdString();
    if (request.outputFormat.empty()) {
        request.outputFormat = "mp4";
    }

    const QString outputFormat = QString::fromStdString(request.outputFormat);
    const double outputSpeed = normalizedExportSpeed(
        m_deps.playbackSpeed ? m_deps.playbackSpeed() : 1.0);
    const QString defaultBaseName = baseNameWithExportSpeed(QStringLiteral("render"), outputSpeed);
    const QString defaultFileName = QStringLiteral("%1.%2").arg(defaultBaseName, outputFormat);
    QString defaultPath = defaultFileName;
    QString rememberedPath;
    if (m_deps.lastRenderOutputPath) {
        const QString previousPath = m_deps.lastRenderOutputPath();
        if (!previousPath.isEmpty()) {
            QFileInfo previousInfo(previousPath);
            const QString completeBaseName = previousInfo.completeBaseName().isEmpty()
                                                 ? QStringLiteral("render")
                                                 : previousInfo.completeBaseName();
            defaultPath = previousInfo.dir().filePath(
                QStringLiteral("%1.%2").arg(baseNameWithExportSpeed(completeBaseName, outputSpeed), outputFormat));
            rememberedPath = defaultPath;
        }
    }

    QWidget* const dialogParent = outputDialogParent(m_widgets);
    QString selectedPath = rememberedPath;
    if (selectedPath.isEmpty()) {
        selectedPath = chooseRenderOutputPath(
            dialogParent,
            QStringLiteral("Render Output"),
            defaultPath,
            outputFormat);
        if (selectedPath.isEmpty()) {
            return;
        }
    } else if (QFileInfo::exists(selectedPath)) {
        QMessageBox prompt(dialogParent);
        prompt.setIcon(QMessageBox::Question);
        prompt.setWindowTitle(QStringLiteral("Render Output"));
        prompt.setText(QStringLiteral("Use the previous render target?"));
        prompt.setInformativeText(QDir::toNativeSeparators(selectedPath));
        QPushButton* overwriteButton = prompt.addButton(QStringLiteral("Overwrite"), QMessageBox::AcceptRole);
        QPushButton* chooseNewButton = prompt.addButton(QStringLiteral("Choose New..."), QMessageBox::ActionRole);
        prompt.addButton(QMessageBox::Cancel);
        prompt.setDefaultButton(overwriteButton);
        prompt.exec();

        if (prompt.clickedButton() == chooseNewButton) {
            selectedPath = chooseRenderOutputPath(
                dialogParent,
                QStringLiteral("Render Output"),
                defaultPath,
                outputFormat);
            if (selectedPath.isEmpty()) {
                return;
            }
        } else if (prompt.clickedButton() != overwriteButton) {
            return;
        }
    }
    request.outputPath = selectedPath.toStdString();
    if (m_deps.setLastRenderOutputPath) {
        m_deps.setLastRenderOutputPath(selectedPath);
    }
    updateRenderCacheStatus();

    request.outputSize = {
        m_widgets.outputWidthSpin ? m_widgets.outputWidthSpin->value() : 1080,
        m_widgets.outputHeightSpin ? m_widgets.outputHeightSpin->value() : 1920};
    request.outputFps = m_widgets.outputFpsSpin
        ? m_widgets.outputFpsSpin->value()
        : static_cast<double>(kTimelineFps);
    request.playbackSpeed = outputSpeed;
    request.useProxyMedia = m_widgets.renderUseProxiesCheckBox &&
                            m_widgets.renderUseProxiesCheckBox->isChecked();
    request.incrementalExport =
        m_widgets.incrementalRenderCheckBox &&
        m_widgets.incrementalRenderCheckBox->isChecked();
    request.masterOutputAudioDelayMs =
        m_widgets.masterOutputAudioDelayMsSpin
        ? m_widgets.masterOutputAudioDelayMsSpin->value()
        : jcut::audio::kDefaultMasterOutputAudioDelayMs;
    request.masterOutputSubtitleOffsetMs =
        m_widgets.masterOutputSubtitleOffsetMsSpin
        ? m_widgets.masterOutputSubtitleOffsetMsSpin->value()
        : jcut::subtitle::kDefaultMasterOutputOffsetMs;
    request.instagramSafeAreaGuides =
        m_widgets.instagramSafeAreaGuidesCheckBox &&
        m_widgets.instagramSafeAreaGuidesCheckBox->isChecked();
    request.alignmentGridGuides =
        m_widgets.alignmentGridGuidesCheckBox &&
        m_widgets.alignmentGridGuidesCheckBox->isChecked();
    request.speechFilterApplied =
        m_deps.speechFilterEnabled && m_deps.speechFilterEnabled();
    
    // Image sequence settings
    request.createVideoFromImageSequence = m_widgets.createImageSequenceCheckBox &&
                                           m_widgets.createImageSequenceCheckBox->isChecked();
    if (request.createVideoFromImageSequence && m_widgets.imageSequenceFormatCombo) {
        request.imageSequenceFormat = m_widgets.imageSequenceFormatCombo->currentData().toString().toStdString();
        if (request.imageSequenceFormat.empty()) {
            request.imageSequenceFormat = "jpeg";
        }
    }
    QVector<ExportRangeSegment> exportRanges = m_deps.effectivePlaybackRanges
        ? m_deps.effectivePlaybackRanges()
        : QVector<ExportRangeSegment>{};
    if (exportRanges.isEmpty()) {
        const int64_t startFrame =
            m_deps.exportStartFrame ? m_deps.exportStartFrame() : 0;
        const int64_t endFrame =
            m_deps.exportEndFrame ? m_deps.exportEndFrame() : startFrame;
        exportRanges.push_back(ExportRangeSegment{
            qMin(startFrame, endFrame), qMax(startFrame, endFrame)});
    }
    if (m_widgets.exportFirstThirtySecondsCheckBox &&
        m_widgets.exportFirstThirtySecondsCheckBox->isChecked()) {
        exportRanges = limitExportRangesToOutputSeconds(
            exportRanges, outputSpeed, 30);
    }
    request.exportRangeCount = static_cast<std::size_t>(exportRanges.size());
    request.outputMode = request.createVideoFromImageSequence
        ? jcut::render::RenderOutputMode::EncodedFileAndImageSequence
        : jcut::render::RenderOutputMode::EncodedFile;
    request.exportStartFrame = exportRanges.constFirst().startFrame;
    request.exportEndFrame = exportRanges.constLast().endFrame;

    m_deps.renderTimeline(request, exportRanges);
}

void OutputTab::onOutputWidthChanged(int value)
{
    if (m_updating) return;
    if (m_deps.setOutputSize) {
        m_deps.setOutputSize(QSize(value, m_widgets.outputHeightSpin ? m_widgets.outputHeightSpin->value() : 1920));
    }
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
    if (m_deps.pushHistorySnapshot) m_deps.pushHistorySnapshot();
}

void OutputTab::onOutputHeightChanged(int value)
{
    if (m_updating) return;
    if (m_deps.setOutputSize) {
        m_deps.setOutputSize(QSize(m_widgets.outputWidthSpin ? m_widgets.outputWidthSpin->value() : 1080, value));
    }
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
    if (m_deps.pushHistorySnapshot) m_deps.pushHistorySnapshot();
}

void OutputTab::onOutputFpsChanged(double value)
{
    Q_UNUSED(value);
    if (m_updating) return;
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
    if (m_deps.pushHistorySnapshot) m_deps.pushHistorySnapshot();
}

void OutputTab::onExportStartChanged(int value)
{
    Q_UNUSED(value);
    if (m_updating) return;
    applyRangeFromInspector();
}

void OutputTab::onExportEndChanged(int value)
{
    Q_UNUSED(value);
    if (m_updating) return;
    applyRangeFromInspector();
}

void OutputTab::onOutputFormatChanged(int index)
{
    Q_UNUSED(index);
    if (m_updating) return;
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
    if (m_deps.pushHistorySnapshot) m_deps.pushHistorySnapshot();
}

void OutputTab::onRenderClicked()
{
    renderFromInspector();
}

void OutputTab::onRenderUseProxiesToggled(bool checked)
{
    Q_UNUSED(checked);
    if (m_updating) return;
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
    if (m_deps.pushHistorySnapshot) m_deps.pushHistorySnapshot();
}

void OutputTab::onIncrementalRenderToggled(bool checked)
{
    Q_UNUSED(checked);
    if (m_updating) return;
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
    if (m_deps.pushHistorySnapshot) m_deps.pushHistorySnapshot();
}

void OutputTab::onExportFirstThirtySecondsToggled(bool checked)
{
    Q_UNUSED(checked);
    if (m_updating) return;
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
    if (m_deps.pushHistorySnapshot) m_deps.pushHistorySnapshot();
}

void OutputTab::onSegmentPrewarmAutotuneToggled(bool checked)
{
    if (m_updating) return;
    render_detail::setRenderSegmentDecodeLookaheadAutotuneEnabled(checked);
}

void OutputTab::onMasterOutputAudioDelayMsChanged(int value)
{
    Q_UNUSED(value);
    if (m_updating) return;
    updateIncrementalRenderAvailability();
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
    if (m_deps.pushHistorySnapshot) m_deps.pushHistorySnapshot();
}

void OutputTab::onMasterOutputSubtitleOffsetMsChanged(int value)
{
    Q_UNUSED(value);
    if (m_updating) return;
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
    if (m_deps.pushHistorySnapshot) m_deps.pushHistorySnapshot();
}

void OutputTab::updateIncrementalRenderAvailability()
{
    if (!m_widgets.incrementalRenderCheckBox) {
        return;
    }
    const bool delayIsZero =
        !m_widgets.masterOutputAudioDelayMsSpin ||
        m_widgets.masterOutputAudioDelayMsSpin->value() == 0;
    m_widgets.incrementalRenderCheckBox->setEnabled(delayIsZero);
    m_widgets.incrementalRenderCheckBox->setToolTip(
        delayIsZero
        ? QStringLiteral(
              "Render resumable encoded chunks and assemble them into the final video.")
        : QStringLiteral(
              "Set Master Audio Delay to 0 ms to use incremental rendering. "
              "A signed delay requires one continuous audio stream."));
}

void OutputTab::onOutputPlaybackCacheFallbackToggled(bool checked)
{
    if (m_updating) return;
    editor::setDebugPlaybackCacheFallbackEnabled(checked);
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
}

void OutputTab::onOutputLeadPrefetchEnabledToggled(bool checked)
{
    if (m_updating) return;
    editor::setDebugLeadPrefetchEnabled(checked);
    if (m_widgets.outputLeadPrefetchCountSpin) {
        m_widgets.outputLeadPrefetchCountSpin->setEnabled(checked);
    }
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
}

void OutputTab::onOutputLeadPrefetchCountChanged(int value)
{
    if (m_updating) return;
    editor::setDebugLeadPrefetchCount(value);
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
}

void OutputTab::onOutputPlaybackWindowAheadChanged(int value)
{
    if (m_updating) return;
    editor::setDebugPlaybackWindowAhead(value);
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
}

void OutputTab::onOutputVisibleQueueReserveChanged(int value)
{
    if (m_updating) return;
    editor::setDebugVisibleQueueReserve(value);
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
}

void OutputTab::onOutputPrefetchMaxQueueDepthChanged(int value)
{
    if (m_updating) return;
    editor::setDebugPrefetchMaxQueueDepth(value);
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
}

void OutputTab::onOutputPrefetchMaxInflightChanged(int value)
{
    if (m_updating) return;
    editor::setDebugPrefetchMaxInflight(value);
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
}

void OutputTab::onOutputPrefetchMaxPerTickChanged(int value)
{
    if (m_updating) return;
    editor::setDebugPrefetchMaxPerTick(value);
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
}

void OutputTab::onOutputPrefetchSkipVisiblePendingThresholdChanged(int value)
{
    if (m_updating) return;
    editor::setDebugPrefetchSkipVisiblePendingThreshold(value);
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
}

void OutputTab::onOutputDecoderLaneCountChanged(int value)
{
    if (m_updating) return;
    editor::setDebugDecoderLaneCount(value);
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
}

void OutputTab::onOutputDecodeModeChanged(int index)
{
    Q_UNUSED(index);
    if (m_updating || !m_widgets.outputDecodeModeCombo) return;
    editor::DecodePreference preference = editor::DecodePreference::Auto;
    if (!editor::parseDecodePreference(m_widgets.outputDecodeModeCombo->currentData().toString(), &preference)) {
        return;
    }
    editor::setDebugDecodePreference(preference);
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
}

void OutputTab::onOutputDeterministicPipelineToggled(bool checked)
{
    if (m_updating) return;
    editor::setDebugDeterministicPipelineEnabled(checked);
    if (checked) {
        // Deterministic profile: remove queueing/thread nondeterminism.
        editor::setDebugPlaybackCacheFallbackEnabled(false);
        editor::setDebugLeadPrefetchEnabled(false);
        editor::setDebugLeadPrefetchCount(0);
        editor::setDebugPlaybackWindowAhead(1);
        editor::setDebugVisibleQueueReserve(0);
        editor::setDebugPrefetchMaxQueueDepth(1);
        editor::setDebugPrefetchMaxInflight(1);
        editor::setDebugPrefetchMaxPerTick(1);
        editor::setDebugPrefetchSkipVisiblePendingThreshold(0);
        editor::setDebugDecoderLaneCount(1);
    }
    refresh();
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
}

void OutputTab::onOutputResetPipelineDefaultsClicked()
{
    if (m_updating) return;

    const editor::RenderPipelineDefaults defaults =
        editor::defaultRenderPipelineDefaultsForCurrentSystem();
    editor::setDebugDecodePreference(defaults.decodePreference);
    editor::setDebugH26xSoftwareThreadingMode(defaults.h26xSoftwareThreadingMode);
    editor::setDebugDeterministicPipelineEnabled(defaults.deterministicPipeline);
    editor::setDebugPlaybackCacheFallbackEnabled(defaults.playbackCacheFallback);
    editor::setDebugLeadPrefetchEnabled(defaults.leadPrefetchEnabled);
    editor::setDebugLeadPrefetchCount(defaults.leadPrefetchCount);
    editor::setDebugPlaybackWindowAhead(defaults.playbackWindowAhead);
    editor::setDebugVisibleQueueReserve(defaults.visibleQueueReserve);
    editor::setDebugPrefetchMaxQueueDepth(defaults.prefetchMaxQueueDepth);
    editor::setDebugPrefetchMaxInflight(defaults.prefetchMaxInflight);
    editor::setDebugPrefetchMaxPerTick(defaults.prefetchMaxPerTick);
    editor::setDebugPrefetchSkipVisiblePendingThreshold(defaults.prefetchSkipVisiblePendingThreshold);
    editor::setDebugDecoderLaneCount(defaults.decoderLaneCount);

    refresh();
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
}

void OutputTab::onAutosaveIntervalMinutesChanged(int value)
{
    if (m_updating) return;
    if (m_deps.setAutosaveIntervalMinutes) {
        m_deps.setAutosaveIntervalMinutes(value);
    }
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
    if (m_deps.pushHistorySnapshot) m_deps.pushHistorySnapshot();
}

void OutputTab::onAutosaveMaxBackupsChanged(int value)
{
    if (m_updating) return;
    if (m_deps.setAutosaveMaxBackups) {
        m_deps.setAutosaveMaxBackups(value);
    }
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
    if (m_deps.pushHistorySnapshot) m_deps.pushHistorySnapshot();
}

void OutputTab::onHistoryMaxEntriesChanged(int value)
{
    if (m_updating) return;
    if (m_deps.setHistoryMaxEntries) {
        m_deps.setHistoryMaxEntries(value);
    }
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
}

void OutputTab::onHistoryMaxMegabytesChanged(int value)
{
    if (m_updating) return;
    if (m_deps.setHistoryMaxMegabytes) {
        m_deps.setHistoryMaxMegabytes(value);
    }
    if (m_deps.scheduleSaveState) m_deps.scheduleSaveState();
}

void OutputTab::onClearRenderCacheClicked()
{
    const QString outputPath =
        m_deps.lastRenderOutputPath ? m_deps.lastRenderOutputPath() : QString();
    const QString cacheRoot =
        outputPath.isEmpty() ? QString() : incrementalRenderCacheRootForOutputPath(outputPath);
    if (cacheRoot.isEmpty() || !isSafeRenderCacheRoot(cacheRoot)) {
        QMessageBox::warning(
            m_widgets.clearRenderCacheButton,
            QStringLiteral("Clear Render Cache"),
            QStringLiteral("No safe render-cache directory is associated with the current output target."));
        updateRenderCacheStatus();
        return;
    }

    const QFileInfo cacheInfo(cacheRoot);
    if (!cacheInfo.exists()) {
        QMessageBox::information(
            m_widgets.clearRenderCacheButton,
            QStringLiteral("Clear Render Cache"),
            QStringLiteral("No render cache exists for this output target:\n%1")
                .arg(QDir::toNativeSeparators(cacheRoot)));
        updateRenderCacheStatus();
        return;
    }
    if (!cacheInfo.isDir()) {
        QMessageBox::warning(
            m_widgets.clearRenderCacheButton,
            QStringLiteral("Clear Render Cache"),
            QStringLiteral("The render-cache path exists but is not a directory:\n%1")
                .arg(QDir::toNativeSeparators(cacheRoot)));
        updateRenderCacheStatus();
        return;
    }

    const QMessageBox::StandardButton answer = QMessageBox::question(
        m_widgets.clearRenderCacheButton,
        QStringLiteral("Clear Render Cache"),
        QStringLiteral("Delete the render cache for this output target?\n\n%1")
            .arg(QDir::toNativeSeparators(cacheRoot)),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);
    if (answer != QMessageBox::Yes) {
        return;
    }

    if (!QDir(cacheRoot).removeRecursively()) {
        QMessageBox::warning(
            m_widgets.clearRenderCacheButton,
            QStringLiteral("Clear Render Cache"),
            QStringLiteral("Failed to delete render cache:\n%1")
                .arg(QDir::toNativeSeparators(cacheRoot)));
        updateRenderCacheStatus();
        return;
    }

    QMessageBox::information(
        m_widgets.clearRenderCacheButton,
        QStringLiteral("Clear Render Cache"),
        QStringLiteral("Render cache cleared:\n%1")
            .arg(QDir::toNativeSeparators(cacheRoot)));
    updateRenderCacheStatus();
}

void OutputTab::updateRangeSummary()
{
    if (!m_widgets.outputRangeSummaryLabel) return;

    const QVector<ExportRangeSegment> ranges =
        m_deps.effectivePlaybackRanges ? m_deps.effectivePlaybackRanges() : QVector<ExportRangeSegment>{};
    const QString speechFilterState =
        (m_deps.speechFilterEnabled && m_deps.speechFilterEnabled())
            ? QStringLiteral("Speech Filter: On")
            : QStringLiteral("Speech Filter: Off");

    if (ranges.isEmpty()) {
        m_widgets.outputRangeSummaryLabel->setText(
            QStringLiteral("%1 | Timeline export range: none").arg(speechFilterState));
        return;
    }

    QStringList segments;
    segments.reserve(ranges.size());
    for (const ExportRangeSegment& range : ranges) {
        segments.push_back(QStringLiteral("%1-%2").arg(range.startFrame).arg(range.endFrame));
    }

    if (ranges.size() == 1) {
        m_widgets.outputRangeSummaryLabel->setText(
            QStringLiteral("%1 | Timeline export range: %2")
                .arg(speechFilterState, segments.constFirst()));
    } else {
        m_widgets.outputRangeSummaryLabel->setText(
            QStringLiteral("%1 | Timeline export ranges (%2): %3\nStart/End fields show the overall span.")
                .arg(speechFilterState)
                .arg(ranges.size())
                .arg(segments.join(QStringLiteral(" | "))));
    }
    m_widgets.outputRangeSummaryLabel->setToolTip(m_widgets.outputRangeSummaryLabel->text());
}

void OutputTab::updateRenderCacheStatus()
{
    if (!m_widgets.renderCachePathLabel && !m_widgets.clearRenderCacheButton) {
        return;
    }

    const QString outputPath =
        m_deps.lastRenderOutputPath ? m_deps.lastRenderOutputPath() : QString();
    const QString cacheRoot =
        outputPath.isEmpty() ? QString() : incrementalRenderCacheRootForOutputPath(outputPath);
    const bool safe = !cacheRoot.isEmpty() && isSafeRenderCacheRoot(cacheRoot);
    const bool exists = safe && QFileInfo(cacheRoot).isDir();

    if (m_widgets.renderCachePathLabel) {
        const QString status = !safe
            ? QStringLiteral("Render cache: choose a render output first.")
            : QStringLiteral("Render cache: %1%2")
                  .arg(QDir::toNativeSeparators(cacheRoot),
                       exists ? QString() : QStringLiteral(" (not created yet)"));
        m_widgets.renderCachePathLabel->setText(status);
        m_widgets.renderCachePathLabel->setToolTip(status);
    }
    if (m_widgets.clearRenderCacheButton) {
        m_widgets.clearRenderCacheButton->setEnabled(exists);
    }
}

void OutputTab::updateRenderButtonState()
{
    if (!m_widgets.renderButton) return;
    const bool enabled = (!m_deps.hasTimeline || m_deps.hasTimeline()) &&
                         (!m_deps.hasClips || m_deps.hasClips());
    m_widgets.renderButton->setEnabled(enabled);
}
