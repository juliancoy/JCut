#include "timeline_widget.h"
#include "editor_effect_presets.h"
#include "editor_shared_effects.h"
#include "editor_shared_media.h"
#include "facedetections_artifact_utils.h"
#include "facedetections_runtime.h"
#include "transcript_engine.h"
#include "titles.h"

#include <QApplication>
#include <QClipboard>
#include <QColorDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <QPushButton>
#include <QSpinBox>

#include <algorithm>
#include <utility>

namespace {

constexpr auto kJCutGradingMimeType = "application/x-jcut-grading";

QJsonArray gradingCurvePointsToJson(const QVector<QPointF>& points)
{
    QJsonArray array;
    for (const QPointF& point : points) {
        QJsonObject object;
        object.insert(QStringLiteral("x"), point.x());
        object.insert(QStringLiteral("y"), point.y());
        array.append(object);
    }
    return array;
}

QVector<QPointF> gradingCurvePointsFromJson(const QJsonValue& value)
{
    QVector<QPointF> points;
    const QJsonArray array = value.toArray();
    points.reserve(array.size());
    for (const QJsonValue& item : array) {
        const QJsonObject object = item.toObject();
        points.push_back(QPointF(
            object.value(QStringLiteral("x")).toDouble(),
            object.value(QStringLiteral("y")).toDouble()));
    }
    return points.isEmpty() ? defaultGradingCurvePoints() : points;
}

QJsonObject gradingKeyframeToJson(const TimelineClip::GradingKeyframe& grade)
{
    QJsonObject object;
    object.insert(QStringLiteral("frame"), 0);
    object.insert(QStringLiteral("brightness"), grade.brightness);
    object.insert(QStringLiteral("contrast"), grade.contrast);
    object.insert(QStringLiteral("saturation"), grade.saturation);
    object.insert(QStringLiteral("opacity"), grade.opacity);
    object.insert(QStringLiteral("shadowsR"), grade.shadowsR);
    object.insert(QStringLiteral("shadowsG"), grade.shadowsG);
    object.insert(QStringLiteral("shadowsB"), grade.shadowsB);
    object.insert(QStringLiteral("midtonesR"), grade.midtonesR);
    object.insert(QStringLiteral("midtonesG"), grade.midtonesG);
    object.insert(QStringLiteral("midtonesB"), grade.midtonesB);
    object.insert(QStringLiteral("highlightsR"), grade.highlightsR);
    object.insert(QStringLiteral("highlightsG"), grade.highlightsG);
    object.insert(QStringLiteral("highlightsB"), grade.highlightsB);
    object.insert(QStringLiteral("curvePointsR"), gradingCurvePointsToJson(grade.curvePointsR));
    object.insert(QStringLiteral("curvePointsG"), gradingCurvePointsToJson(grade.curvePointsG));
    object.insert(QStringLiteral("curvePointsB"), gradingCurvePointsToJson(grade.curvePointsB));
    object.insert(QStringLiteral("curvePointsLuma"), gradingCurvePointsToJson(grade.curvePointsLuma));
    object.insert(QStringLiteral("curveThreePointLock"), grade.curveThreePointLock);
    object.insert(QStringLiteral("curveSmoothingEnabled"), grade.curveSmoothingEnabled);
    object.insert(QStringLiteral("linearInterpolation"), grade.linearInterpolation);
    return object;
}

TimelineClip::GradingKeyframe gradingKeyframeFromJson(const QJsonObject& object)
{
    TimelineClip::GradingKeyframe grade;
    grade.frame = 0;
    grade.brightness = object.value(QStringLiteral("brightness")).toDouble(grade.brightness);
    grade.contrast = object.value(QStringLiteral("contrast")).toDouble(grade.contrast);
    grade.saturation = object.value(QStringLiteral("saturation")).toDouble(grade.saturation);
    grade.opacity = object.value(QStringLiteral("opacity")).toDouble(grade.opacity);
    grade.shadowsR = object.value(QStringLiteral("shadowsR")).toDouble(grade.shadowsR);
    grade.shadowsG = object.value(QStringLiteral("shadowsG")).toDouble(grade.shadowsG);
    grade.shadowsB = object.value(QStringLiteral("shadowsB")).toDouble(grade.shadowsB);
    grade.midtonesR = object.value(QStringLiteral("midtonesR")).toDouble(grade.midtonesR);
    grade.midtonesG = object.value(QStringLiteral("midtonesG")).toDouble(grade.midtonesG);
    grade.midtonesB = object.value(QStringLiteral("midtonesB")).toDouble(grade.midtonesB);
    grade.highlightsR = object.value(QStringLiteral("highlightsR")).toDouble(grade.highlightsR);
    grade.highlightsG = object.value(QStringLiteral("highlightsG")).toDouble(grade.highlightsG);
    grade.highlightsB = object.value(QStringLiteral("highlightsB")).toDouble(grade.highlightsB);
    grade.curvePointsR = gradingCurvePointsFromJson(object.value(QStringLiteral("curvePointsR")));
    grade.curvePointsG = gradingCurvePointsFromJson(object.value(QStringLiteral("curvePointsG")));
    grade.curvePointsB = gradingCurvePointsFromJson(object.value(QStringLiteral("curvePointsB")));
    grade.curvePointsLuma = gradingCurvePointsFromJson(object.value(QStringLiteral("curvePointsLuma")));
    grade.curveThreePointLock =
        object.value(QStringLiteral("curveThreePointLock")).toBool(grade.curveThreePointLock);
    grade.curveSmoothingEnabled =
        object.value(QStringLiteral("curveSmoothingEnabled")).toBool(grade.curveSmoothingEnabled);
    grade.linearInterpolation =
        object.value(QStringLiteral("linearInterpolation")).toBool(grade.linearInterpolation);
    return grade;
}

QJsonDocument copiedGradingDocument(const TimelineClip::GradingKeyframe& grade)
{
    QJsonObject root;
    root.insert(QStringLiteral("format"), QString::fromLatin1(kJCutGradingMimeType));
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("gradingKeyframe"), gradingKeyframeToJson(grade));
    return QJsonDocument(root);
}

bool gradingKeyframeFromClipboard(const QClipboard* clipboard,
                                  TimelineClip::GradingKeyframe* gradeOut)
{
    if (!clipboard || !gradeOut) {
        return false;
    }
    const QMimeData* mimeData = clipboard->mimeData();
    if (!mimeData) {
        return false;
    }

    QByteArray payload;
    if (mimeData->hasFormat(QString::fromLatin1(kJCutGradingMimeType))) {
        payload = mimeData->data(QString::fromLatin1(kJCutGradingMimeType));
    } else if (mimeData->hasText()) {
        payload = mimeData->text().toUtf8();
    }
    if (payload.isEmpty()) {
        return false;
    }

    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(payload, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return false;
    }
    const QJsonObject root = document.object();
    if (root.value(QStringLiteral("format")).toString() !=
        QString::fromLatin1(kJCutGradingMimeType)) {
        return false;
    }
    const QJsonObject gradeObject =
        root.value(QStringLiteral("gradingKeyframe")).toObject();
    if (gradeObject.isEmpty()) {
        return false;
    }

    *gradeOut = gradingKeyframeFromJson(gradeObject);
    gradeOut->frame = 0;
    return true;
}

