#include "editor_runtime_qt_bridge.h"
#include "editor_document_core.h"

#include "clip_serialization.h"
#include "editor_timeline_types.h"

#include <algorithm>
#include <unordered_set>

namespace {

std::string clipKind(ClipMediaType type)
{
    switch (type) {
    case ClipMediaType::Image:
        return "image";
    case ClipMediaType::Video:
        return "video";
    case ClipMediaType::Audio:
        return "audio";
    case ClipMediaType::Title:
        return "title";
    case ClipMediaType::Unknown:
    default:
        return "unknown";
    }
}

std::string clipLabel(const TimelineClip& clip)
{
    if (!clip.label.trimmed().isEmpty()) {
        return clip.label.toStdString();
    }
    if (!clip.filePath.trimmed().isEmpty()) {
        return clip.filePath.section(QLatin1Char('/'), -1).toStdString();
    }
    return std::string("clip");
}

std::string clipRoleName(ClipRole role)
{
    switch (role) {
    case ClipRole::MaskMatte:
        return "mask_matte";
    case ClipRole::EffectSynth:
        return "effect_synth";
    case ClipRole::SpeakerTitle:
        return "speaker_title";
    case ClipRole::TranscriptSubtitle:
        return "transcript_subtitle";
    case ClipRole::Beat:
        return "beat";
    case ClipRole::Media:
    default:
        return "media";
    }
}

} // namespace