void applyCopiedGradingToClip(TimelineClip& clip,
                              TimelineClip::GradingKeyframe grade)
{
    grade.frame = 0;
    clip.brightness = grade.brightness;
    clip.contrast = grade.contrast;
    clip.saturation = grade.saturation;
    clip.opacity = grade.opacity;
    clip.gradingPreviewEnabled = true;
    clip.gradingKeyframes = {grade};
    normalizeClipGradingKeyframes(clip);
}

}  // namespace

bool TimelineWidget::editTimelineRegionDialog(
    int index, int64_t startFrame, int64_t endFrame)
{
    const bool editing = index >= 0 && index < m_timelineRegions.size();
    TimelineRegion region = editing
        ? m_timelineRegions.at(index)
        : TimelineRegion{};
    if (!editing) {
        region.label = QStringLiteral("Song %1")
            .arg(m_timelineRegions.size() + 1);
        region.startFrame = qMax<int64_t>(0, startFrame);
        region.endFrame = qMax(region.startFrame + 1, endFrame);
        constexpr std::array<uint32_t, 6> palette = {
            0x4f9bd8, 0x6dbb63, 0xd99a3e,
            0xb875cb, 0xd76565, 0x4fb8ad};
        region.colorRgb = palette[
            static_cast<std::size_t>(m_timelineRegions.size()) %
            palette.size()];
    }

    QDialog dialog(this);
    dialog.setWindowTitle(editing
        ? QStringLiteral("Edit Timeline Region")
        : QStringLiteral("Add Timeline Region"));
    auto* layout = new QFormLayout(&dialog);
    auto* nameEdit = new QLineEdit(region.label, &dialog);
    auto* startSpin = new QSpinBox(&dialog);
    auto* endSpin = new QSpinBox(&dialog);
    startSpin->setRange(0, std::numeric_limits<int>::max());
    endSpin->setRange(1, std::numeric_limits<int>::max());
    startSpin->setValue(static_cast<int>(qMin<int64_t>(
        region.startFrame, std::numeric_limits<int>::max())));
    endSpin->setValue(static_cast<int>(qMin<int64_t>(
        region.endFrame, std::numeric_limits<int>::max())));
    auto* colorButton = new QPushButton(QStringLiteral("Choose..."), &dialog);
    QColor chosenColor = QColor::fromRgb(region.colorRgb & 0x00ffffffu);
    const auto updateColorButton = [&]() {
        colorButton->setStyleSheet(QStringLiteral(
            "QPushButton { background: %1; color: %2; }")
            .arg(chosenColor.name(),
                 chosenColor.lightness() < 128
                     ? QStringLiteral("white")
                     : QStringLiteral("black")));
    };
    updateColorButton();
    connect(colorButton, &QPushButton::clicked, &dialog, [&]() {
        const QColor color = QColorDialog::getColor(
            chosenColor, &dialog, QStringLiteral("Region Color"));
        if (color.isValid()) {
            chosenColor = color;
            updateColorButton();
        }
    });
    layout->addRow(QStringLiteral("Name"), nameEdit);
    layout->addRow(QStringLiteral("Start frame"), startSpin);
    layout->addRow(QStringLiteral("End frame"), endSpin);
    layout->addRow(QStringLiteral("Color"), colorButton);
    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    layout->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    while (dialog.exec() == QDialog::Accepted) {
        if (endSpin->value() <= startSpin->value()) {
            QMessageBox::warning(
                &dialog,
                QStringLiteral("Invalid Timeline Region"),
                QStringLiteral("End frame must be after start frame."));
            continue;
        }
        region.label = nameEdit->text().trimmed();
        region.startFrame = startSpin->value();
        region.endFrame = endSpin->value();
        region.colorRgb = chosenColor.rgb() & 0x00ffffffu;
        if (editing) {
            m_timelineRegions[index] = region;
        } else {
            m_timelineRegions.push_back(region);
        }
        normalizeTimelineRegions();
        if (timelineRegionsChanged) timelineRegionsChanged();
        update();
        return true;
    }
    return false;
}

bool TimelineWidget::createOrReplaceMaskMatte(const QString& clipId, bool selectMatte)
{
    if (clipId.trimmed().isEmpty()) {
        return false;
    }
    int sourceIndex = -1;
    for (int i = 0; i < m_clips.size(); ++i) {
        if (m_clips[i].id == clipId &&
            m_clips[i].clipRole == ClipRole::Media &&
            m_clips[i].mediaType == ClipMediaType::Video &&
            !m_clips[i].filePath.trimmed().isEmpty()) {
            sourceIndex = i;
            break;
        }
    }
    if (sourceIndex < 0 || !clipHasVisuals(m_clips[sourceIndex])) {
        return false;
    }

    const QString preferredDirectory =
        m_clips.at(sourceIndex).maskFramesDir.trimmed();
    const QString preferredId = preferredDirectory.isEmpty()
        ? QString()
        : editor::masks::stableMaskSidecarId(preferredDirectory);
    const auto preferredChild = std::find_if(
        m_clips.cbegin(), m_clips.cend(), [&](const TimelineClip& clip) {
            return clip.clipRole == ClipRole::MaskMatte &&
                   clip.linkedSourceClipId.trimmed() == clipId.trimmed() &&
                   ((!preferredId.isEmpty() &&
                     (clip.generatedFromMaskId.trimmed() == preferredId ||
                      editor::masks::stableMaskSidecarId(clip.maskFramesDir) == preferredId)) ||
                    (!preferredDirectory.isEmpty() &&
                     QDir::cleanPath(clip.maskFramesDir.trimmed()) ==
                         QDir::cleanPath(preferredDirectory)));
        });
    if (preferredChild != m_clips.cend()) {
        if (selectMatte) {
            setSelectedClipId(preferredChild->id);
        }
        update();
        return true;
    }
    if (!preferredDirectory.isEmpty()) {
        // An explicit legacy preference either resolves to its durable child
        // or materializes that exact sidecar. Never substitute an unrelated
        // available sibling when the preferred artifact is unavailable.
        return createOrReplaceMaskMatteForSidecar(
            clipId, preferredDirectory, selectMatte);
    }

    const auto existingChild = std::find_if(
        m_clips.cbegin(), m_clips.cend(), [&](const TimelineClip& clip) {
            return clip.clipRole == ClipRole::MaskMatte &&
                   clip.linkedSourceClipId.trimmed() == clipId.trimmed();
        });
    if (existingChild != m_clips.cend()) {
        if (selectMatte) {
            setSelectedClipId(existingChild->id);
        }
        update();
        return true;
    }

    const QVector<editor::masks::MaskSidecar> sidecars =
        editor::masks::discoverMaskSidecars(m_clips.at(sourceIndex));
    const auto readySidecar = std::find_if(
        sidecars.cbegin(), sidecars.cend(), [](const editor::masks::MaskSidecar& sidecar) {
            return sidecar.isReadyForTimeline();
        });
    if (readySidecar == sidecars.cend()) {
        return false;
    }
    return createOrReplaceMaskMatteForSidecar(
        clipId, readySidecar->directory, selectMatte);
}

bool TimelineWidget::createOrReplaceMaskMatteForSidecar(const QString& clipId,
                                                        const QString& sidecarDirectory,
                                                        bool selectMatte)
{
    if (clipId.trimmed().isEmpty()) {
        return false;
    }
    const auto source = std::find_if(
        m_clips.cbegin(), m_clips.cend(), [&](const TimelineClip& clip) {
            return clip.id == clipId &&
                   clip.clipRole == ClipRole::Media &&
                   clip.mediaType == ClipMediaType::Video &&
                   !clip.id.trimmed().isEmpty() &&
                   !clip.filePath.trimmed().isEmpty() &&
                   clipHasVisuals(clip);
        });
    if (source == m_clips.cend()) {
        return false;
    }

    const QString normalizedDirectory = sidecarDirectory.trimmed();
    const QString requestedSidecarId = normalizedDirectory.isEmpty()
        ? QString()
        : editor::masks::stableMaskSidecarId(normalizedDirectory);
    QString childId = maskMatteChildIdForSidecar(
        m_clips, clipId, requestedSidecarId);
    if (childId.isEmpty() && !normalizedDirectory.isEmpty()) {
        const QString cleanRequestedDirectory = QDir::cleanPath(normalizedDirectory);
        const auto childByPath = std::find_if(
            m_clips.cbegin(), m_clips.cend(), [&](const TimelineClip& clip) {
                return clip.clipRole == ClipRole::MaskMatte &&
                       clip.linkedSourceClipId.trimmed() == clipId.trimmed() &&
                       QDir::cleanPath(clip.maskFramesDir.trimmed()) ==
                           cleanRequestedDirectory;
            });
        if (childByPath != m_clips.cend()) {
            childId = childByPath->id;
        }
    }
    if (!childId.isEmpty()) {
        if (selectMatte) {
            setSelectedClipId(childId);
        }
        update();
        return true;
    }

    const editor::masks::MaskSidecar sidecar = editor::masks::inspectMaskSidecar(
        normalizedDirectory,
        QFileInfo(source->filePath).completeBaseName(),
        source->filePath);
    if (!sidecar.isReadyForTimeline()) {
        return false;
    }

    QVector<TimelineClip> nextClips = m_clips;
    bool availabilityChanged = false;
    bool modelChanged = reconcileMaskMatteChildrenFromDisk(
        nextClips, &availabilityChanged);
    childId = maskMatteChildIdForSidecar(nextClips, clipId, sidecar.id);
    if (childId.isEmpty()) {
        int nextZLevel = effectiveClipZLevel(*source) + 1;
        for (const TimelineClip& clip : std::as_const(nextClips)) {
            if (clip.clipRole == ClipRole::MaskMatte &&
                clip.linkedSourceClipId.trimmed() == clipId.trimmed()) {
                nextZLevel = qMax(nextZLevel, effectiveClipZLevel(clip) + 1);
            }
        }
        nextClips.push_back(makeMaskMatteClip(*source, sidecar, nextZLevel));
        childId = nextClips.constLast().id;
        modelChanged = true;
    } else {
        for (TimelineClip& clip : nextClips) {
            if (clip.id == childId) {
                modelChanged = setMaskSidecarAssociation(clip, sidecar.directory) ||
                               modelChanged;
                break;
            }
        }
    }

    modelChanged = normalizeMaskMatteClips(nextClips) || modelChanged;
    if (modelChanged || availabilityChanged) {
        setClips(nextClips);
        childId = maskMatteChildIdForSidecar(m_clips, clipId, sidecar.id);
    }
    if (childId.isEmpty()) {
        return false;
    }
    if (selectMatte) {
        setSelectedClipId(childId);
    }
    if (modelChanged && clipsChanged) clipsChanged();
    update();
    return true;
}