namespace jcut {

EditorDocumentCore buildEditorDocumentCore(const QString& projectName,
                                           const QVector<TimelineClip>& clips,
                                           const QVector<TimelineTrack>& tracks)
{
    EditorDocumentCore document;
    document.projectName = projectName.toStdString();

    document.tracks.reserve(static_cast<std::size_t>(tracks.size()));
    for (int i = 0; i < tracks.size(); ++i) {
        const TimelineTrack& track = tracks.at(i);
        EditorTrack coreTrack;
        coreTrack.id = i + 1;
        coreTrack.label = track.name.trimmed().isEmpty()
            ? ("Track " + std::to_string(i + 1))
            : track.name.toStdString();
        coreTrack.selected = i == 0;
        coreTrack.height = track.height;
        coreTrack.visualMode = static_cast<int>(track.visualMode);
        coreTrack.gradingPreviewEnabled = track.gradingPreviewEnabled;
        coreTrack.audioEnabled = track.audioEnabled;
        coreTrack.audioBusId = track.audioBusId.toStdString();
        coreTrack.audioGain = track.audioGain;
        coreTrack.audioMuted = track.audioMuted;
        coreTrack.audioSolo = track.audioSolo;
        coreTrack.audioWaveformVisible = track.audioWaveformVisible;
        coreTrack.generatedChildTrack = track.generatedChildTrack;
        coreTrack.parentClipId = track.parentClipId.trimmed().toStdString();
        coreTrack.childClipId = track.childClipId.trimmed().toStdString();
        document.tracks.push_back(std::move(coreTrack));
    }

    std::unordered_set<std::string> seenMediaIds;
    document.clips.reserve(static_cast<std::size_t>(clips.size()));
    int nextClipId = 1;
    for (const TimelineClip& clip : clips) {
        const int trackId = clip.trackIndex + 1;
        const std::string sourcePath = clip.filePath.toStdString();
        if (!sourcePath.empty() && seenMediaIds.insert(sourcePath).second) {
            document.mediaItems.push_back({
                sourcePath,
                clipLabel(clip),
                clipKind(clip.mediaType),
                true,
                clip.hasAudio
            });
        }
        EditorClip coreClip;
        coreClip.id = nextClipId++;
        coreClip.trackId = trackId;
        coreClip.label = clipLabel(clip);
        coreClip.startFrame = static_cast<int>(clip.startFrame);
        coreClip.durationFrames = static_cast<int>(clip.durationFrames);
        coreClip.selected = document.clips.empty();
        coreClip.sourcePath = sourcePath;
        coreClip.persistentId = clip.id.toStdString();
        coreClip.clipRole = clipRoleName(clip.clipRole);
        coreClip.linkedSourceClipId =
            clip.linkedSourceClipId.trimmed().toStdString();
        coreClip.generatedFromMaskId =
            clip.generatedFromMaskId.trimmed().toStdString();
        coreClip.syncLockedToSource = clip.syncLockedToSource;
        coreClip.sourceTransformLocked = clip.sourceTransformLocked;
        coreClip.speakerFramingEnabled =
            clip.speakerFramingEnabled;
        coreClip.speakerFramingBakedTargetXNorm =
            clip.speakerFramingBakedTargetXNorm;
        coreClip.speakerFramingBakedTargetYNorm =
            clip.speakerFramingBakedTargetYNorm;
        coreClip.speakerFramingBakedTargetBoxNorm =
            clip.speakerFramingBakedTargetBoxNorm;
        coreClip.speakerFramingMinConfidence =
            clip.speakerFramingMinConfidence;
        coreClip.speakerFramingManualTrackId =
            clip.speakerFramingManualTrackId;
        coreClip.speakerFramingManualStreamId =
            clip.speakerFramingManualStreamId.toStdString();
        coreClip.speakerFramingCenterSmoothingFrames =
            clip.speakerFramingCenterSmoothingFrames;
        coreClip.speakerFramingZoomSmoothingFrames =
            clip.speakerFramingZoomSmoothingFrames;
        coreClip.speakerFramingSmoothingMode =
            clip.speakerFramingSmoothingMode;
        coreClip.speakerFramingCenterSmoothingStrength =
            clip.speakerFramingCenterSmoothingStrength;
        coreClip.speakerFramingZoomSmoothingStrength =
            clip.speakerFramingZoomSmoothingStrength;
        coreClip.speakerFramingGapHoldFrames =
            clip.speakerFramingGapHoldFrames;
        coreClip.speakerSectionMinimumWords =
            clip.speakerSectionMinimumWords;
        coreClip.selectedFaceTrackIds.assign(
            clip.selectedFaceTrackIds.begin(),
            clip.selectedFaceTrackIds.end());
        coreClip.zLevel = clip.zLevel;
        coreClip.zLevelUserSet = clip.zLevelUserSet;
        coreClip.proxyPath = clip.proxyPath.toStdString();
        coreClip.useProxy = clip.useProxy;
        coreClip.mediaKind = clipKind(clip.mediaType);
        coreClip.sourceDurationFrames = clip.sourceDurationFrames;
        coreClip.sourceInFrame = clip.sourceInFrame;
        coreClip.sourceInSubframeSamples = clip.sourceInSubframeSamples;
        coreClip.startSubframeSamples = clip.startSubframeSamples;
        coreClip.durationSubframeSamples = clip.durationSubframeSamples;
        coreClip.sourceFps = clip.sourceFps;
        coreClip.playbackRate = clip.playbackRate;
        coreClip.videoEnabled = clip.videoEnabled;
        coreClip.audioEnabled = clip.audioEnabled;
        coreClip.hasAudio = clip.hasAudio;
        coreClip.audioPresenceKnown = true;
        coreClip.audioSourceMode = clip.audioSourceMode.toStdString();
        coreClip.audioSourcePath = clip.audioSourcePath.toStdString();
        coreClip.audioSourceStatus = clip.audioSourceStatus.toStdString();
        coreClip.audioStreamIndex = clip.audioStreamIndex;
        coreClip.transcriptActiveCutPath = clip.transcriptActiveCutPath.toStdString();
        coreClip.audioBusId = clip.audioBusId.toStdString();
        coreClip.audioGain = clip.audioGain;
        coreClip.audioPan = clip.audioPan;
        coreClip.audioSolo = clip.audioSolo;
        coreClip.audioSpeechFilterAware = clip.audioSpeechFilterAware;
        coreClip.audioDynamics = clip.audioDynamics;
        coreClip.audioDynamicsSet = clip.audioDynamicsSet;
        coreClip.audioLinkedToVideo = clip.audioLinkedToVideo;
        coreClip.fadeSamples = std::max(0, clip.fadeSamples);
        coreClip.brightness = clip.brightness;
        coreClip.contrast = clip.contrast;
        coreClip.saturation = clip.saturation;
        coreClip.opacity = clip.opacity;
        coreClip.baseTranslationX = clip.baseTranslationX;
        coreClip.baseTranslationY = clip.baseTranslationY;
        coreClip.baseRotation = clip.baseRotation;
        coreClip.baseScaleX = clip.baseScaleX;
        coreClip.baseScaleY = clip.baseScaleY;
        coreClip.gradingPreviewEnabled = clip.gradingPreviewEnabled;
        coreClip.locked = clip.locked;
        coreClip.maskEnabled = clip.maskEnabled;
        coreClip.maskFramesDir = clip.maskFramesDir.toStdString();
        coreClip.maskOriginalFramesDir = clip.maskOriginalFramesDir.toStdString();
        for (const TimelineClip::MaskFuzzyRemoveEdit& edit : clip.maskFuzzyRemoveEdits) {
            coreClip.maskFuzzyRemoveEdits.push_back(EditorMaskFuzzyRemoveEdit{
                edit.recipeHash.toStdString(),
                edit.algorithm.toStdString(),
                edit.sourceSidecarDirectory.toStdString(),
                edit.materializedSidecarDirectory.toStdString(),
                edit.sourceFrame,
                edit.sourcePresentationTimestamp,
                edit.seedMaskOrdinal,
                edit.firstMaskOrdinal,
                edit.lastMaskOrdinal,
                edit.xNorm,
                edit.yNorm,
                edit.spatialReachPixels,
                edit.temporalReachFrames,
                edit.foregroundThreshold,
                edit.maximumAreaGrowth,
                edit.minimumAreaRatio,
                edit.maximumFrameFraction,
                edit.ambiguityRatio,
                edit.changedFrames,
                edit.removedPixels});
        }
        coreClip.maskFeather = clip.maskFeather;
        coreClip.maskFeatherGamma = clip.maskFeatherGamma;
        coreClip.maskFeatherFalloff = clip.maskFeatherFalloff;
        coreClip.maskEdgeGrayAmount = clip.maskEdgeGrayAmount;
        coreClip.maskEdgeGrayWidth = clip.maskEdgeGrayWidth;
        coreClip.maskEdgeGrayGamma = clip.maskEdgeGrayGamma;
        coreClip.maskDilate = clip.maskDilate;
        coreClip.maskErode = clip.maskErode;
        coreClip.maskBlur = clip.maskBlur;
        coreClip.maskTemporalStabilizeEnabled =
            clip.maskTemporalStabilizeEnabled;
        coreClip.maskTemporalStabilizeStrength =
            clip.maskTemporalStabilizeStrength;
        coreClip.maskTemporalStabilizeMotionRadius =
            clip.maskTemporalStabilizeMotionRadius;
        coreClip.maskInvert = clip.maskInvert;
        coreClip.maskShowOnly = clip.maskShowOnly;
        coreClip.maskOpacity = clip.maskOpacity;
        coreClip.maskGradeEnabled = clip.maskGradeEnabled;
        coreClip.maskGradeBrightness = clip.maskGradeBrightness;
        coreClip.maskGradeContrast = clip.maskGradeContrast;
        coreClip.maskGradeSaturation = clip.maskGradeSaturation;
        const auto copyMaskCurveToCore = [](const QVector<QPointF>& source) {
            std::vector<EditorPoint> result;
            result.reserve(source.size());
            for (const QPointF& point : source) {
                result.push_back({point.x(), point.y()});
            }
            return result.empty()
                ? std::vector<EditorPoint>{{0.0, 0.0}, {1.0, 1.0}}
                : result;
        };
        coreClip.maskGradeCurvePointsR = copyMaskCurveToCore(clip.maskGradeCurvePointsR);
        coreClip.maskGradeCurvePointsG = copyMaskCurveToCore(clip.maskGradeCurvePointsG);
        coreClip.maskGradeCurvePointsB = copyMaskCurveToCore(clip.maskGradeCurvePointsB);
        coreClip.maskGradeCurvePointsLuma = copyMaskCurveToCore(clip.maskGradeCurvePointsLuma);
        coreClip.maskGradeCurveSmoothingEnabled = clip.maskGradeCurveSmoothingEnabled;
        coreClip.maskDropShadowEnabled = clip.maskDropShadowEnabled;
        coreClip.maskDropShadowRadius = clip.maskDropShadowRadius;
        coreClip.maskDropShadowOffsetX = clip.maskDropShadowOffsetX;
        coreClip.maskDropShadowOffsetY = clip.maskDropShadowOffsetY;
        coreClip.maskDropShadowOpacity = clip.maskDropShadowOpacity;
        coreClip.maskForegroundLayerEnabled = clip.maskForegroundLayerEnabled;
        coreClip.maskRepeatEnabled = clip.maskRepeatEnabled;
        coreClip.maskRepeatDeltaX = clip.maskRepeatDeltaX;
        coreClip.maskRepeatDeltaY = clip.maskRepeatDeltaY;
        coreClip.edgeFillEffect = backgroundFillEffectToString(clip.edgeFillEffect).toStdString();
        coreClip.edgeFillPixels = clip.edgeFillPixels;
        coreClip.edgeFillPower = clip.edgeFillPower;
        coreClip.edgeFillOpacity = clip.edgeFillOpacity;
        coreClip.edgeFillBrightness = clip.edgeFillBrightness;
        coreClip.edgeFillSaturation = clip.edgeFillSaturation;
        coreClip.effectPreset = editor::effectPresetToJson(clip.effectPreset).toStdString();
        coreClip.effectEnabled = clip.effectEnabled;
        for (const TimelineClip::BoolKeyframe& keyframe :
             clip.effectEnabledKeyframes) {
            coreClip.effectEnabledKeyframes.push_back(
                EditorBoolKeyframe{keyframe.frame, keyframe.enabled});
        }
        for (const TimelineClip::EffectParameterKeyframe& keyframe :
             clip.effectParameterKeyframes) {
            EditorEffectParameterKeyframe value;
            value.frame = keyframe.frame;
            value.effectPreset =
                editor::effectPresetToJson(keyframe.effectPreset).toStdString();
            value.effectPresetKeyframed = keyframe.effectPresetKeyframed;
            value.effectRows = keyframe.effectRows;
            value.effectSpeed = keyframe.effectSpeed;
            value.effectScale = keyframe.effectScale;
            value.effectAlternateDirection = keyframe.effectAlternateDirection;
            value.differenceReferenceFrames = keyframe.differenceReferenceFrames;
            value.differenceThreshold = keyframe.differenceThreshold;
            value.differenceSoftness = keyframe.differenceSoftness;
            value.temporalEchoCount = keyframe.temporalEchoCount;
            value.temporalEchoSpacingFrames = keyframe.temporalEchoSpacingFrames;
            value.temporalEchoDecay = keyframe.temporalEchoDecay;
            value.tilingPattern =
                editor::tilingPatternToJson(keyframe.tilingPattern).toStdString();
            value.tilingSpacing = keyframe.tilingSpacing;
            value.tilingWrap = keyframe.tilingWrap;
            value.tilingUseMaskBounds = keyframe.tilingUseMaskBounds;
            value.tilingMaskIslandSigma = keyframe.tilingMaskIslandSigma;
            value.smoothEdgeCurvePoints.clear();
            for (const QPointF& point : keyframe.smoothEdgeCurvePoints) {
                value.smoothEdgeCurvePoints.push_back({point.x(), point.y()});
            }
            value.effectModulationMode =
                keyframe.effectModulationMode.toStdString();
            value.effectModulationTarget =
                keyframe.effectModulationTarget.toStdString();
            value.effectModulationAmount = keyframe.effectModulationAmount;
            value.effectModulationRate = keyframe.effectModulationRate;
            value.effectModulationPhaseDegrees =
                keyframe.effectModulationPhaseDegrees;
            value.effectSkipAwareTiming = keyframe.effectSkipAwareTiming;
            value.linearInterpolation = keyframe.linearInterpolation;
            coreClip.effectParameterKeyframes.push_back(std::move(value));
        }
        coreClip.effectModulationMode =
            clip.effectModulationMode.toStdString();
        coreClip.effectModulationTarget =
            clip.effectModulationTarget.toStdString();
        coreClip.effectModulationAmount = clip.effectModulationAmount;
        coreClip.effectModulationRate = clip.effectModulationRate;
        coreClip.effectModulationPhaseDegrees =
            clip.effectModulationPhaseDegrees;
        coreClip.effectRows = clip.effectRows;
        coreClip.effectSpeed = clip.effectSpeed;
        coreClip.effectScale = clip.effectScale;
        coreClip.effectAlternateDirection = clip.effectAlternateDirection;
        coreClip.effectSkipAwareTiming = clip.effectSkipAwareTiming;
        coreClip.differenceReferenceFrames = clip.differenceReferenceFrames;
        coreClip.differenceThreshold = clip.differenceThreshold;
        coreClip.differenceSoftness = clip.differenceSoftness;
        coreClip.temporalEchoCount = clip.temporalEchoCount;
        coreClip.temporalEchoSpacingFrames = clip.temporalEchoSpacingFrames;
        coreClip.temporalEchoDecay = clip.temporalEchoDecay;
        coreClip.tilingPattern = editor::tilingPatternToJson(clip.tilingPattern).toStdString();
        coreClip.tilingSpacing = clip.tilingSpacing;
        coreClip.tilingWrap = clip.tilingWrap;
        coreClip.smoothEdgeCurvePoints.clear();
        for (const QPointF& point : clip.smoothEdgeCurvePoints) {
            coreClip.smoothEdgeCurvePoints.push_back({point.x(), point.y()});
        }
        for (const TimelineClip::CorrectionPolygon& polygon : clip.correctionPolygons) {
            EditorCorrectionPolygon value;
            value.enabled = polygon.enabled;
            value.startFrame = polygon.startFrame;
            value.endFrame = polygon.endFrame;
            for (const QPointF& point : polygon.pointsNormalized) {
                value.pointsNormalized.push_back({point.x(), point.y()});
            }
            coreClip.correctionPolygons.push_back(std::move(value));
        }
        coreClip.transcriptOverlay.enabled = clip.transcriptOverlay.enabled;
        coreClip.transcriptOverlay.showBackground = clip.transcriptOverlay.showBackground;
        coreClip.transcriptOverlay.backgroundOpacity = clip.transcriptOverlay.backgroundOpacity;
        coreClip.transcriptOverlay.backgroundCornerRadius = clip.transcriptOverlay.backgroundCornerRadius;
        coreClip.transcriptOverlay.backgroundPadding = clip.transcriptOverlay.backgroundPadding;
        coreClip.transcriptOverlay.backgroundFrameEnabled = clip.transcriptOverlay.backgroundFrameEnabled;
        coreClip.transcriptOverlay.backgroundFrameColor = clip.transcriptOverlay.backgroundFrameColor.name(QColor::HexArgb).toStdString();
        coreClip.transcriptOverlay.backgroundFrameOpacity = clip.transcriptOverlay.backgroundFrameOpacity;
        coreClip.transcriptOverlay.backgroundFrameWidth = clip.transcriptOverlay.backgroundFrameWidth;
        coreClip.transcriptOverlay.backgroundFrameGap = clip.transcriptOverlay.backgroundFrameGap;
        coreClip.transcriptOverlay.showShadow = clip.transcriptOverlay.showShadow;
        coreClip.transcriptOverlay.shadowColor = clip.transcriptOverlay.shadowColor.name(QColor::HexArgb).toStdString();
        coreClip.transcriptOverlay.shadowOpacity = clip.transcriptOverlay.shadowOpacity;
        coreClip.transcriptOverlay.shadowOffsetX = clip.transcriptOverlay.shadowOffsetX;
        coreClip.transcriptOverlay.shadowOffsetY = clip.transcriptOverlay.shadowOffsetY;
        coreClip.transcriptOverlay.textOutlineEnabled = clip.transcriptOverlay.textOutlineEnabled;
        coreClip.transcriptOverlay.textOutlineWidth = clip.transcriptOverlay.textOutlineWidth;
        coreClip.transcriptOverlay.textOutlineColor = clip.transcriptOverlay.textOutlineColor.name(QColor::HexArgb).toStdString();
        coreClip.transcriptOverlay.textOutlineOpacity = clip.transcriptOverlay.textOutlineOpacity;
        using TextExtrudeMode = TimelineClip::TitleKeyframe::TextExtrudeMode;
        coreClip.transcriptOverlay.textExtrudeMode =
            clip.transcriptOverlay.textExtrudeMode == TextExtrudeMode::StackedCopies
                ? "stacked_copies"
                : (clip.transcriptOverlay.textExtrudeMode == TextExtrudeMode::ErodedSolid
                    ? "eroded_solid" : "none");
        coreClip.transcriptOverlay.textExtrudeDepth = clip.transcriptOverlay.textExtrudeDepth;
        coreClip.transcriptOverlay.textExtrudeBevelScale = clip.transcriptOverlay.textExtrudeBevelScale;
        coreClip.transcriptOverlay.showSpeakerTitle = clip.transcriptOverlay.showSpeakerTitle;
        coreClip.transcriptOverlay.highlightCurrentWord = clip.transcriptOverlay.highlightCurrentWord;
        coreClip.transcriptOverlay.autoScroll = clip.transcriptOverlay.autoScroll;
        coreClip.transcriptOverlay.useManualPlacement = clip.transcriptOverlay.useManualPlacement;
        coreClip.transcriptOverlay.placement.translationX = clip.transcriptOverlay.placement.translationX;
        coreClip.transcriptOverlay.placement.translationY = clip.transcriptOverlay.placement.translationY;
        coreClip.transcriptOverlay.boxWidth = clip.transcriptOverlay.boxWidth;
        coreClip.transcriptOverlay.boxHeight = clip.transcriptOverlay.boxHeight;
        coreClip.transcriptOverlay.maxLines = clip.transcriptOverlay.maxLines;
        coreClip.transcriptOverlay.maxCharsPerLine = clip.transcriptOverlay.maxCharsPerLine;
        coreClip.transcriptOverlay.fontFamily = clip.transcriptOverlay.fontFamily.toStdString();
        coreClip.transcriptOverlay.fontPointSize = clip.transcriptOverlay.fontPointSize;
        coreClip.transcriptOverlay.bold = clip.transcriptOverlay.bold;
        coreClip.transcriptOverlay.italic = clip.transcriptOverlay.italic;
        coreClip.transcriptOverlay.textColor = clip.transcriptOverlay.textColor.name(QColor::HexArgb).toStdString();
        coreClip.transcriptOverlay.textOpacity = clip.transcriptOverlay.textOpacity;
        coreClip.transcriptOverlay.backgroundColor = clip.transcriptOverlay.backgroundColor.name(QColor::HexArgb).toStdString();
        coreClip.transcriptOverlay.highlightColor = clip.transcriptOverlay.highlightColor.name(QColor::HexArgb).toStdString();
        coreClip.transcriptOverlay.highlightTextColor = clip.transcriptOverlay.highlightTextColor.name(QColor::HexArgb).toStdString();
        coreClip.surfaceBackground360 = clip.surfaceBackground360;
        for (const TimelineClip::BoolKeyframe& keyframe :
             clip.speakerFramingEnabledKeyframes) {
            coreClip.speakerFramingEnabledKeyframes.push_back(
                {keyframe.frame, keyframe.enabled});
        }
        const auto copySpeakerFramingKeyframes =
            [](const QVector<TimelineClip::TransformKeyframe>& source) {
                std::vector<EditorTransformKeyframe> result;
                result.reserve(
                    static_cast<std::size_t>(source.size()));
                for (const TimelineClip::TransformKeyframe& keyframe :
                     source) {
                    result.push_back({
                        keyframe.frame,
                        keyframe.title.toStdString(),
                        keyframe.translationX,
                        keyframe.translationY,
                        keyframe.rotation,
                        keyframe.scaleX,
                        keyframe.scaleY,
                        keyframe.linearInterpolation,
                        keyframe.linearInterpolation ? "linear" : "step",
                        keyframe.rotationX,
                        keyframe.rotationY,
                        keyframe.rotationZ,
                        keyframe.depth,
                        keyframe.scale3D,
                        keyframe.warpX,
                        keyframe.warpY,
                        keyframe.warpPerspective});
                }
                return result;
            };
        coreClip.speakerFramingKeyframes =
            copySpeakerFramingKeyframes(
                clip.speakerFramingKeyframes);
        coreClip.speakerFramingTargetKeyframes =
            copySpeakerFramingKeyframes(
                clip.speakerFramingTargetKeyframes);
        for (const TimelineClip::TransformKeyframe& keyframe : clip.transformKeyframes) {
            coreClip.transformKeyframes.push_back({
                keyframe.frame,
                keyframe.title.toStdString(),
                keyframe.translationX,
                keyframe.translationY,
                keyframe.rotation,
                keyframe.scaleX,
                keyframe.scaleY,
                keyframe.linearInterpolation,
                keyframe.interpolationMode.trimmed().isEmpty()
                    ? (keyframe.linearInterpolation ? std::string("linear") : std::string("step"))
                    : keyframe.interpolationMode.trimmed().toStdString(),
                keyframe.rotationX,
                keyframe.rotationY,
                keyframe.rotationZ,
                keyframe.depth,
                keyframe.scale3D,
                keyframe.warpX,
                keyframe.warpY,
                keyframe.warpPerspective
            });
        }
        for (const TimelineClip::WarpKeyframe& keyframe : clip.warpKeyframes) {
            coreClip.warpKeyframes.push_back({
                keyframe.frame,
                keyframe.title.toStdString(),
                keyframe.warpX,
                keyframe.warpY,
                keyframe.warpPerspective,
                keyframe.surfaceMode.trimmed().isEmpty()
                    ? std::string("flat")
                    : keyframe.surfaceMode.trimmed().toStdString(),
                keyframe.surfaceAmount,
                keyframe.surfaceRadius,
                keyframe.surfacePhase,
                keyframe.surfaceSegments,
                keyframe.linearInterpolation,
                keyframe.interpolationMode.trimmed().isEmpty()
                    ? (keyframe.linearInterpolation ? std::string("linear") : std::string("step"))
                    : keyframe.interpolationMode.trimmed().toStdString()
            });
        }
        for (const TimelineClip::GradingKeyframe& keyframe : clip.gradingKeyframes) {
            EditorGradingKeyframe value;
            value.frame = keyframe.frame;
            value.brightness = keyframe.brightness;
            value.contrast = keyframe.contrast;
            value.saturation = keyframe.saturation;
            value.opacity = keyframe.opacity;
            value.linearInterpolation = keyframe.linearInterpolation;
            value.shadowsR = keyframe.shadowsR;
            value.shadowsG = keyframe.shadowsG;
            value.shadowsB = keyframe.shadowsB;
            value.midtonesR = keyframe.midtonesR;
            value.midtonesG = keyframe.midtonesG;
            value.midtonesB = keyframe.midtonesB;
            value.highlightsR = keyframe.highlightsR;
            value.highlightsG = keyframe.highlightsG;
            value.highlightsB = keyframe.highlightsB;
            const auto copyPoints = [](const QVector<QPointF>& points) {
                std::vector<EditorPoint> result;
                result.reserve(static_cast<std::size_t>(points.size()));
                for (const QPointF& point : points) {
                    result.push_back({point.x(), point.y()});
                }
                if (result.empty()) {
                    result = {{0.0, 0.0}, {1.0, 1.0}};
                }
                return result;
            };
            value.curvePointsR = copyPoints(keyframe.curvePointsR);
            value.curvePointsG = copyPoints(keyframe.curvePointsG);
            value.curvePointsB = copyPoints(keyframe.curvePointsB);
            value.curvePointsLuma = copyPoints(keyframe.curvePointsLuma);
            value.curveThreePointLock = keyframe.curveThreePointLock;
            value.curveSmoothingEnabled = keyframe.curveSmoothingEnabled;
            coreClip.gradingKeyframes.push_back(std::move(value));
        }
        for (const TimelineClip::OpacityKeyframe& keyframe : clip.opacityKeyframes) {
            coreClip.opacityKeyframes.push_back({
                keyframe.frame,
                keyframe.opacity,
                keyframe.linearInterpolation
            });
        }
        for (const TimelineClip::TitleKeyframe& keyframe : clip.titleKeyframes) {
            const auto materialName = [](TimelineClip::TitleKeyframe::MaterialStyle style) {
                using Style = TimelineClip::TitleKeyframe::MaterialStyle;
                switch (style) {
                case Style::Neon: return std::string("neon");
                case Style::DiagonalStripes: return std::string("diagonal_stripes");
                case Style::Grid: return std::string("grid");
                case Style::ImagePattern: return std::string("image_pattern");
                case Style::Solid: return std::string("solid");
                }
                return std::string("solid");
            };
            const auto extrudeName = [](TimelineClip::TitleKeyframe::TextExtrudeMode mode) {
                using Mode = TimelineClip::TitleKeyframe::TextExtrudeMode;
                if (mode == Mode::StackedCopies) return std::string("stacked_copies");
                if (mode == Mode::ErodedSolid) return std::string("eroded_solid");
                return std::string("none");
            };
            EditorTitleKeyframe value;
            value.frame = keyframe.frame;
            value.text = keyframe.text.toStdString();
            value.translationX = keyframe.translationX;
            value.translationY = keyframe.translationY;
            value.fontSize = keyframe.fontSize;
            value.opacity = keyframe.opacity;
            value.fontFamily = keyframe.fontFamily.toStdString();
            value.bold = keyframe.bold;
            value.italic = keyframe.italic;
            value.color = keyframe.color.name(QColor::HexArgb).toStdString();
            value.linearInterpolation = keyframe.linearInterpolation;
            value.autoFitToOutput = keyframe.autoFitToOutput;
            value.logoPath = keyframe.logoPath.toStdString();
            value.logoAfterTextArcFit = keyframe.logoAfterTextArcFit;
            value.logoArcPaddingDegrees = keyframe.logoArcPaddingDegrees;
            value.logoScale = keyframe.logoScale;
            value.hideReverseFacing = keyframe.hideReverseFacing;
            value.textMaterialStyle = materialName(keyframe.textMaterialStyle);
            value.textPatternImagePath = keyframe.textPatternImagePath.toStdString();
            value.textPatternScale = keyframe.textPatternScale;
            value.dropShadowEnabled = keyframe.dropShadowEnabled;
            value.dropShadowColor = keyframe.dropShadowColor.name(QColor::HexArgb).toStdString();
            value.dropShadowOpacity = keyframe.dropShadowOpacity;
            value.dropShadowOffsetX = keyframe.dropShadowOffsetX;
            value.dropShadowOffsetY = keyframe.dropShadowOffsetY;
            value.windowEnabled = keyframe.windowEnabled;
            value.windowColor = keyframe.windowColor.name(QColor::HexArgb).toStdString();
            value.windowOpacity = keyframe.windowOpacity;
            value.windowPadding = keyframe.windowPadding;
            value.windowWidth = keyframe.windowWidth;
            value.windowFrameEnabled = keyframe.windowFrameEnabled;
            value.windowFrameColor = keyframe.windowFrameColor.name(QColor::HexArgb).toStdString();
            value.windowFrameOpacity = keyframe.windowFrameOpacity;
            value.windowFrameWidth = keyframe.windowFrameWidth;
            value.windowFrameGap = keyframe.windowFrameGap;
            value.windowFrameMaterialStyle = materialName(keyframe.windowFrameMaterialStyle);
            value.windowFramePatternImagePath = keyframe.windowFramePatternImagePath.toStdString();
            value.windowFramePatternScale = keyframe.windowFramePatternScale;
            value.vulkan3DEnabled = keyframe.vulkan3DEnabled;
            value.vulkan3DExtrudeEnabled = keyframe.vulkan3DExtrudeEnabled;
            value.textExtrudeMode = extrudeName(keyframe.textExtrudeMode);
            value.vulkan3DExtrudeDepth = keyframe.vulkan3DExtrudeDepth;
            value.vulkan3DBevelScale = keyframe.vulkan3DBevelScale;
            value.vulkan3DMeshQuality = keyframe.vulkan3DMeshQuality;
            value.vulkan3DYawDegrees = keyframe.vulkan3DYawDegrees;
            value.vulkan3DPitchDegrees = keyframe.vulkan3DPitchDegrees;
            value.vulkan3DRollDegrees = keyframe.vulkan3DRollDegrees;
            value.vulkan3DDepth = keyframe.vulkan3DDepth;
            value.vulkan3DScale = keyframe.vulkan3DScale;
            value.warpX = keyframe.warpX;
            value.warpY = keyframe.warpY;
            value.warpPerspective = keyframe.warpPerspective;
            coreClip.titleKeyframes.push_back(std::move(value));
        }
        document.clips.push_back(std::move(coreClip));
    }

    return document;
}

} // namespace jcut