void TimelineWidget::contextMenuEvent(QContextMenuEvent* event) {
    if (timelineRegionRect().contains(event->pos())) {
        const int regionIndex = timelineRegionIndexAt(event->pos());
        const int64_t clickedFrame = qBound<int64_t>(
            0, frameFromX(event->pos().x()), totalFrames());
        QMenu regionMenu(this);
        QAction* editAction = nullptr;
        QAction* deleteAction = nullptr;
        QAction* exportAction = nullptr;
        if (regionIndex >= 0) {
            editAction = regionMenu.addAction(QStringLiteral("Edit Named Region..."));
            exportAction = regionMenu.addAction(QStringLiteral("Export Named Region..."));
            deleteAction = regionMenu.addAction(QStringLiteral("Delete Named Region"));
            regionMenu.addSeparator();
        }
        QAction* markInAction =
            regionMenu.addAction(QStringLiteral("Mark Region In Here"));
        QAction* finishAction =
            regionMenu.addAction(QStringLiteral("Finish Named Region Here..."));
        finishAction->setEnabled(
            m_timelineRegionInFrame >= 0 &&
            m_timelineRegionInFrame != clickedFrame);
        QAction* addAction =
            regionMenu.addAction(QStringLiteral("Add 30-Second Region Here..."));
        QAction* selected = regionMenu.exec(event->globalPos());
        if (selected == editAction && regionIndex >= 0) {
            const TimelineRegion region = m_timelineRegions.at(regionIndex);
            editTimelineRegionDialog(
                regionIndex, region.startFrame, region.endFrame);
        } else if (selected == exportAction && regionIndex >= 0) {
            const TimelineRegion region = m_timelineRegions.at(regionIndex);
            setExportRange(region.startFrame, qMax<int64_t>(region.startFrame, region.endFrame - 1));
            if (timelineRegionExportRequested) {
                timelineRegionExportRequested(region);
            }
        } else if (selected == deleteAction && regionIndex >= 0) {
            m_timelineRegions.removeAt(regionIndex);
            if (timelineRegionsChanged) timelineRegionsChanged();
            update();
        } else if (selected == markInAction) {
            m_timelineRegionInFrame = clickedFrame;
            m_currentFrame = clickedFrame;
            if (seekRequested) seekRequested(clickedFrame);
            update();
        } else if (selected == finishAction) {
            const int64_t start = qMin(m_timelineRegionInFrame, clickedFrame);
            const int64_t end = qMax(m_timelineRegionInFrame, clickedFrame);
            if (editTimelineRegionDialog(-1, start, end)) {
                m_timelineRegionInFrame = -1;
            }
        } else if (selected == addAction) {
            editTimelineRegionDialog(
                -1, clickedFrame, clickedFrame + kTimelineFps * 30);
        }
        event->accept();
        return;
    }
    const int clipIndex = clipIndexAt(event->pos());
    const QString clickedClipId = clipIndex >= 0 ? m_clips[clipIndex].id : QString();
    int markerClipIndex = -1;
    const RenderSyncMarker* clickedMarker = renderSyncMarkerAtPos(event->pos(), &markerClipIndex);
    if (clickedMarker && markerClipIndex >= 0) {
        setSelectedClipId(m_clips[markerClipIndex].id);
        m_currentFrame = clickedMarker->frame;
        if (seekRequested) {
            seekRequested(clickedMarker->frame);
        }
        openRenderSyncMarkerMenu(event->globalPos(), clickedMarker->clipId);
        return;
    }
    const QString targetClipId =
        clipIndex >= 0 ? m_clips[clipIndex].id : selectedClipId();
    QMenu menu(this);
    QAction* setExportStartAction = menu.addAction(QStringLiteral("Set Export Start At Playhead"));
    QAction* setExportEndAction = menu.addAction(QStringLiteral("Set Export End At Playhead"));
    QAction* splitExportRangeAction = menu.addAction(QStringLiteral("Split Export Range At Playhead"));
    QAction* resetExportRangeAction = menu.addAction(QStringLiteral("Reset Export Range"));
    menu.addSeparator();
    QAction* duplicateRenderFrameAction =
        menu.addAction(QStringLiteral("Render Sync: Duplicate Frames For Clip..."));
    QAction* skipRenderFrameAction =
        menu.addAction(QStringLiteral("Render Sync: Skip Frames For Clip..."));
    QAction* clearRenderSyncAction = menu.addAction(QStringLiteral("Clear Clip Render Sync At Playhead"));
    const RenderSyncMarker* currentSyncMarker = renderSyncMarkerAtFrame(targetClipId, m_currentFrame);
    const bool hasTargetClip = !targetClipId.isEmpty();
    splitExportRangeAction->setEnabled(
        jcut::export_range::canSplitAt(
            m_exportRanges, m_currentFrame));
    duplicateRenderFrameAction->setEnabled(hasTargetClip);
    skipRenderFrameAction->setEnabled(hasTargetClip);
    clearRenderSyncAction->setEnabled(currentSyncMarker != nullptr);

    menu.addSeparator();
    QAction* addTitleClipAction = menu.addAction(QStringLiteral("Create Title"));

    QAction* syncAction = nullptr;
    QAction* nudgeLeftAction = nullptr;
    QAction* nudgeRightAction = nullptr;
    QAction* splitClipAction = nullptr;
    QAction* deleteAction = nullptr;
    QAction* copyTitleAction = nullptr;
    QAction* copyClipNameAction = nullptr;
    QAction* renderVisibleAction = nullptr;
    QAction* gradingAction = nullptr;
    QAction* copyGradingAction = nullptr;
    QAction* pasteGradingAction = nullptr;
    QAction* resetGradingAction = nullptr;
    QAction* scaleToFillAction = nullptr;
    QAction* sourceTransformLockAction = nullptr;
    QAction* propertiesAction = nullptr;
    QAction* refreshMetadataAction = nullptr;
    QAction* detectAction = nullptr;
    QAction* birefnetAction = nullptr;
    QAction* transcribeAction = nullptr;
    QAction* deleteTranscriptAction = nullptr;
    QAction* useProxyAction = nullptr;
    QAction* createProxyAction = nullptr;
    QAction* continueProxyAction = nullptr;
    QAction* deleteProxyAction = nullptr;
    QAction* generateFaceDetectionsAction = nullptr;
    QAction* deleteFaceDetectionsAction = nullptr;
    QAction* generateSamMaskMatteAction = nullptr;
    QAction* generateSpeakerTitleClipsAction = nullptr;
    QString rotoscopeSourceClipId;

    QSet<QString> contextSelection = selectedClipIds();
    if (clipIndex >= 0 && !clickedClipId.isEmpty() && !contextSelection.contains(clickedClipId)) {
        contextSelection = QSet<QString>{clickedClipId};
    }
    if (contextSelection.isEmpty() && !clickedClipId.isEmpty()) {
        contextSelection.insert(clickedClipId);
    }
    bool selectionHasVisual = false;
    bool selectionHasAudio = false;
    bool selectionHasCombined = false;
    for (const TimelineClip& clip : m_clips) {
        if (!contextSelection.contains(clip.id)) {
            continue;
        }
        const bool clipHasAudio = clip.hasAudio || clip.mediaType == ClipMediaType::Audio;
        const bool clipHasVideo = clipHasVisuals(clip);
        selectionHasVisual = selectionHasVisual || clipHasVideo;
        selectionHasAudio = selectionHasAudio || clipHasAudio;
        selectionHasCombined = selectionHasCombined || (clipHasVideo && clipHasAudio);
    }
    const bool canAutoSyncSelection = (selectionHasVisual && selectionHasAudio) || selectionHasCombined;

    if (clipIndex >= 0) {
        menu.addSeparator();
        if (!isClipSelected(clickedClipId)) {
            setSelectedClipId(clickedClipId);
        }
        syncAction = menu.addAction(QStringLiteral("Sync"));
        syncAction->setEnabled(canAutoSyncSelection);
        menu.addSeparator();
        const bool audioOnly = clipIsAudioOnly(m_clips[clipIndex]);
        nudgeLeftAction = menu.addAction(
            audioOnly ? QStringLiteral("Nudge -25ms\tAlt+Left") : QStringLiteral("Nudge -1 Frame\tAlt+Left"));
        nudgeRightAction = menu.addAction(
            audioOnly ? QStringLiteral("Nudge +25ms\tAlt+Right") : QStringLiteral("Nudge +1 Frame\tAlt+Right"));
        menu.addSeparator();
        splitClipAction = menu.addAction(QStringLiteral("Split Clip At Playhead\tCtrl+B"));
        {
            const auto& c = m_clips[clipIndex];
            splitClipAction->setEnabled(
                !c.locked &&
                m_currentFrame > c.startFrame &&
                m_currentFrame < c.startFrame + c.durationFrames);
        }
        menu.addSeparator();
        deleteAction = menu.addAction(QStringLiteral("Delete"));
        copyTitleAction = menu.addAction(QStringLiteral("Copy title"));
        copyClipNameAction = menu.addAction(QStringLiteral("Copy Clip Name"));
        renderVisibleAction = menu.addAction(QStringLiteral("Render Visible"));
        renderVisibleAction->setCheckable(true);
        renderVisibleAction->setChecked(m_clips[clipIndex].videoEnabled);
        renderVisibleAction->setEnabled(
            clipHasVisuals(m_clips[clipIndex]) &&
            !m_clips[clipIndex].locked);
        renderVisibleAction->setToolTip(
            QStringLiteral("When unchecked, this clip is invisible in preview and export while its audio settings remain unchanged."));
        gradingAction = menu.addAction(QStringLiteral("Grading..."));
        copyGradingAction = menu.addAction(QStringLiteral("Copy Grading"));
        pasteGradingAction = menu.addAction(QStringLiteral("Paste Grading"));
        resetGradingAction = menu.addAction(QStringLiteral("Reset Grading"));
        TimelineClip::GradingKeyframe clipboardGrade;
        const bool clipboardHasGrading =
            gradingKeyframeFromClipboard(QApplication::clipboard(), &clipboardGrade);
        copyGradingAction->setEnabled(clipHasVisuals(m_clips[clipIndex]));
        pasteGradingAction->setEnabled(
            clipHasVisuals(m_clips[clipIndex]) &&
            !m_clips[clipIndex].locked &&
            clipboardHasGrading);
        refreshMetadataAction = menu.addAction(QStringLiteral("Refresh"));
        auto *speedMenu = menu.addMenu(QStringLiteral("Playback Speed"));
        static const qreal kSpeeds[] = { 0.25, 0.5, 0.75, 1.0, 1.25, 1.5, 2.0, 3.0, 4.0 };
        for (qreal s : kSpeeds) {
            const QString label = (qAbs(s - 1.0) < 0.001)
                ? QStringLiteral("1x (Normal)")
                : QStringLiteral("%1x").arg(s, 0, 'g', 3);
            QAction *a = speedMenu->addAction(label);
            a->setCheckable(true);
            a->setChecked(qAbs(m_clips[clipIndex].playbackRate - s) < 0.001);
            a->setData(s);
        }
        speedMenu->setEnabled(!m_clips[clipIndex].locked);
        scaleToFillAction = menu.addAction(QStringLiteral("Scale to Fill Preview"));
        scaleToFillAction->setEnabled(
            clipHasVisuals(m_clips[clipIndex]) &&
            m_clips[clipIndex].mediaType != ClipMediaType::Title &&
            !m_clips[clipIndex].locked);
        sourceTransformLockAction = menu.addAction(QStringLiteral("Lock Transform To Source"));
        sourceTransformLockAction->setCheckable(true);
        sourceTransformLockAction->setChecked(m_clips[clipIndex].sourceTransformLocked);
        sourceTransformLockAction->setEnabled(
            clipHasVisuals(m_clips[clipIndex]) &&
            !m_clips[clipIndex].linkedSourceClipId.trimmed().isEmpty() &&
            !m_clips[clipIndex].locked);
        QMenu* generatedMenu = menu.addMenu(QStringLiteral("Generated Clips"));
        generateSamMaskMatteAction =
            generatedMenu->addAction(QStringLiteral("Add Mask Matte Layer"));
        generateSamMaskMatteAction->setToolTip(
            QStringLiteral("Create or select the source-linked Mask Matte child layer."));
        const TimelineClip& generatedSource = m_clips.at(clipIndex);
        const bool eligibleMaskSource =
            generatedSource.clipRole == ClipRole::Media &&
            generatedSource.mediaType == ClipMediaType::Video &&
            clipHasVisuals(generatedSource);
        const bool hasDurableMaskChild = eligibleMaskSource && std::any_of(
            m_clips.cbegin(), m_clips.cend(), [&](const TimelineClip& clip) {
                return clip.clipRole == ClipRole::MaskMatte &&
                       clip.linkedSourceClipId.trimmed() == generatedSource.id.trimmed();
            });
        const bool hasDiscoveredMaskSidecar =
            eligibleMaskSource &&
            !hasDurableMaskChild &&
            editor::masks::hasReadyMaskSidecar(generatedSource);
        generateSamMaskMatteAction->setEnabled(
            eligibleMaskSource &&
            (hasDiscoveredMaskSidecar || hasDurableMaskChild));
        QMenu* rotoscopeMenu = menu.addMenu(QStringLiteral("Rotoscope"));
        detectAction = rotoscopeMenu->addAction(QStringLiteral("Run SAM 3..."));
        detectAction->setToolTip(QStringLiteral("Select a subject with a text prompt and generate binary mask frames."));
        birefnetAction = rotoscopeMenu->addAction(QStringLiteral("Run BiRefNet..."));
        birefnetAction->setToolTip(QStringLiteral("Preview and generate an automatic continuous-alpha foreground matte."));
        const TimelineClip* rotoscopeSource = &m_clips.at(clipIndex);
        if (rotoscopeSource->clipRole == ClipRole::MaskMatte) {
            rotoscopeSource = clipParent(*rotoscopeSource, m_clips);
        }
        if (rotoscopeSource &&
            rotoscopeSource->clipRole == ClipRole::Media &&
            rotoscopeSource->mediaType == ClipMediaType::Video &&
            !rotoscopeSource->id.trimmed().isEmpty() &&
            !rotoscopeSource->filePath.trimmed().isEmpty()) {
            rotoscopeSourceClipId = rotoscopeSource->id;
        }
        detectAction->setEnabled(!rotoscopeSourceClipId.isEmpty());
        birefnetAction->setEnabled(!rotoscopeSourceClipId.isEmpty());
        QMenu* transcriptMenu = menu.addMenu(QStringLiteral("Transcript"));
        transcribeAction = transcriptMenu->addAction(QStringLiteral("Transcribe"));
        generateSpeakerTitleClipsAction =
            transcriptMenu->addAction(QStringLiteral("Apply Speaker Title Fly-In"));
        deleteTranscriptAction = transcriptMenu->addAction(QStringLiteral("Delete Transcript..."));
        bool transcriptExists = false;
        const QStringList transcriptPaths = transcriptCutPathsForClipFile(m_clips[clipIndex].filePath);
        for (const QString& path : transcriptPaths) {
            if (QFileInfo::exists(path)) {
                transcriptExists = true;
                break;
            }
        }
        generateSpeakerTitleClipsAction->setEnabled(transcriptExists);
        deleteTranscriptAction->setEnabled(transcriptExists);
        TimelineClip proxyDetectionClip = m_clips[clipIndex];
        proxyDetectionClip.useProxy = true;
        const QString detectedProxyPath = !m_clips[clipIndex].proxyPath.isEmpty()
                                              ? m_clips[clipIndex].proxyPath
                                              : playbackProxyPathForClip(proxyDetectionClip);
        const bool ownsMedia = m_clips[clipIndex].clipRole != ClipRole::MaskMatte;
        const bool canProxy = ownsMedia && m_clips[clipIndex].mediaType == ClipMediaType::Video;
        const bool proxyPlaybackIsEnabled = proxyPlaybackEnabled ? proxyPlaybackEnabled() : false;
        QMenu* proxyMenu = menu.addMenu(QStringLiteral("Proxy"));
        proxyMenu->setEnabled(ownsMedia);
        useProxyAction = proxyMenu->addAction(QStringLiteral("Use Proxy"));
        useProxyAction->setCheckable(true);
        useProxyAction->setChecked(canProxy && m_clips[clipIndex].useProxy && proxyPlaybackIsEnabled);
        useProxyAction->setEnabled(canProxy);
        proxyMenu->addSeparator();
        createProxyAction = proxyMenu->addAction(
            detectedProxyPath.isEmpty() ? QStringLiteral("Create Proxy...")
                                        : QStringLiteral("Recreate Proxy..."));
        createProxyAction->setEnabled(canProxy);
        const QFileInfo proxyInfo(detectedProxyPath);
        continueProxyAction = proxyMenu->addAction(QStringLiteral("Continue Proxy Gen"));
        // Avoid synchronous directory scans when opening the context menu.
        // Large proxy/image-sequence directories can contain tens of thousands
        // of files and entryList() blocks the UI while enumerating all names.
        continueProxyAction->setEnabled(canProxy && proxyInfo.isDir());
        if (!detectedProxyPath.isEmpty()) {
            deleteProxyAction = proxyMenu->addAction(QStringLiteral("Delete Proxy"));
            deleteProxyAction->setEnabled(canProxy);
        }
        const bool canFaceDetections =
            m_clips[clipIndex].mediaType == ClipMediaType::Audio || m_clips[clipIndex].hasAudio;
        bool hasFaceDetections = false;
        const QString transcriptPath = activeTranscriptPathForClip(m_clips[clipIndex]);
        if (!transcriptPath.trimmed().isEmpty()) {
            editor::TranscriptEngine transcriptEngine;
            QJsonObject artifactRoot;
            if (transcriptEngine.loadFacestreamArtifact(transcriptPath, &artifactRoot)) {
                const QJsonObject continuityRoot =
                    continuityRootForClip(artifactRoot, m_clips[clipIndex].id);
                hasFaceDetections =
                    jcut::facedetections::continuityRootHasTracks(continuityRoot) ||
                    jcut::facedetections::continuityRootHasStoredPayload(continuityRoot);
            }
        }
        QMenu* faceStreamMenu = menu.addMenu(QStringLiteral("FaceDetections"));
        generateFaceDetectionsAction = faceStreamMenu->addAction(QStringLiteral("Generate FaceDetections..."));
        generateFaceDetectionsAction->setEnabled(canFaceDetections);
        deleteFaceDetectionsAction = faceStreamMenu->addAction(QStringLiteral("Delete FaceDetections..."));
        deleteFaceDetectionsAction->setEnabled(canFaceDetections && hasFaceDetections);
        propertiesAction = menu.addAction(QStringLiteral("Properties"));
        menu.addSeparator();
    }

    QAction* lockAction = nullptr;
    QAction* unlockAction = nullptr;
    if (clipIndex >= 0) {
        if (isOwnedGeneratedClipRole(
                m_clips[clipIndex].clipRole)) {
            QAction* sourceLockAction = menu.addAction(
                (m_clips[clipIndex].clipRole == ClipRole::SpeakerTitle ||
                 m_clips[clipIndex].clipRole ==
                     ClipRole::TranscriptSubtitle)
                    ? QStringLiteral("Generated from Transcript")
                    : QStringLiteral("Locked to Source"));
            sourceLockAction->setEnabled(false);
        } else if (m_clips[clipIndex].locked) {
            unlockAction = menu.addAction(QStringLiteral("Unlock"));
        } else {
            lockAction = menu.addAction(QStringLiteral("Lock"));
        }
    }

    QAction* selected = menu.exec(event->globalPos());
    if (!selected) return;

    if (selected == addTitleClipAction) {
        const int64_t insertFrame = frameFromX(event->pos().x());
        auto isTitleTrack = [this](int trackIndex) {
            if (trackIndex < 0 || trackIndex >= m_tracks.size()) {
                return false;
            }
            return m_tracks[trackIndex].name.trimmed().startsWith(
                QStringLiteral("Titles"), Qt::CaseInsensitive);
        };
        auto nextTitleTrackName = [this]() {
            int titleTrackCount = 0;
            for (const TimelineTrack& track : m_tracks) {
                if (track.name.trimmed().startsWith(QStringLiteral("Titles"), Qt::CaseInsensitive)) {
                    ++titleTrackCount;
                }
            }
            return titleTrackCount <= 0
                ? QStringLiteral("Titles")
                : QStringLiteral("Titles %1").arg(titleTrackCount + 1);
        };

        int preferredTitleTrack = -1;
        for (int i = 0; i < m_tracks.size(); ++i) {
            if (m_tracks[i].name.trimmed().compare(QStringLiteral("Titles"), Qt::CaseInsensitive) == 0) {
                preferredTitleTrack = i;
                break;
            }
        }
        if (preferredTitleTrack < 0) {
            preferredTitleTrack = m_tracks.size();
            insertTrackAt(preferredTitleTrack);
            m_tracks[preferredTitleTrack].name = QStringLiteral("Titles");
            m_tracks[preferredTitleTrack].audioEnabled = false;
        }

        int targetTrack = preferredTitleTrack;
        TimelineClip titleClip = createDefaultTitleClip(insertFrame, targetTrack);

        if (wouldClipConflictWithTrack(titleClip, targetTrack)) {
            bool placedOnTitleTrack = false;
            for (int t = 0; t < m_tracks.size(); ++t) {
                if (!isTitleTrack(t)) {
                    continue;
                }
                if (!wouldClipConflictWithTrack(titleClip, t)) {
                    targetTrack = t;
                    placedOnTitleTrack = true;
                    break;
                }
            }
            if (!placedOnTitleTrack) {
                targetTrack = trackCount();
                insertTrackAt(targetTrack);
                m_tracks[targetTrack].name = nextTitleTrackName();
                m_tracks[targetTrack].audioEnabled = false;
            }
            titleClip.trackIndex = targetTrack;
        }
        
        m_clips.push_back(titleClip);
        normalizeClipTiming(m_clips.last());
        normalizeTrackIndices();
        sortClips();
        setSelectedClipId(titleClip.id);
        if (clipsChanged) clipsChanged();
        update();
        return;
    }

    if (selected == setExportStartAction) {
        editExportRanges(
            jcut::export_range::Edit::SetStartAtPlayhead,
            m_currentFrame);
        return;
    }

    if (selected == setExportEndAction) {
        editExportRanges(
            jcut::export_range::Edit::SetEndAtPlayhead,
            m_currentFrame);
        return;
    }

    if (selected == splitExportRangeAction) {
        editExportRanges(
            jcut::export_range::Edit::SplitAtPlayhead,
            m_currentFrame);
        return;
    }

    if (selected == resetExportRangeAction) {
        editExportRanges(
            jcut::export_range::Edit::Reset,
            m_currentFrame);
        return;
    }

    if (selected == duplicateRenderFrameAction || selected == skipRenderFrameAction) {
        if (hasTargetClip) {
            openRenderSyncMarkerMenu(event->globalPos(), targetClipId);
        }
        return;
    }

    if (selected == clearRenderSyncAction) {
        clearRenderSyncMarkerAtCurrentFrame(targetClipId);
        return;
    }

    if (selected == nudgeLeftAction) {
        nudgeSelectedClip(-1);
        return;
    }

    if (selected == syncAction) {
        applyClipSelection(contextSelection, clickedClipId, false);
        if (selectionChanged) {
            selectionChanged();
        }
        if (syncRequested) {
            syncRequested(selectedClipIds());
        }
        return;
    }

    if (selected == nudgeRightAction) {
        nudgeSelectedClip(1);
        return;
    }

    if (selected == splitClipAction) {
        splitSelectedClipAtFrame(m_currentFrame);
        return;
    }

    if (selected == deleteAction) {
        if (clipIndex >= 0) {
            setSelectedClipId(m_clips[clipIndex].id);
            deleteSelectedClip();
        }
        return;
    }

    if (selected == copyTitleAction) {
        if (clipIndex >= 0) {
            if (QClipboard* clipboard = QApplication::clipboard()) {
                clipboard->setText(m_clips[clipIndex].label);
            }
        }
        return;
    }

    if (selected == copyClipNameAction) {
        if (clipIndex >= 0) {
            if (QClipboard* clipboard = QApplication::clipboard()) {
                clipboard->setText(m_clips[clipIndex].label);
            }
        }
        return;
    }

    if (selected == renderVisibleAction) {
        if (clipIndex >= 0) {
            TimelineClip& clip = m_clips[clipIndex];
            if (!clip.locked && clipHasVisuals(clip)) {
                clip.videoEnabled = renderVisibleAction->isChecked();
                if (clipsChanged) clipsChanged();
                update();
            }
        }
        return;
    }

    if (selected == gradingAction) {
        if (gradingRequested) {
            gradingRequested();
        }
        return;
    }

    if (selected == copyGradingAction) {
        if (clipIndex >= 0 && clipHasVisuals(m_clips[clipIndex])) {
            TimelineClip::GradingKeyframe grade =
                evaluateClipGradingAtFrame(m_clips[clipIndex],
                                           m_clips[clipIndex].startFrame);
            grade.frame = 0;
            const QJsonDocument document = copiedGradingDocument(grade);
            auto* mimeData = new QMimeData();
            mimeData->setData(QString::fromLatin1(kJCutGradingMimeType),
                              document.toJson(QJsonDocument::Compact));
            mimeData->setText(QString::fromUtf8(
                document.toJson(QJsonDocument::Indented)));
            if (QClipboard* clipboard = QApplication::clipboard()) {
                clipboard->setMimeData(mimeData);
            } else {
                delete mimeData;
            }
        }
        return;
    }

    if (selected == pasteGradingAction) {
        if (clipIndex >= 0) {
            TimelineClip& clip = m_clips[clipIndex];
            TimelineClip::GradingKeyframe pasted;
            if (!clip.locked &&
                clipHasVisuals(clip) &&
                gradingKeyframeFromClipboard(QApplication::clipboard(), &pasted)) {
                pasted.frame = 0;
                applyCopiedGradingToClip(clip, pasted);
                if (clipsChanged) clipsChanged();
                update();
            }
        }
        return;
    }

    if (selected == resetGradingAction) {
        TimelineClip& clip = m_clips[clipIndex];
        clip.brightness = 0.0;
        clip.contrast = 1.0;
        clip.saturation = 1.0;
        clip.opacity = 1.0;
        clip.gradingKeyframes.clear();
        normalizeClipGradingKeyframes(clip);
        clip.opacityKeyframes.clear();
        normalizeClipOpacityKeyframes(clip);
        if (clipsChanged) clipsChanged();
        update();
        return;
    }

    if (selected && selected->data().isValid()) {
        bool ok = false;
        const qreal speed = selected->data().toDouble(&ok);
        if (ok && speed > 0.0 && clipIndex >= 0) {
            TimelineClip& clip = m_clips[clipIndex];
            const qreal oldRate = qBound<qreal>(0.001, clip.playbackRate, 100.0);
            const qreal newRate = qBound<qreal>(0.001, speed, 100.0);
            if (qAbs(oldRate - newRate) > 0.0001) {
                const int64_t oldDuration = clip.durationFrames;
                // Scale duration inversely with speed change: 2x speed = half duration
                const int64_t newDuration = qMax<int64_t>(1,
                    static_cast<int64_t>(std::round(
                        static_cast<qreal>(oldDuration) * oldRate / newRate)));
                const int64_t delta = oldDuration - newDuration;
                clip.playbackRate = newRate;
                clip.durationFrames = newDuration;
                normalizeClipTiming(clip);
                // Ripple: shift all later clips on the same track left to fill the gap
                if (delta != 0) {
                    const int64_t clipEnd = clip.startFrame + newDuration;
                    for (int i = 0; i < m_clips.size(); ++i) {
                        if (i == clipIndex) continue;
                        if (m_clips[i].trackIndex == clip.trackIndex &&
                            m_clips[i].startFrame >= clip.startFrame + oldDuration - 1) {
                            m_clips[i].startFrame -= delta;
                            normalizeClipTiming(m_clips[i]);
                        }
                    }
                }
                sortClips();
            }
            if (clipsChanged) clipsChanged();
            update();
            return;
        }
    }

    if (selected == scaleToFillAction) {
        if (scaleToFillRequested && clipIndex >= 0) {
            scaleToFillRequested(m_clips[clipIndex].id);
        }
        return;
    }

    if (selected == sourceTransformLockAction && clipIndex >= 0) {
        TimelineClip& clip = m_clips[clipIndex];
        clip.sourceTransformLocked =
            sourceTransformLockAction->isChecked() && !clip.linkedSourceClipId.trimmed().isEmpty();
        if (clipsChanged) clipsChanged();
        update();
        return;
    }

    auto finishGeneratedClipMutation = [this](const QString& primarySelection) {
        normalizeTrackIndices();
        sortClips();
        if (!primarySelection.isEmpty()) {
            setSelectedClipId(primarySelection);
        }
        if (clipsChanged) {
            clipsChanged();
        }
        update();
    };
    if (selected == generateSamMaskMatteAction) {
        if (clipIndex >= 0) {
            createOrReplaceMaskMatte(m_clips[clipIndex].id);
        }
        return;
    }

    if (selected == generateSpeakerTitleClipsAction) {
        if (clipIndex >= 0) {
            const TimelineClip source = m_clips[clipIndex];
            const QString transcriptPath = activeTranscriptPathForClip(source).trimmed();
            const QVector<TranscriptSection> sections = loadTranscriptSections(transcriptPath);
            const QVector<TimelineClip> generatedTitles =
                makeSpeakerTitleClipsForTranscriptIntroductions(
                    source, transcriptPath, sections, source.trackIndex + 1,
                    SpeakerTitleFlyInSettings{});
            updateClipById(source.id, [&](TimelineClip& clip) {
                clip.titleKeyframes.clear();
                clip.speakerTitleEngineActive = !generatedTitles.isEmpty();
                clip.transcriptOverlay.showSpeakerTitle = false;
            });
            const GeneratedClipPlacementResult placement =
                ::replaceGeneratedClipsForSource(
                    m_clips,
                    m_tracks,
                    source.id,
                    ClipRole::SpeakerTitle,
                    generatedTitles,
                    QStringLiteral(
                        "Transcript • Speaker Introductions"));
            if (placement.changed) {
                finishGeneratedClipMutation(source.id);
            }
        }
        return;
    }

    if (selected == detectAction) {
        if (detectRequested && !rotoscopeSourceClipId.isEmpty()) {
            detectRequested(rotoscopeSourceClipId);
        }
        return;
    }

    if (selected == birefnetAction) {
        if (birefnetRequested && !rotoscopeSourceClipId.isEmpty()) {
            birefnetRequested(rotoscopeSourceClipId);
        }
        return;
    }

    if (selected == transcribeAction) {
        if (transcribeRequested) {
            const TimelineClip& clip = m_clips[clipIndex];
            transcribeRequested(clip.filePath, clip.label);
        }
        return;
    }

    if (selected == deleteTranscriptAction) {
        if (deleteTranscriptRequested && clipIndex >= 0) {
            const TimelineClip& clip = m_clips[clipIndex];
            const auto confirmation = QMessageBox::warning(
                this,
                QStringLiteral("Delete Transcript"),
                QStringLiteral("This will delete the transcript and all Cuts for this clip.\n\nContinue?"),
                QMessageBox::Yes | QMessageBox::Cancel,
                QMessageBox::Cancel);
            if (confirmation == QMessageBox::Yes) {
                deleteTranscriptRequested(clip.filePath);
            }
        }
        return;
    }

    if (selected == useProxyAction) {
        if (clipIndex >= 0 && m_clips[clipIndex].clipRole != ClipRole::MaskMatte) {
            m_clips[clipIndex].useProxy = useProxyAction->isChecked();
            if (useProxyAction->isChecked() && proxyPlaybackEnabledChanged) {
                proxyPlaybackEnabledChanged(true);
            }
            if (clipsChanged) {
                clipsChanged();
            }
            update();
        }
        return;
    }

    if (selected == createProxyAction) {
        if (createProxyRequested && clipIndex >= 0) {
            createProxyRequested(m_clips[clipIndex].id);
        }
        return;
    }

    if (selected == continueProxyAction) {
        if (continueProxyRequested && clipIndex >= 0) {
            continueProxyRequested(m_clips[clipIndex].id);
        }
        return;
    }

    if (selected == deleteProxyAction) {
        if (deleteProxyRequested && clipIndex >= 0) {
            deleteProxyRequested(m_clips[clipIndex].id);
        }
        return;
    }

    if (selected == generateFaceDetectionsAction) {
        if (generateFaceDetectionsRequested && clipIndex >= 0) {
            generateFaceDetectionsRequested(m_clips[clipIndex].id);
        }
        return;
    }

    if (selected == deleteFaceDetectionsAction) {
        if (deleteFaceDetectionsRequested && clipIndex >= 0) {
            deleteFaceDetectionsRequested(m_clips[clipIndex].id);
        }
        return;
    }

    if (selected == propertiesAction) {
        const TimelineClip& clip = m_clips[clipIndex];
        TimelineClip proxyDisplayClip = clip;
        proxyDisplayClip.useProxy = true;
        const QString displayProxyPath = !clip.proxyPath.isEmpty()
                                             ? clip.proxyPath
                                             : playbackProxyPathForClip(proxyDisplayClip);
        QMessageBox::information(this, QStringLiteral("Clip Properties"),
            QStringLiteral("Name: %1\nPath: %2\nProxy: %3\nUse Proxy: %4\nType: %5\nSource Kind: %6\nStart: %7\nSource In: %8\nDuration: %9 frames\nAudio start offset: %10 ms\nBrightness: %11\nContrast: %12\nSaturation: %13\nOpacity: %14\nLocked: %15")
                .arg(clip.label)
                .arg(QDir::toNativeSeparators(clip.filePath))
                .arg(displayProxyPath.isEmpty() ? QStringLiteral("None")
                                                : QDir::toNativeSeparators(displayProxyPath))
                .arg(clip.useProxy ? QStringLiteral("Yes") : QStringLiteral("No"))
                .arg(clipMediaTypeLabel(clip.mediaType))
                .arg(mediaSourceKindLabel(clip.sourceKind))
                .arg(timecodeForFrame(clip.startFrame))
                .arg(timecodeForFrame(clip.sourceInFrame))
                .arg(clip.durationFrames)
                .arg(qRound64((clip.startSubframeSamples * 1000.0) / kAudioSampleRate))
                .arg(clip.brightness, 0, 'f', 2)
                .arg(clip.contrast, 0, 'f', 2)
                .arg(clip.saturation, 0, 'f', 2)
                .arg(clip.opacity, 0, 'f', 2)
                .arg(clip.locked ? QStringLiteral("Yes") : QStringLiteral("No")));
        return;
    }

    if (selected == refreshMetadataAction) {
        auto timelineFramesFromSourceFrames = [](int64_t sourceFrames, qreal sourceFps) {
            const qreal resolvedSourceFps =
                sourceFps > 0.001 ? sourceFps : static_cast<qreal>(kTimelineFps);
            return qMax<int64_t>(
                1,
                qRound64((static_cast<qreal>(qMax<int64_t>(1, sourceFrames)) / resolvedSourceFps) *
                         static_cast<qreal>(kTimelineFps)));
        };
        auto clipLooksLikeFullSourceDuration = [&timelineFramesFromSourceFrames](const TimelineClip& clip) {
            if (clip.sourceInFrame != 0 || clip.sourceDurationFrames <= 0 || clip.durationFrames <= 0) {
                return false;
            }
            const int64_t expectedDuration =
                timelineFramesFromSourceFrames(clip.sourceDurationFrames, clip.sourceFps);
            return qAbs(clip.durationFrames - expectedDuration) <= 1;
        };

        QSet<QString> refreshIds = contextSelection;
        if (refreshIds.isEmpty() && clipIndex >= 0) {
            refreshIds.insert(m_clips[clipIndex].id);
        }
        if (refreshIds.isEmpty()) {
            return;
        }

        int refreshedCount = 0;
        int missingCount = 0;
        bool anyChanged = false;
        for (TimelineClip& clip : m_clips) {
            if (!refreshIds.contains(clip.id)) {
                continue;
            }

            const QFileInfo sourceInfo(clip.filePath);
            const bool sourceExists =
                sourceInfo.exists() &&
                (sourceInfo.isFile() || (sourceInfo.isDir() && isImageSequencePath(clip.filePath)));
            if (!sourceExists) {
                ++missingCount;
                continue;
            }

            const TimelineClip before = clip;
            const bool lookedLikeFullSourceDuration = clipLooksLikeFullSourceDuration(clip);
            const MediaProbeResult probe = probeMediaFile(
                clip.filePath,
                4.0);

            clip.mediaType = probe.mediaType;
            clip.sourceKind = probe.sourceKind;
            clip.hasAudio = probe.hasAudio;
            if (probe.fps > 0.001) {
                clip.sourceFps = probe.fps;
            }
            if (probe.durationFrames > 0) {
                clip.sourceDurationFrames = probe.durationFrames;
            }
            if (lookedLikeFullSourceDuration && clip.sourceDurationFrames > 0) {
                clip.durationFrames =
                    timelineFramesFromSourceFrames(clip.sourceDurationFrames, clip.sourceFps);
            }

            if (clip.sourceDurationFrames > 0) {
                clip.sourceInFrame = qBound<int64_t>(0, clip.sourceInFrame, clip.sourceDurationFrames - 1);
                const qreal sourceFps = clip.sourceFps > 0.001 ? clip.sourceFps : static_cast<qreal>(kTimelineFps);
                const int64_t availableSourceFrames =
                    qMax<int64_t>(1, clip.sourceDurationFrames - clip.sourceInFrame);
                const int64_t maxTimelineDuration = qMax<int64_t>(
                    1,
                    qRound64((static_cast<qreal>(availableSourceFrames) / sourceFps) *
                             static_cast<qreal>(kTimelineFps)));
                clip.durationFrames = qMin<int64_t>(clip.durationFrames, maxTimelineDuration);
            }

            TimelineClip proxyDetectionClip = clip;
            proxyDetectionClip.useProxy = true;
            const QString detectedProxyPath = playbackProxyPathForClip(proxyDetectionClip);
            if (detectedProxyPath.isEmpty()) {
                clip.proxyPath.clear();
            } else {
                clip.proxyPath = detectedProxyPath;
            }

            normalizeClipTiming(clip);
            const bool changed =
                before.mediaType != clip.mediaType ||
                before.sourceKind != clip.sourceKind ||
                before.hasAudio != clip.hasAudio ||
                qAbs(before.sourceFps - clip.sourceFps) > 0.0001 ||
                before.sourceDurationFrames != clip.sourceDurationFrames ||
                before.sourceInFrame != clip.sourceInFrame ||
                before.durationFrames != clip.durationFrames ||
                before.proxyPath != clip.proxyPath;
            anyChanged = anyChanged || changed;
            ++refreshedCount;
        }

        if (anyChanged) {
            sortClips();
            if (clipsChanged) {
                clipsChanged();
            }
            update();
        }

        QMessageBox::information(
            this,
            QStringLiteral("Refresh Metadata"),
            QStringLiteral("Refreshed %1 clip(s).\nMissing source on disk: %2.")
                .arg(refreshedCount)
                .arg(missingCount));
        return;
    }

    if (selected == lockAction) {
        m_clips[clipIndex].locked = true;
        update();
        return;
    }

    if (selected == unlockAction) {
        if (!isOwnedGeneratedClipRole(
                m_clips[clipIndex].clipRole)) {
            m_clips[clipIndex].locked = false;
        }
        update();
        return;
    }
}
