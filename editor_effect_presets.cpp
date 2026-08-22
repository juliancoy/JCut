#include "editor_effect_presets.h"

#include "editor_shared_keyframes.h"
#include "editor_shared_media.h"
#include "editor_shared_transcript.h"
#include "speaker_title_core.h"
#include "timeline_fps.h"

#include <QHash>
#include <QDir>
#include <QFileInfo>
#include <QUuid>

#include <algorithm>
#include <cmath>

namespace {

bool clipRangesOverlap(const TimelineClip& a, const TimelineClip& b)
{
    const int64_t aStart = a.startFrame;
    const int64_t aEnd = a.startFrame + qMax<int64_t>(1, a.durationFrames);
    const int64_t bStart = b.startFrame;
    const int64_t bEnd = b.startFrame + qMax<int64_t>(1, b.durationFrames);
    return aStart < bEnd && bStart < aEnd;
}

bool clipIdExists(const QVector<TimelineClip>& clips, const QString& id)
{
    for (const TimelineClip& clip : clips) {
        if (clip.id == id) {
            return true;
        }
    }
    return false;
}

bool trackNameStartsWith(const QVector<TimelineTrack>& tracks, int trackIndex, const QString& prefix)
{
    return trackIndex >= 0 &&
           trackIndex < tracks.size() &&
           tracks.at(trackIndex).name.trimmed().startsWith(prefix, Qt::CaseInsensitive);
}

QString nextGeneratedTrackName(const QVector<TimelineTrack>& tracks, const QString& baseName)
{
    int count = 0;
    for (const TimelineTrack& track : tracks) {
        if (track.name.trimmed().startsWith(baseName, Qt::CaseInsensitive)) {
            ++count;
        }
    }
    return count <= 0 ? baseName : QStringLiteral("%1 %2").arg(baseName).arg(count + 1);
}

bool wouldClipConflictWithTrack(const QVector<TimelineClip>& clips, const TimelineClip& clip, int trackIndex)
{
    for (const TimelineClip& existing : clips) {
        if (existing.trackIndex == trackIndex && clipRangesOverlap(existing, clip)) {
            return true;
        }
    }
    return false;
}

bool transformKeyframesEqual(const QVector<TimelineClip::TransformKeyframe>& a,
                             const QVector<TimelineClip::TransformKeyframe>& b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (int i = 0; i < a.size(); ++i) {
        const TimelineClip::TransformKeyframe& left = a.at(i);
        const TimelineClip::TransformKeyframe& right = b.at(i);
        if (left.frame != right.frame ||
            left.title != right.title ||
            left.translationX != right.translationX ||
            left.translationY != right.translationY ||
            left.rotation != right.rotation ||
            left.scaleX != right.scaleX ||
            left.scaleY != right.scaleY ||
            left.linearInterpolation != right.linearInterpolation ||
            left.maskRepeatDeltaX != right.maskRepeatDeltaX ||
            left.maskRepeatDeltaY != right.maskRepeatDeltaY) {
            return false;
        }
    }
    return true;
}

bool warpKeyframesEqual(const QVector<TimelineClip::WarpKeyframe>& a,
                        const QVector<TimelineClip::WarpKeyframe>& b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (int i = 0; i < a.size(); ++i) {
        const TimelineClip::WarpKeyframe& left = a.at(i);
        const TimelineClip::WarpKeyframe& right = b.at(i);
        if (left.frame != right.frame ||
            left.title != right.title ||
            left.warpX != right.warpX ||
            left.warpY != right.warpY ||
            left.warpPerspective != right.warpPerspective ||
            left.surfaceMode != right.surfaceMode ||
            left.surfaceAmount != right.surfaceAmount ||
            left.surfaceRadius != right.surfaceRadius ||
            left.surfacePhase != right.surfacePhase ||
            left.surfaceSegments != right.surfaceSegments ||
            left.linearInterpolation != right.linearInterpolation ||
            left.interpolationMode != right.interpolationMode) {
            return false;
        }
    }
    return true;
}

int appendGeneratedTrack(QVector<TimelineTrack>& tracks, const QString& trackBaseName)
{
    TimelineTrack track;
    track.name = nextGeneratedTrackName(tracks, trackBaseName);
    track.audioEnabled = false;
    track.audioWaveformVisible = false;
    tracks.push_back(track);
    return tracks.size() - 1;
}

bool generatedTrackCarriesAudio(ClipRole role)
{
    return role == ClipRole::Beat;
}

bool isSupportedMaskMatteParent(const TimelineClip& clip)
{
    return clip.clipRole == ClipRole::Media &&
           clip.mediaType == ClipMediaType::Video &&
           !clip.id.trimmed().isEmpty() &&
           !clip.filePath.trimmed().isEmpty();
}

QString effectiveMaskSidecarId(const TimelineClip& clip)
{
    const QString directory = clip.maskFramesDir.trimmed();
    const QString persistedId = clip.generatedFromMaskId.trimmed();
    if (!persistedId.isEmpty() && persistedId != directory) {
        return persistedId;
    }
    return directory.isEmpty()
        ? QString()
        : editor::masks::stableMaskSidecarId(directory);
}

} // namespace

QVector<EffectPresetUiOption> effectPresetUiOptions()
{
    return {
        {QStringLiteral("Off"), ClipEffectPreset::None, QStringLiteral("General")},

        {QStringLiteral("Mirror ring"), ClipEffectPreset::MirrorRing, QStringLiteral("Mirror & Geometry")},
        {QStringLiteral("Kaleidoscope"), ClipEffectPreset::Kaleidoscope, QStringLiteral("Mirror & Geometry")},
        {QStringLiteral("Quad mirror"), ClipEffectPreset::QuadMirror, QStringLiteral("Mirror & Geometry")},
        {QStringLiteral("Infinite mirror"), ClipEffectPreset::InfiniteMirror, QStringLiteral("Mirror & Geometry")},
        {QStringLiteral("Tessellation"), ClipEffectPreset::Tessellation, QStringLiteral("Mirror & Geometry")},
        {QStringLiteral("Hexagonal prism"), ClipEffectPreset::HexagonalPrism, QStringLiteral("Mirror & Geometry")},
        {QStringLiteral("Droste"), ClipEffectPreset::Droste, QStringLiteral("Mirror & Geometry")},
        {QStringLiteral("Recursive zoom tile"), ClipEffectPreset::RecursiveZoomTile, QStringLiteral("Mirror & Geometry")},
        {QStringLiteral("Recursive zoom tunnel"), ClipEffectPreset::RecursiveZoomTunnel, QStringLiteral("Mirror & Geometry")},
        {QStringLiteral("Recursive zoom mirror box"), ClipEffectPreset::RecursiveZoomMirrorBox, QStringLiteral("Mirror & Geometry")},
        {QStringLiteral("Recursive zoom spiral"), ClipEffectPreset::RecursiveZoomSpiral, QStringLiteral("Mirror & Geometry")},
        {QStringLiteral("Recursive zoom kaleidoscope"), ClipEffectPreset::RecursiveZoomKaleidoscope, QStringLiteral("Mirror & Geometry")},
        {QStringLiteral("Recursive zoom radial repeat"), ClipEffectPreset::RecursiveZoomRadialRepeat, QStringLiteral("Mirror & Geometry")},
        {QStringLiteral("Recursive zoom pixel mosaic"), ClipEffectPreset::RecursiveZoomPixelMosaic, QStringLiteral("Mirror & Geometry")},

        {QStringLiteral("Polar tunnel"), ClipEffectPreset::PolarTunnel, QStringLiteral("Warp & Distort")},
        {QStringLiteral("Tiny planet"), ClipEffectPreset::TinyPlanet, QStringLiteral("Warp & Distort")},
        {QStringLiteral("Twirl / vortex"), ClipEffectPreset::TwirlVortex, QStringLiteral("Warp & Distort")},
        {QStringLiteral("Ripple / shockwave"), ClipEffectPreset::RippleShockwave, QStringLiteral("Warp & Distort")},
        {QStringLiteral("Displacement map"), ClipEffectPreset::DisplacementMap, QStringLiteral("Warp & Distort")},
        {QStringLiteral("Glass / refraction"), ClipEffectPreset::GlassRefraction, QStringLiteral("Warp & Distort")},
        {QStringLiteral("Smooth Edge"), ClipEffectPreset::SmoothEdge, QStringLiteral("Warp & Distort")},
        {QStringLiteral("Temporal echo"), ClipEffectPreset::TemporalEcho, QStringLiteral("Time & Repeat")},
        {QStringLiteral("Slit scan"), ClipEffectPreset::SlitScan, QStringLiteral("Time & Repeat")},
        {QStringLiteral("Freeze pattern"), ClipEffectPreset::FreezePattern, QStringLiteral("Time & Repeat")},
        {QStringLiteral("Step repeater"), ClipEffectPreset::StepRepeat, QStringLiteral("Time & Repeat")},
        {QStringLiteral("Step repeat fill"), ClipEffectPreset::StepRepeatFill, QStringLiteral("Time & Repeat")},
        {QStringLiteral("Source mosaic grid"), ClipEffectPreset::SourceMosaicGrid, QStringLiteral("Time & Repeat")},
        {QStringLiteral("Source mosaic stagger"), ClipEffectPreset::SourceMosaicStagger, QStringLiteral("Time & Repeat")},
        {QStringLiteral("Source mosaic hex"), ClipEffectPreset::SourceMosaicHex, QStringLiteral("Time & Repeat")},
        {QStringLiteral("Source mosaic radial"), ClipEffectPreset::SourceMosaicRadial, QStringLiteral("Time & Repeat")},
        {QStringLiteral("Source mosaic flow"), ClipEffectPreset::SourceMosaicFlow, QStringLiteral("Time & Repeat")},
        {QStringLiteral("Source image tiling"), ClipEffectPreset::SourceTile, QStringLiteral("Time & Repeat")},
        {QStringLiteral("Logo ticker rows"), ClipEffectPreset::NewsLogoTicker, QStringLiteral("Time & Repeat")},
        {QStringLiteral("Directional trim ticker"), ClipEffectPreset::DirectionalTrimTicker, QStringLiteral("Time & Repeat")},
        {QStringLiteral("Alternating motion background"), ClipEffectPreset::AlternatingMotionBackground, QStringLiteral("Time & Repeat")},
        {QStringLiteral("Encircle person"), ClipEffectPreset::PersonOrbit, QStringLiteral("Time & Repeat")},
        {QStringLiteral("Directional frame echo"), ClipEffectPreset::DirectionalFrameEcho, QStringLiteral("Time & Repeat")},

        {QStringLiteral("Pixel sorting"), ClipEffectPreset::PixelSorting, QStringLiteral("Glitch & Stylize")},
        {QStringLiteral("Datamosh / glitch blocks"), ClipEffectPreset::DatamoshGlitch, QStringLiteral("Glitch & Stylize")},
        {QStringLiteral("RGB split / chromatic aberration"), ClipEffectPreset::RgbSplit, QStringLiteral("Glitch & Stylize")},
        {QStringLiteral("Halftone mosaic"), ClipEffectPreset::HalftoneMosaic, QStringLiteral("Glitch & Stylize")},
        {QStringLiteral("Vulkan 3D Synth"), ClipEffectPreset::Vulkan3DSynth, QStringLiteral("Glitch & Stylize")},
        {QStringLiteral("Sobel edge filter"), ClipEffectPreset::SobelEdges, QStringLiteral("Glitch & Stylize")},
        {QStringLiteral("Neon glow"), ClipEffectPreset::NeonGlow, QStringLiteral("Glitch & Stylize")},

        {QStringLiteral("Speaker mask dilation"), ClipEffectPreset::SpeakerMaskDilation, QStringLiteral("Speaker Mask")},
        {QStringLiteral("Speaker mask dilation pulse"), ClipEffectPreset::SpeakerMaskDilationPulse, QStringLiteral("Speaker Mask")},
        {QStringLiteral("Speaker mask dilation rings"), ClipEffectPreset::SpeakerMaskDilationRings, QStringLiteral("Speaker Mask")},

        {QStringLiteral("Difference matte"), ClipEffectPreset::DifferenceMatte, QStringLiteral("Keying & Matte")},
    };
}

QVector<TilingPatternUiOption> tilingPatternUiOptions()
{
    return {
        {QStringLiteral("Grid"), ClipTilingPattern::Grid},
        {QStringLiteral("Encircle"), ClipTilingPattern::Encircle},
        {QStringLiteral("Spiral XY"), ClipTilingPattern::SpiralXY},
        {QStringLiteral("Spiral XZ"), ClipTilingPattern::SpiralXZ},
        {QStringLiteral("Spiral YZ"), ClipTilingPattern::SpiralYZ},
        {QStringLiteral("Diamond"), ClipTilingPattern::Diamond},
        {QStringLiteral("Houndstooth"), ClipTilingPattern::Houndstooth},
        {QStringLiteral("Kente"), ClipTilingPattern::Kente},
    };
}

bool effectPresetUsesDirectionalControl(ClipEffectPreset preset)
{
    switch (preset) {
    case ClipEffectPreset::NewsLogoTicker:
    case ClipEffectPreset::AlternatingMotionBackground:
    case ClipEffectPreset::DirectionalTrimTicker:
    case ClipEffectPreset::SourceTile:
    case ClipEffectPreset::Vulkan3DSynth:
        return true;
    case ClipEffectPreset::None:
    case ClipEffectPreset::PersonOrbit:
    case ClipEffectPreset::FreezePattern:
    case ClipEffectPreset::StepRepeat:
    case ClipEffectPreset::StepRepeatFill:
    case ClipEffectPreset::SourceMosaicGrid:
    case ClipEffectPreset::SourceMosaicStagger:
    case ClipEffectPreset::SourceMosaicHex:
    case ClipEffectPreset::SourceMosaicRadial:
    case ClipEffectPreset::SourceMosaicFlow:
    case ClipEffectPreset::DifferenceMatte:
    case ClipEffectPreset::TemporalEcho:
    case ClipEffectPreset::MirrorRing:
    case ClipEffectPreset::Tessellation:
    case ClipEffectPreset::Kaleidoscope:
    case ClipEffectPreset::HexagonalPrism:
    case ClipEffectPreset::Droste:
    case ClipEffectPreset::RecursiveZoomTile:
    case ClipEffectPreset::RecursiveZoomTunnel:
    case ClipEffectPreset::RecursiveZoomMirrorBox:
    case ClipEffectPreset::RecursiveZoomSpiral:
    case ClipEffectPreset::RecursiveZoomKaleidoscope:
    case ClipEffectPreset::RecursiveZoomRadialRepeat:
    case ClipEffectPreset::RecursiveZoomPixelMosaic:
    case ClipEffectPreset::PolarTunnel:
    case ClipEffectPreset::TinyPlanet:
    case ClipEffectPreset::InfiniteMirror:
    case ClipEffectPreset::QuadMirror:
    case ClipEffectPreset::SlitScan:
    case ClipEffectPreset::DisplacementMap:
    case ClipEffectPreset::TwirlVortex:
    case ClipEffectPreset::RippleShockwave:
    case ClipEffectPreset::PixelSorting:
    case ClipEffectPreset::DatamoshGlitch:
    case ClipEffectPreset::RgbSplit:
    case ClipEffectPreset::HalftoneMosaic:
    case ClipEffectPreset::GlassRefraction:
    case ClipEffectPreset::SobelEdges:
    case ClipEffectPreset::NeonGlow:
    case ClipEffectPreset::SmoothEdge:
    case ClipEffectPreset::SpeakerMaskDilation:
    case ClipEffectPreset::SpeakerMaskDilationPulse:
    case ClipEffectPreset::SpeakerMaskDilationRings:
    default:
        return false;
    }
}

bool effectPresetUsesTilingControls(ClipEffectPreset preset)
{
    return preset == ClipEffectPreset::SourceTile;
}

TimelineClip makeMaskMatteClip(const TimelineClip& sourceClip)
{
    TimelineClip maskClip = sourceClip;
    const TimelineClip defaults;
    const QString sourceId = sourceClip.id.trimmed();
    const QString maskId = sourceClip.maskFramesDir.trimmed();
    maskClip.id = sourceId.isEmpty()
                      ? QStringLiteral("generated-mask-matte")
                      : QStringLiteral("%1-mask-matte").arg(sourceId);
    maskClip.clipRole = ClipRole::MaskMatte;
    maskClip.linkedSourceClipId = sourceId;
    maskClip.generatedFromMaskId = maskId.isEmpty()
        ? QString()
        : editor::masks::stableMaskSidecarId(maskId);
    maskClip.syncLockedToSource = true;
    maskClip.sourceTransformLocked = true;
    maskClip.label = sourceClip.label.trimmed().isEmpty()
                         ? QStringLiteral("Mask Matte")
                         : QStringLiteral("%1 Mask Matte").arg(sourceClip.label.trimmed());
    maskClip.locked = true;
    maskClip.videoEnabled = true;
    maskClip.hasAudio = false;
    maskClip.audioEnabled = false;
    maskClip.audioLinkedToVideo = false;
    maskClip.audioBusId.clear();
    maskClip.audioSourcePath.clear();
    maskClip.audioSourceOriginalPath.clear();
    maskClip.audioSourceStatus = QStringLiteral("generated");
    maskClip.audioStreamIndex = -1;
    maskClip.audioSourceMode = defaults.audioSourceMode;
    maskClip.audioGain = defaults.audioGain;
    maskClip.audioPan = defaults.audioPan;
    maskClip.audioSolo = defaults.audioSolo;
    maskClip.audioSourceLastVerifiedMs = 0;
    maskClip.maskEnabled = sourceClip.maskEnabled && !maskId.isEmpty();
    maskClip.maskFramesDir = maskId;
    maskClip.maskShowOnly = false;
    maskClip.maskForegroundLayerEnabled = false;
    maskClip.effectPreset = ClipEffectPreset::None;
    maskClip.effectEnabled = true;
    maskClip.effectEnabledKeyframes.clear();
    maskClip.effectModulationMode = QStringLiteral("none");
    maskClip.effectModulationTarget = QStringLiteral("scale");
    maskClip.effectModulationAmount = 0.0;
    maskClip.effectModulationRate = 1.0;
    maskClip.effectModulationPhaseDegrees = 0.0;
    maskClip.effectRows = defaults.effectRows;
    maskClip.effectSpeed = defaults.effectSpeed;
    maskClip.effectScale = defaults.effectScale;
    maskClip.effectAlternateDirection = defaults.effectAlternateDirection;
    maskClip.effectSkipAwareTiming = defaults.effectSkipAwareTiming;
    maskClip.maskRepeatEnabled = defaults.maskRepeatEnabled;
    maskClip.maskRepeatDeltaX = defaults.maskRepeatDeltaX;
    maskClip.maskRepeatDeltaY = defaults.maskRepeatDeltaY;
    maskClip.differenceReferenceFrames = defaults.differenceReferenceFrames;
    maskClip.differenceThreshold = defaults.differenceThreshold;
    maskClip.differenceSoftness = defaults.differenceSoftness;
    maskClip.temporalEchoCount = defaults.temporalEchoCount;
    maskClip.temporalEchoSpacingFrames = defaults.temporalEchoSpacingFrames;
    maskClip.temporalEchoDecay = defaults.temporalEchoDecay;
    maskClip.tilingPattern = defaults.tilingPattern;
    maskClip.tilingSpacing = defaults.tilingSpacing;
    maskClip.tilingWrap = defaults.tilingWrap;
    maskClip.effectParameterSets = {};
    // Opacity, corrections, effects, and overlays are child-owned. Start them
    // from a neutral state instead of accidentally cloning the parent's
    // evaluated visual treatment into a second layer.
    maskClip.opacity = defaults.opacity;
    maskClip.opacityKeyframes.clear();
    maskClip.correctionPolygons.clear();
    maskClip.titleKeyframes.clear();
    maskClip.speakerTitleEngineActive = false;
    maskClip.transcriptOverlay = TimelineClip::TranscriptOverlaySettings{};
    // A mask matte is independently gradeable. Do not inherit the source
    // clip's grade; migrate the former masked-area grade into its standard
    // grading model instead.
    maskClip.brightness = sourceClip.maskGradeEnabled ? sourceClip.maskGradeBrightness : 0.0;
    maskClip.contrast = sourceClip.maskGradeEnabled ? sourceClip.maskGradeContrast : 1.0;
    maskClip.saturation = sourceClip.maskGradeEnabled ? sourceClip.maskGradeSaturation : 1.0;
    maskClip.gradingKeyframes.clear();
    if (sourceClip.maskGradeEnabled) {
        TimelineClip::GradingKeyframe grade;
        grade.frame = 0;
        grade.brightness = sourceClip.maskGradeBrightness;
        grade.contrast = sourceClip.maskGradeContrast;
        grade.saturation = sourceClip.maskGradeSaturation;
        grade.curvePointsR = sourceClip.maskGradeCurvePointsR;
        grade.curvePointsG = sourceClip.maskGradeCurvePointsG;
        grade.curvePointsB = sourceClip.maskGradeCurvePointsB;
        grade.curvePointsLuma = sourceClip.maskGradeCurvePointsLuma;
        grade.curveSmoothingEnabled = sourceClip.maskGradeCurveSmoothingEnabled;
        maskClip.gradingKeyframes = {grade};
    }
    maskClip.maskGradeEnabled = false;
    maskClip.maskGradeBrightness = defaults.maskGradeBrightness;
    maskClip.maskGradeContrast = defaults.maskGradeContrast;
    maskClip.maskGradeSaturation = defaults.maskGradeSaturation;
    maskClip.maskGradeCurvePointsR.clear();
    maskClip.maskGradeCurvePointsG.clear();
    maskClip.maskGradeCurvePointsB.clear();
    maskClip.maskGradeCurvePointsLuma.clear();
    maskClip.maskGradeCurveSmoothingEnabled = defaults.maskGradeCurveSmoothingEnabled;
    maskClip.trackIndex = sourceClip.trackIndex;
    maskClip.zLevel = effectiveClipZLevel(sourceClip) + 1;
    maskClip.zLevelUserSet = false;
    return maskClip;
}

bool setMaskSidecarAssociation(TimelineClip& clip, const QString& directory)
{
    const QString normalizedDirectory = directory.trimmed();
    const QString stableId = normalizedDirectory.isEmpty()
        ? QString()
        : editor::masks::stableMaskSidecarId(normalizedDirectory);
    if (clip.maskFramesDir == normalizedDirectory &&
        clip.generatedFromMaskId == stableId) {
        return false;
    }
    clip.maskFramesDir = normalizedDirectory;
    clip.generatedFromMaskId = stableId;
    if (!clip.maskFuzzyRemoveEdits.isEmpty()) {
        int retainedEditIndex = -1;
        for (int index = 0; index < clip.maskFuzzyRemoveEdits.size(); ++index) {
            if (QDir::cleanPath(
                    clip.maskFuzzyRemoveEdits.at(index).materializedSidecarDirectory) ==
                QDir::cleanPath(normalizedDirectory)) {
                retainedEditIndex = index;
                break;
            }
        }
        if (retainedEditIndex < 0) {
            clip.maskFuzzyRemoveEdits.clear();
            clip.maskOriginalFramesDir.clear();
        } else {
            clip.maskFuzzyRemoveEdits.resize(retainedEditIndex + 1);
        }
    }
    return true;
}

QString maskMatteChildIdForSidecar(const QVector<TimelineClip>& clips,
                                   const QString& sourceClipId,
                                   const QString& stableSidecarId)
{
    const QString normalizedSourceId = sourceClipId.trimmed();
    const QString normalizedSidecarId = stableSidecarId.trimmed();
    if (normalizedSourceId.isEmpty() || normalizedSidecarId.isEmpty()) {
        return {};
    }
    for (const TimelineClip& clip : clips) {
        if (clip.clipRole == ClipRole::MaskMatte &&
            clip.linkedSourceClipId.trimmed() == normalizedSourceId &&
            effectiveMaskSidecarId(clip) == normalizedSidecarId) {
            return clip.id;
        }
    }
    return {};
}

TimelineClip makeMaskMatteClip(const TimelineClip& sourceClip,
                               const editor::masks::MaskSidecar& sidecar,
                               int zLevel)
{
    TimelineClip maskClip = makeMaskMatteClip(sourceClip);
    const QString sourceId = sourceClip.id.trimmed();
    maskClip.id = QStringLiteral("%1-mask-%2").arg(
        sourceId.isEmpty() ? QStringLiteral("generated") : sourceId,
        sidecar.id);
    maskClip.generatedFromMaskId = sidecar.id;
    maskClip.maskFramesDir = sidecar.directory;
    maskClip.maskEnabled = true;
    maskClip.maskSidecarAvailable = sidecar.isReadyForTimeline();
    maskClip.maskSidecarAvailabilityIssue = sidecar.readinessIssue;
    maskClip.trackIndex = sourceClip.trackIndex;
    maskClip.zLevel = zLevel;
    const QString sourceLabel = sourceClip.label.trimmed().isEmpty()
        ? QFileInfo(sourceClip.filePath).completeBaseName()
        : sourceClip.label.trimmed();
    maskClip.label = QStringLiteral("%1 · %2 Mask").arg(
        sourceLabel,
        sidecar.displayName.trimmed().isEmpty()
            ? QStringLiteral("Generated")
            : sidecar.displayName.trimmed());
    return maskClip;
}

bool normalizeMaskMatteClips(QVector<TimelineClip>& clips)
{
    QHash<QString, QString> sourceMaskDirectoryById;
    for (const TimelineClip& clip : std::as_const(clips)) {
        if (isSupportedMaskMatteParent(clip)) {
            sourceMaskDirectoryById.insert(clip.id.trimmed(), clip.maskFramesDir.trimmed());
        }
    }

    // The first child in persisted timeline order owns the association. This
    // deterministic rule removes malformed duplicates without merging or
    // overwriting any child-owned visual state on the retained clip.
    QSet<QString> seenAssociations;
    bool changed = false;
    const qsizetype originalSize = clips.size();
    clips.erase(std::remove_if(clips.begin(), clips.end(), [&](TimelineClip& clip) {
        if (clip.clipRole != ClipRole::MaskMatte) {
            return false;
        }

        const QString sourceId = clip.linkedSourceClipId.trimmed();
        if (!sourceMaskDirectoryById.contains(sourceId)) {
            return true;
        }

        QString directory = clip.maskFramesDir.trimmed();
        if (directory.isEmpty()) {
            directory = sourceMaskDirectoryById.value(sourceId);
            if (!directory.isEmpty() && clip.maskFramesDir != directory) {
                clip.maskFramesDir = directory;
                changed = true;
            }
        }

        const QString stableId = effectiveMaskSidecarId(clip);
        if (stableId.isEmpty()) {
            return true;
        }
        if (clip.generatedFromMaskId != stableId) {
            clip.generatedFromMaskId = stableId;
            changed = true;
        }

        const QString associationKey = sourceId + QChar(0x1f) + stableId;
        if (seenAssociations.contains(associationKey)) {
            return true;
        }
        seenAssociations.insert(associationKey);
        return false;
    }), clips.end());

    QHash<QString, int> sourceIndexById;
    for (int i = 0; i < clips.size(); ++i) {
        const QString id = clips.at(i).id.trimmed();
        if (isSupportedMaskMatteParent(clips.at(i))) {
            sourceIndexById.insert(id, i);
        }
    }

    changed = clips.size() != originalSize || changed;
    auto assignIfChanged = [&changed](auto& field, const auto& value) {
        if (field == value) {
            return;
        }
        field = value;
        changed = true;
    };

    for (TimelineClip& clip : clips) {
        if (clip.clipRole != ClipRole::MaskMatte) {
            continue;
        }

        const QString sourceId = clip.linkedSourceClipId.trimmed();
        assignIfChanged(clip.syncLockedToSource, true);
        assignIfChanged(clip.sourceTransformLocked, true);
        assignIfChanged(clip.locked, true);
        assignIfChanged(clip.videoEnabled, true);
        assignIfChanged(clip.hasAudio, false);
        assignIfChanged(clip.audioEnabled, false);
        assignIfChanged(clip.audioLinkedToVideo, false);
        assignIfChanged(clip.audioBusId, QString());
        assignIfChanged(clip.audioSourcePath, QString());
        assignIfChanged(clip.audioSourceOriginalPath, QString());
        assignIfChanged(clip.audioSourceStatus, QStringLiteral("generated"));
        assignIfChanged(clip.audioStreamIndex, -1);
        assignIfChanged(clip.maskForegroundLayerEnabled, false);
        assignIfChanged(clip.speakerTitleEngineActive, false);
        assignIfChanged(clip.transcriptOverlay.enabled, false);
        assignIfChanged(clip.transcriptOverlay.showSpeakerTitle, false);
        if (!clip.titleKeyframes.isEmpty()) {
            clip.titleKeyframes.clear();
            changed = true;
        }

        if (!sourceIndexById.contains(sourceId)) {
            continue;
        }

        TimelineClip& source = clips[sourceIndexById.value(sourceId)];
        // A generated matte is an independent child layer. The source remains
        // an ordinary full-frame layer and supplies decoded media only.
        assignIfChanged(source.maskForegroundLayerEnabled, false);
        assignIfChanged(source.maskShowOnly, false);

        assignIfChanged(clip.filePath, source.filePath);
        assignIfChanged(clip.proxyPath, source.proxyPath);
        assignIfChanged(clip.useProxy, source.useProxy);
        assignIfChanged(clip.mediaType, source.mediaType);
        assignIfChanged(clip.sourceKind, source.sourceKind);
        assignIfChanged(clip.sourceFps, source.sourceFps);
        assignIfChanged(clip.sourceDurationFrames, source.sourceDurationFrames);
        assignIfChanged(clip.sourceFrameSize, source.sourceFrameSize);
        assignIfChanged(clip.sourceInFrame, source.sourceInFrame);
        assignIfChanged(clip.sourceInSubframeSamples, source.sourceInSubframeSamples);
        assignIfChanged(clip.startFrame, source.startFrame);
        assignIfChanged(clip.startSubframeSamples, source.startSubframeSamples);
        assignIfChanged(clip.durationFrames, source.durationFrames);
        assignIfChanged(clip.durationSubframeSamples, source.durationSubframeSamples);
        assignIfChanged(clip.playbackRate, source.playbackRate);
        assignIfChanged(clip.baseTranslationX, source.baseTranslationX);
        assignIfChanged(clip.baseTranslationY, source.baseTranslationY);
        assignIfChanged(clip.baseRotation, source.baseRotation);
        assignIfChanged(clip.baseScaleX, source.baseScaleX);
        assignIfChanged(clip.baseScaleY, source.baseScaleY);
        assignIfChanged(clip.transformSkipAwareTiming, source.transformSkipAwareTiming);
        if (!transformKeyframesEqual(clip.transformKeyframes, source.transformKeyframes)) {
            clip.transformKeyframes = source.transformKeyframes;
            changed = true;
        }
        if (!warpKeyframesEqual(clip.warpKeyframes, source.warpKeyframes)) {
            clip.warpKeyframes = source.warpKeyframes;
            normalizeClipWarpKeyframes(clip);
            changed = true;
        }
        if (clip.maskFramesDir.trimmed().isEmpty()) {
            assignIfChanged(clip.maskFramesDir, source.maskFramesDir);
        }
        if (clip.generatedFromMaskId.trimmed().isEmpty() &&
            !clip.maskFramesDir.trimmed().isEmpty()) {
            assignIfChanged(clip.generatedFromMaskId,
                            editor::masks::stableMaskSidecarId(clip.maskFramesDir));
        }
        if (clip.zLevel == TimelineClip::kAutomaticZLevel) {
            assignIfChanged(clip.zLevel, effectiveClipZLevel(source) + 1);
        }
        const bool migrateLegacyMaskGrade = source.maskGradeEnabled || clip.maskGradeEnabled;
        if (migrateLegacyMaskGrade) {
            const TimelineClip& legacy = source.maskGradeEnabled ? source : clip;
            TimelineClip::GradingKeyframe grade;
            grade.frame = 0;
            grade.brightness = legacy.maskGradeBrightness;
            grade.contrast = legacy.maskGradeContrast;
            grade.saturation = legacy.maskGradeSaturation;
            grade.curvePointsR = legacy.maskGradeCurvePointsR;
            grade.curvePointsG = legacy.maskGradeCurvePointsG;
            grade.curvePointsB = legacy.maskGradeCurvePointsB;
            grade.curvePointsLuma = legacy.maskGradeCurvePointsLuma;
            grade.curveSmoothingEnabled = legacy.maskGradeCurveSmoothingEnabled;
            clip.brightness = grade.brightness;
            clip.contrast = grade.contrast;
            clip.saturation = grade.saturation;
            clip.gradingKeyframes = {grade};
            source.maskGradeEnabled = false;
            clip.maskGradeEnabled = false;
            changed = true;
        }
        assignIfChanged(clip.maskGradeEnabled, false);
    }

    return changed;
}

bool reconcileMaskMatteChildrenFromDisk(QVector<TimelineClip>& clips,
                                        bool* runtimeAvailabilityChanged)
{
    bool persistentChanged = normalizeMaskMatteClips(clips);
    bool availabilityChanged = false;
    auto setAvailability = [&availabilityChanged](TimelineClip& clip,
                                                  bool available,
                                                  const QString& issue) {
        if (clip.maskSidecarAvailable != available) {
            clip.maskSidecarAvailable = available;
            availabilityChanged = true;
        }
        if (clip.maskSidecarAvailabilityIssue != issue) {
            clip.maskSidecarAvailabilityIssue = issue;
            availabilityChanged = true;
        }
    };
    const QVector<TimelineClip> snapshot = clips;
    for (const TimelineClip& source : snapshot) {
        if (!isSupportedMaskMatteParent(source)) {
            continue;
        }
        const QVector<editor::masks::MaskSidecar> sidecars =
            editor::masks::discoverMaskSidecars(source);
        QSet<QString> discoveredIds;
        for (const editor::masks::MaskSidecar& sidecar : sidecars) {
            discoveredIds.insert(sidecar.id);
        }
        for (TimelineClip& existing : clips) {
            if (existing.clipRole != ClipRole::MaskMatte ||
                existing.linkedSourceClipId.trimmed() != source.id.trimmed()) {
                continue;
            }
            const QString sidecarId = effectiveMaskSidecarId(existing);
            if (!sidecarId.isEmpty() && discoveredIds.contains(sidecarId)) {
                continue;
            }
            const QFileInfo directory(existing.maskFramesDir.trimmed());
            setAvailability(
                existing,
                false,
                directory.isDir()
                    ? QStringLiteral("No mask frames")
                    : QStringLiteral("Sidecar missing"));
        }
        int nextZ = effectiveClipZLevel(source) + 1;
        for (const editor::masks::MaskSidecar& sidecar : sidecars) {
            auto existing = std::find_if(clips.begin(), clips.end(), [&](const TimelineClip& clip) {
                if (clip.clipRole != ClipRole::MaskMatte ||
                    clip.linkedSourceClipId.trimmed() != source.id.trimmed()) {
                    return false;
                }
                return clip.generatedFromMaskId.trimmed() == sidecar.id ||
                       editor::masks::stableMaskSidecarId(clip.maskFramesDir) == sidecar.id;
            });
            if (!sidecar.isReadyForTimeline()) {
                // Preserve a previously materialized child and its edits, but
                // never turn transient artifact availability into a durable
                // change to the user's maskEnabled intent.
                if (existing != clips.end()) {
                    setAvailability(
                        *existing,
                        sidecar.isAvailableForPersistedTimeline(),
                        sidecar.readinessIssue);
                    ++nextZ;
                }
                continue;
            }
            if (existing == clips.end()) {
                clips.push_back(makeMaskMatteClip(source, sidecar, nextZ));
                persistentChanged = true;
            } else {
                setAvailability(*existing, true, QString());
                if (existing->maskFramesDir != sidecar.directory) {
                    existing->maskFramesDir = sidecar.directory;
                    persistentChanged = true;
                }
                if (existing->generatedFromMaskId != sidecar.id) {
                    existing->generatedFromMaskId = sidecar.id;
                    persistentChanged = true;
                }
                if (!existing->zLevelUserSet && existing->zLevel != nextZ) {
                    existing->zLevel = nextZ;
                    persistentChanged = true;
                }
                // Replace only the old generated label. A user-supplied label
                // remains untouched, while migrated children become
                // distinguishable when more than one disk sidecar exists.
                const bool hasLegacyGeneratedLabel =
                    existing->id.endsWith(QStringLiteral("-mask-matte")) ||
                    existing->label.trimmed().endsWith(QStringLiteral(" Mask Matte"));
                if (hasLegacyGeneratedLabel) {
                    const QString sourceLabel = source.label.trimmed().isEmpty()
                        ? QFileInfo(source.filePath).completeBaseName()
                        : source.label.trimmed();
                    const QString desiredLabel = QStringLiteral("%1 · %2 Mask").arg(
                        sourceLabel,
                        sidecar.displayName.trimmed().isEmpty()
                            ? QStringLiteral("Generated")
                            : sidecar.displayName.trimmed());
                    if (existing->label != desiredLabel) {
                        existing->label = desiredLabel;
                        persistentChanged = true;
                    }
                }
            }
            ++nextZ;
        }
    }
    persistentChanged = normalizeMaskMatteClips(clips) || persistentChanged;
    if (runtimeAvailabilityChanged) {
        *runtimeAvailabilityChanged = availabilityChanged;
    }
    return persistentChanged;
}

bool migrateLegacyMaskGradingToMattes(QVector<TimelineClip>& clips)
{
    bool hasLegacyGrade = false;
    for (const TimelineClip& clip : std::as_const(clips)) {
        hasLegacyGrade = hasLegacyGrade || clip.maskGradeEnabled;
    }
    if (!hasLegacyGrade) return false;
    return normalizeMaskMatteClips(clips);
}

TimelineClip makeAlternatingMotionBackgroundClip(const TimelineClip& sourceClip, int trackIndex)
{
    TimelineClip effectClip = sourceClip;
    const QString sourceId = sourceClip.id.trimmed();
    effectClip.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    effectClip.clipRole = ClipRole::EffectSynth;
    effectClip.linkedSourceClipId = sourceId;
    effectClip.generatedFromMaskId.clear();
    effectClip.syncLockedToSource = false;
    effectClip.sourceTransformLocked = false;
    effectClip.label = sourceClip.label.trimmed().isEmpty()
                           ? QStringLiteral("Alternating Motion Background")
                           : QStringLiteral("%1 Motion Background").arg(sourceClip.label.trimmed());
    effectClip.trackIndex = qMax(0, trackIndex);
    effectClip.hasAudio = false;
    effectClip.audioEnabled = false;
    effectClip.audioLinkedToVideo = false;
    effectClip.audioBusId.clear();
    effectClip.audioSourcePath.clear();
    effectClip.audioSourceOriginalPath.clear();
    effectClip.audioSourceStatus = QStringLiteral("generated");
    effectClip.audioStreamIndex = -1;
    effectClip.maskEnabled = false;
    effectClip.maskFramesDir.clear();
    effectClip.maskShowOnly = false;
    effectClip.maskForegroundLayerEnabled = false;
    effectClip.effectPreset = ClipEffectPreset::AlternatingMotionBackground;
    effectClip.effectRows = qBound(1, sourceClip.effectRows == 32 ? 8 : sourceClip.effectRows, 96);
    effectClip.effectSpeed = qBound<qreal>(-8.0, sourceClip.effectSpeed, 8.0);
    effectClip.effectScale = qBound<qreal>(0.1, sourceClip.effectScale, 8.0);
    effectClip.effectAlternateDirection = true;
    return effectClip;
}

TimelineClip makeSourceTilingClip(const TimelineClip& sourceClip, int trackIndex)
{
    TimelineClip effectClip = sourceClip;
    const QString sourceId = sourceClip.id.trimmed();
    effectClip.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    effectClip.clipRole = ClipRole::EffectSynth;
    effectClip.linkedSourceClipId = sourceId;
    effectClip.generatedFromMaskId.clear();
    effectClip.syncLockedToSource = false;
    effectClip.sourceTransformLocked = false;
    effectClip.label = sourceClip.label.trimmed().isEmpty()
                           ? QStringLiteral("Source Tiling")
                           : QStringLiteral("%1 Tiling").arg(sourceClip.label.trimmed());
    effectClip.trackIndex = qMax(0, trackIndex);
    effectClip.hasAudio = false;
    effectClip.audioEnabled = false;
    effectClip.audioLinkedToVideo = false;
    effectClip.audioBusId.clear();
    effectClip.audioSourcePath.clear();
    effectClip.audioSourceOriginalPath.clear();
    effectClip.audioSourceStatus = QStringLiteral("generated");
    effectClip.audioStreamIndex = -1;
    effectClip.maskEnabled = false;
    effectClip.maskFramesDir.clear();
    effectClip.maskShowOnly = false;
    effectClip.maskForegroundLayerEnabled = false;
    effectClip.effectPreset = ClipEffectPreset::SourceTile;
    effectClip.effectRows = qBound(1, sourceClip.effectRows == 32 ? 6 : sourceClip.effectRows, 96);
    effectClip.effectSpeed = 0.0;
    effectClip.effectScale = qBound<qreal>(0.1, sourceClip.effectScale, 8.0);
    effectClip.effectAlternateDirection = false;
    effectClip.tilingPattern = ClipTilingPattern::Grid;
    effectClip.tilingSpacing = 1.0;
    effectClip.tilingWrap = true;
    return effectClip;
}

QVector<TimelineClip> makeSpeakerTitleClipsForTranscriptIntroductions(
    const TimelineClip& sourceClip,
    const QString& transcriptPath,
    const QVector<TranscriptSection>& sections,
    int trackIndex,
    int64_t titleDurationFrames,
    int64_t titleStartDelayFrames)
{
    SpeakerTitleFlyInSettings settings;
    settings.titleDurationFrames = titleDurationFrames;
    settings.titleStartDelayFrames = titleStartDelayFrames;
    return makeSpeakerTitleClipsForTranscriptIntroductions(
        sourceClip,
        transcriptPath,
        sections,
        trackIndex,
        settings);
}

QString normalizedSpeakerTitleTransformInterpolationMode(QString mode)
{
    mode = mode.trimmed().toLower();
    if (mode == QStringLiteral("step")) return QStringLiteral("step");
    if (mode == QStringLiteral("perspective") ||
        mode == QStringLiteral("perspective_linear")) {
        return QStringLiteral("perspective_linear");
    }
    if (mode == QStringLiteral("power") ||
        mode == QStringLiteral("power_law") ||
        mode == QStringLiteral("log") ||
        mode == QStringLiteral("logarithmic")) {
        return QStringLiteral("power_law");
    }
    return QStringLiteral("linear");
}

QVector<TimelineClip::TransformKeyframe> generatedSpeakerTitleTransformKeyframes(
    int64_t duration,
    const SpeakerTitleFlyInSettings& settings)
{
    const QString mode = normalizedSpeakerTitleTransformInterpolationMode(
        settings.transformInterpolationMode);
    TimelineClip::TransformKeyframe start;
    start.frame = 0;
    start.title = QStringLiteral("Generated speaker title start");
    start.linearInterpolation = mode != QStringLiteral("step");
    start.interpolationMode = mode;

    TimelineClip::TransformKeyframe end = start;
    end.frame = qBound<int64_t>(0, duration - 1, qMax<int64_t>(0, duration - 1));
    end.title = QStringLiteral("Generated speaker title settled");
    return {start, end};
}

QVector<TimelineClip> makeSpeakerTitleClipsForTranscriptIntroductions(const TimelineClip& sourceClip,
                                                                      const QString& transcriptPath,
                                                                      const QVector<TranscriptSection>& sections,
                                                                      int trackIndex,
                                                                      const SpeakerTitleFlyInSettings& settings) {
    QVector<TimelineClip> clips;
    if (sections.isEmpty() || sourceClip.durationFrames <= 0) {
        return clips;
    }

    const int64_t boundedDuration = qMax<int64_t>(kTimelineFps, settings.titleDurationFrames);
    const int64_t startDelay = qMax<int64_t>(0, settings.titleStartDelayFrames);
    const int64_t sourceStart = sourceClip.sourceInFrame;
    const int64_t sourceEndExclusive =
        sourceStart +
        qMax<int64_t>(1, qRound64(sourceClip.durationFrames * qMax<qreal>(0.001, sourceClip.playbackRate)));
    const int64_t clipTimelineEnd = sourceClip.startFrame + sourceClip.durationFrames;
    QJsonObject speakerProfiles;
    QJsonDocument transcriptDocument;
    if (loadTranscriptJsonCached(transcriptPath, &transcriptDocument) && transcriptDocument.isObject()) {
        speakerProfiles = transcriptDocument.object().value(QStringLiteral("speaker_profiles")).toObject();
    }
    QVector<TranscriptWord> words;
    for (const TranscriptSection& transcriptSection : sections) {
        for (const TranscriptWord& transcriptWord : transcriptSection.words) {
            if (!transcriptWord.skipped && !transcriptWord.text.trimmed().isEmpty() &&
                !transcriptWord.speaker.trimmed().isEmpty() && transcriptWord.startFrame >= sourceStart &&
                transcriptWord.startFrame < sourceEndExclusive) {
                words.push_back(transcriptWord);
            }
        }
    }
    std::sort(words.begin(), words.end(), [](const TranscriptWord& a, const TranscriptWord& b) {
        return a.startFrame != b.startFrame ? a.startFrame < b.startFrame : a.endFrame < b.endFrame;
    });
    if (words.isEmpty()) {
        return clips;
    }

    const qreal playbackRate = qMax<qreal>(0.001, sourceClip.playbackRate);
    const auto timelineFrameForSource = [&](int64_t sourceFrame) {
        return qBound<int64_t>(sourceClip.startFrame,
                               sourceClip.startFrame +
                                   qRound64((sourceFrame - sourceClip.sourceInFrame) / playbackRate),
                               qMax<int64_t>(sourceClip.startFrame, clipTimelineEnd - 1));
    };
    struct TitleEvent {
        QString speakerId;
        int64_t startFrame = 0;
        int priority = 0;
    };
    struct SpeakerRun {
        QString speakerId;
        int64_t startFrame = 0;
        int64_t endFrame = 0;
    };
    QVector<TitleEvent> events;
    QVector<SpeakerRun> speakerRuns;
    int runStart = 0;
    for (int index = 1; index <= words.size(); ++index) {
        const bool runEnded =
            index == words.size() || words.at(index).speaker.trimmed() != words.at(runStart).speaker.trimmed();
        if (!runEnded) {
            continue;
        }
        const QString speakerId = words.at(runStart).speaker.trimmed();
        const int64_t runStartFrame = timelineFrameForSource(words.at(runStart).startFrame);
        const int64_t runEndFrame =
            index < words.size()
                ? timelineFrameForSource(words.at(index).startFrame)
                : clipTimelineEnd;
        speakerRuns.push_back({speakerId, runStartFrame, runEndFrame});
        events.push_back({speakerId, runStartFrame, 2});
        if (settings.showAtSectionEnd) {
            int64_t runEndSourceFrame = words.at(runStart).endFrame;
            for (int runIndex = runStart + 1; runIndex < index; ++runIndex) {
                runEndSourceFrame = qMax(runEndSourceFrame, words.at(runIndex).endFrame);
            }
            const int64_t runEndExclusive = qBound<int64_t>(
                sourceClip.startFrame + 1,
                sourceClip.startFrame +
                    qCeil((qMax(words.at(runStart).startFrame, runEndSourceFrame) - sourceClip.sourceInFrame + 1) /
                          playbackRate),
                clipTimelineEnd);
            events.push_back({speakerId, qMax(runStartFrame, runEndExclusive - boundedDuration), 0});
        }
        runStart = index;
    }

    const int64_t cadence = qMax<int64_t>(0, settings.cadenceFrames);
    if (cadence > 0) {
        for (const SpeakerRun& run : std::as_const(speakerRuns)) {
            for (int64_t cadenceFrame = run.startFrame + cadence;
                 cadenceFrame < run.endFrame;
                 cadenceFrame += cadence) {
                const bool titleAlreadyScheduled =
                    std::any_of(events.cbegin(), events.cend(), [&](const TitleEvent& event) {
                        return cadenceFrame >= event.startFrame &&
                               cadenceFrame < event.startFrame + boundedDuration;
                    });
                if (!titleAlreadyScheduled) {
                    events.push_back({run.speakerId, cadenceFrame, 1});
                }
            }
        }
    }
    std::sort(events.begin(), events.end(), [](const TitleEvent& a, const TitleEvent& b) {
        return a.startFrame != b.startFrame ? a.startFrame < b.startFrame : a.priority > b.priority;
    });
    events.erase(std::unique(events.begin(), events.end(),
                             [](const TitleEvent& a, const TitleEvent& b) { return a.startFrame == b.startFrame; }),
                 events.end());

    for (int eventIndex = 0; eventIndex < events.size(); ++eventIndex) {
        const TitleEvent& event = events.at(eventIndex);
        const QString& speakerId = event.speakerId;
        const int64_t startFrame = event.startFrame;
        const int64_t nextEventFrame =
            eventIndex + 1 < events.size() ? events.at(eventIndex + 1).startFrame : clipTimelineEnd;
        const int64_t duration = qMax<int64_t>(1, std::min({boundedDuration, clipTimelineEnd - startFrame,
                                                            qMax<int64_t>(1, nextEventFrame - startFrame)}));
        const SpeakerProfile speakerProfile =
            speakerProfileFromJson(speakerId, speakerProfiles.value(speakerId).toObject());
        QStringList titleLines;
        if (settings.showSpeakerName) {
            const QString name = speakerProfile.name.trimmed();
            titleLines.push_back(name.isEmpty() ? speakerId : name);
        }
        if (settings.showSpeakerOrganization && !speakerProfile.organization.trimmed().isEmpty()) {
            titleLines.push_back(speakerProfile.organization.trimmed());
        }
        if (titleLines.isEmpty()) {
            continue;
        }
        const QString title = titleLines.join(QLatin1Char('\n'));

        TimelineClip titleClip;
        titleClip.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        titleClip.clipRole = ClipRole::SpeakerTitle;
        titleClip.linkedSourceClipId = sourceClip.id.trimmed();
        titleClip.syncLockedToSource = true;
        titleClip.locked = true;
        titleClip.sourceTransformLocked = false;
        titleClip.mediaType = ClipMediaType::Title;
        titleClip.label = QStringLiteral("Speaker: %1").arg(title);
        titleClip.startFrame = startFrame;
        titleClip.durationFrames = duration;
        titleClip.sourceDurationFrames = duration;
        titleClip.trackIndex = qMax(0, trackIndex);
        titleClip.videoEnabled = true;
        titleClip.audioEnabled = false;
        titleClip.hasAudio = false;
        titleClip.effectSkipAwareTiming = settings.respectSpeechFilterTiming;
        titleClip.color = QColor(QStringLiteral("#255f85"));

        TimelineClip::TitleKeyframe base;
        base.text = title.trimmed();
        base.translationY = 0.68;
        base.fontSize = qBound<qreal>(12.0, settings.titleFontSize, 220.0);
        base.autoFitToOutput = settings.titleAutoFitToOutput;
        base.color = QColor(QStringLiteral("#f7fbff"));
        if (speakerProfile.primaryColor.isValid()) {
            base.color = speakerProfile.primaryColor;
        }
        base.logoPath = speakerProfile.logoPath;
        base.textMaterialStyle = settings.titleTextMaterialStyle;
        base.textPatternImagePath = settings.titleTextPatternImagePath;
        base.textPatternScale = qBound<qreal>(0.10, settings.titlePatternScale, 8.0);
        base.windowEnabled = settings.titleBackgroundEnabled;
        base.windowColor = QColor(Qt::black);
        base.windowOpacity = 0.75;
        base.windowPadding = 16.0;
        base.windowWidth = qMax<qreal>(0.0, settings.titleBoxWidth);
        base.windowFrameEnabled = settings.titleBackgroundEnabled;
        base.windowFrameColor = QColor(QStringLiteral("#d7b45a"));
        if (speakerProfile.accentColor.isValid()) {
            base.windowFrameColor = speakerProfile.accentColor;
        } else if (speakerProfile.secondaryColor.isValid()) {
            base.windowFrameColor = speakerProfile.secondaryColor;
        }
        base.windowFrameOpacity = 0.58;
        base.windowFrameWidth = 1.25;
        base.windowFrameMaterialStyle = settings.titleBorderMaterialStyle;
        base.windowFramePatternImagePath = settings.titleBorderPatternImagePath;
        base.windowFramePatternScale = qBound<qreal>(0.10, settings.titlePatternScale, 8.0);
        base.dropShadowEnabled = true;
        base.dropShadowOpacity = 0.62;
        base.dropShadowOffsetX = 3.0;
        base.dropShadowOffsetY = 4.0;
        base.vulkan3DExtrudeEnabled = settings.titleExtrude3D;
        base.textExtrudeMode =
            settings.titleExtrude3D ? settings.titleExtrudeMode : TimelineClip::TitleKeyframe::TextExtrudeMode::None;
        base.vulkan3DEnabled = settings.titleExtrude3D;
        base.vulkan3DExtrudeDepth = qBound<qreal>(0.0, settings.titleExtrudeDepth, 2.0);
        base.vulkan3DBevelScale = qBound<qreal>(0.0, settings.titleBevelScale, 2.0);
        base.vulkan3DMeshQuality = 2.0;
        titleClip.titleKeyframes = {base};
        TimelineClip animationClip = titleClip;
        animationClip.durationFrames = qMin<int64_t>(boundedDuration, qMax<int64_t>(1, duration - startDelay));
        applyNewsLowerThirdFlyInPreset(animationClip, settings);
        titleClip.titleKeyframes = animationClip.titleKeyframes;
        titleClip.transformKeyframes = animationClip.transformKeyframes;
        titleClip.warpKeyframes = animationClip.warpKeyframes;
        if (startDelay > 0 && !titleClip.titleKeyframes.isEmpty()) {
            TimelineClip::TitleKeyframe waiting = titleClip.titleKeyframes.constFirst();
            waiting.frame = 0;
            waiting.opacity = 0.0;
            waiting.windowOpacity = 0.0;
            waiting.windowFrameOpacity = 0.0;
            waiting.dropShadowOpacity = 0.0;
            for (TimelineClip::TitleKeyframe& keyframe : titleClip.titleKeyframes) {
                keyframe.frame = qMin<int64_t>(duration - 1, keyframe.frame + startDelay);
            }
            for (TimelineClip::TransformKeyframe& keyframe : titleClip.transformKeyframes) {
                keyframe.frame = qMin<int64_t>(duration - 1, keyframe.frame + startDelay);
            }
            for (TimelineClip::WarpKeyframe& keyframe : titleClip.warpKeyframes) {
                keyframe.frame = qMin<int64_t>(duration - 1, keyframe.frame + startDelay);
            }
            titleClip.titleKeyframes.prepend(waiting);
        }
        clips.push_back(titleClip);
    }

    return clips;
}

int applySpeakerTitleFlyInsToSourceClip(TimelineClip& sourceClip,
                                        const QString& transcriptPath,
                                        const QVector<TranscriptSection>& sections,
                                        const SpeakerTitleFlyInSettings& settings)
{
    QVector<TimelineClip> titleClips = makeSpeakerTitleClipsForTranscriptIntroductions(
        sourceClip,
        transcriptPath,
        sections,
        sourceClip.trackIndex,
        settings);

    if (!titleClips.isEmpty()) {
        // A generated lower-third owns speaker identification. Showing the
        // transcript overlay's speaker label at the same time produces two
        // competing speaker titles; keep transcript captions, but suppress
        // their redundant identity label.
        sourceClip.transcriptOverlay.showSpeakerTitle = false;
    }

    QVector<TimelineClip::TitleKeyframe> sourceKeyframes;
    for (const TimelineClip& titleClip : titleClips) {
        const int64_t titleStartLocalFrame =
            qMax<int64_t>(0, titleClip.startFrame - sourceClip.startFrame);
        for (TimelineClip::TitleKeyframe keyframe : titleClip.titleKeyframes) {
            keyframe.frame = qBound<int64_t>(
                0,
                titleStartLocalFrame + qMax<int64_t>(0, keyframe.frame),
                qMax<int64_t>(0, sourceClip.durationFrames - 1));
            sourceKeyframes.push_back(keyframe);
        }
    }

    std::sort(sourceKeyframes.begin(),
              sourceKeyframes.end(),
              [](const TimelineClip::TitleKeyframe& a, const TimelineClip::TitleKeyframe& b) {
                  return a.frame < b.frame;
              });
    sourceClip.titleKeyframes = sourceKeyframes;
    sourceClip.speakerTitleEngineActive = !titleClips.isEmpty();
    return titleClips.size();
}

bool applyNewsLowerThirdFlyInPreset(TimelineClip& clip, const SpeakerTitleFlyInSettings& settings)
{
    if (clip.mediaType != ClipMediaType::Title) {
        return false;
    }

    const auto materialName = [](TimelineClip::TitleKeyframe::MaterialStyle style) {
        using Style = TimelineClip::TitleKeyframe::MaterialStyle;
        if (style == Style::Neon) return std::string("neon");
        if (style == Style::DiagonalStripes) return std::string("diagonal_stripes");
        if (style == Style::Grid) return std::string("grid");
        if (style == Style::ImagePattern) return std::string("image_pattern");
        return std::string("solid");
    };
    const auto materialStyle = [](const std::string& value) {
        using Style = TimelineClip::TitleKeyframe::MaterialStyle;
        if (value == "neon") return Style::Neon;
        if (value == "diagonal_stripes") return Style::DiagonalStripes;
        if (value == "grid") return Style::Grid;
        if (value == "image_pattern") return Style::ImagePattern;
        return Style::Solid;
    };
    const auto extrudeName = [](TimelineClip::TitleKeyframe::TextExtrudeMode mode) {
        using Mode = TimelineClip::TitleKeyframe::TextExtrudeMode;
        if (mode == Mode::StackedCopies) return std::string("stacked_copies");
        if (mode == Mode::ErodedSolid) return std::string("eroded_solid");
        return std::string("none");
    };
    const auto extrudeMode = [](const std::string& value) {
        using Mode = TimelineClip::TitleKeyframe::TextExtrudeMode;
        if (value == "stacked_copies") return Mode::StackedCopies;
        if (value == "eroded_solid") return Mode::ErodedSolid;
        return Mode::None;
    };
    const auto toCore = [&](const TimelineClip::TitleKeyframe& source) {
        jcut::EditorTitleKeyframe target;
        target.frame = source.frame;
        target.text = source.text.toStdString();
        target.translationX = source.translationX;
        target.translationY = source.translationY;
        target.fontSize = source.fontSize;
        target.opacity = source.opacity;
        target.fontFamily = source.fontFamily.toStdString();
        target.bold = source.bold;
        target.italic = source.italic;
        target.color = source.color.name(QColor::HexArgb).toStdString();
        target.linearInterpolation = source.linearInterpolation;
        target.autoFitToOutput = source.autoFitToOutput;
        target.logoPath = source.logoPath.toStdString();
        target.logoAfterTextArcFit = source.logoAfterTextArcFit;
        target.logoArcPaddingDegrees = source.logoArcPaddingDegrees;
        target.logoScale = source.logoScale;
        target.hideReverseFacing = source.hideReverseFacing;
        target.textMaterialStyle = materialName(source.textMaterialStyle);
        target.textPatternImagePath = source.textPatternImagePath.toStdString();
        target.textPatternScale = source.textPatternScale;
        target.dropShadowEnabled = source.dropShadowEnabled;
        target.dropShadowColor = source.dropShadowColor.name(QColor::HexArgb).toStdString();
        target.dropShadowOpacity = source.dropShadowOpacity;
        target.dropShadowOffsetX = source.dropShadowOffsetX;
        target.dropShadowOffsetY = source.dropShadowOffsetY;
        target.windowEnabled = source.windowEnabled;
        target.windowColor = source.windowColor.name(QColor::HexArgb).toStdString();
        target.windowOpacity = source.windowOpacity;
        target.windowPadding = source.windowPadding;
        target.windowWidth = source.windowWidth;
        target.windowFrameEnabled = source.windowFrameEnabled;
        target.windowFrameColor = source.windowFrameColor.name(QColor::HexArgb).toStdString();
        target.windowFrameOpacity = source.windowFrameOpacity;
        target.windowFrameWidth = source.windowFrameWidth;
        target.windowFrameGap = source.windowFrameGap;
        target.windowFrameMaterialStyle = materialName(source.windowFrameMaterialStyle);
        target.windowFramePatternImagePath =
            source.windowFramePatternImagePath.toStdString();
        target.windowFramePatternScale = source.windowFramePatternScale;
        target.vulkan3DEnabled = source.vulkan3DEnabled;
        target.vulkan3DExtrudeEnabled = source.vulkan3DExtrudeEnabled;
        target.textExtrudeMode = extrudeName(source.textExtrudeMode);
        target.vulkan3DExtrudeDepth = source.vulkan3DExtrudeDepth;
        target.vulkan3DBevelScale = source.vulkan3DBevelScale;
        target.vulkan3DMeshQuality = source.vulkan3DMeshQuality;
        target.vulkan3DYawDegrees = source.vulkan3DYawDegrees;
        target.vulkan3DPitchDegrees = source.vulkan3DPitchDegrees;
        target.vulkan3DRollDegrees = source.vulkan3DRollDegrees;
        target.vulkan3DDepth = source.vulkan3DDepth;
        target.vulkan3DScale = source.vulkan3DScale;
        target.warpX = source.warpX;
        target.warpY = source.warpY;
        target.warpPerspective = source.warpPerspective;
        return target;
    };
    const auto fromCore = [&](const jcut::EditorTitleKeyframe& source) {
        TimelineClip::TitleKeyframe target;
        target.frame = source.frame;
        target.text = QString::fromStdString(source.text);
        target.translationX = source.translationX;
        target.translationY = source.translationY;
        target.fontSize = source.fontSize;
        target.opacity = source.opacity;
        target.fontFamily = QString::fromStdString(source.fontFamily);
        target.bold = source.bold;
        target.italic = source.italic;
        target.color = QColor(QString::fromStdString(source.color));
        target.linearInterpolation = source.linearInterpolation;
        target.autoFitToOutput = source.autoFitToOutput;
        target.logoPath = QString::fromStdString(source.logoPath);
        target.logoAfterTextArcFit = source.logoAfterTextArcFit;
        target.logoArcPaddingDegrees = source.logoArcPaddingDegrees;
        target.logoScale = source.logoScale;
        target.hideReverseFacing = source.hideReverseFacing;
        target.textMaterialStyle = materialStyle(source.textMaterialStyle);
        target.textPatternImagePath =
            QString::fromStdString(source.textPatternImagePath);
        target.textPatternScale = source.textPatternScale;
        target.dropShadowEnabled = source.dropShadowEnabled;
        target.dropShadowColor =
            QColor(QString::fromStdString(source.dropShadowColor));
        target.dropShadowOpacity = source.dropShadowOpacity;
        target.dropShadowOffsetX = source.dropShadowOffsetX;
        target.dropShadowOffsetY = source.dropShadowOffsetY;
        target.windowEnabled = source.windowEnabled;
        target.windowColor = QColor(QString::fromStdString(source.windowColor));
        target.windowOpacity = source.windowOpacity;
        target.windowPadding = source.windowPadding;
        target.windowWidth = source.windowWidth;
        target.windowFrameEnabled = source.windowFrameEnabled;
        target.windowFrameColor =
            QColor(QString::fromStdString(source.windowFrameColor));
        target.windowFrameOpacity = source.windowFrameOpacity;
        target.windowFrameWidth = source.windowFrameWidth;
        target.windowFrameGap = source.windowFrameGap;
        target.windowFrameMaterialStyle =
            materialStyle(source.windowFrameMaterialStyle);
        target.windowFramePatternImagePath =
            QString::fromStdString(source.windowFramePatternImagePath);
        target.windowFramePatternScale = source.windowFramePatternScale;
        target.vulkan3DEnabled = source.vulkan3DEnabled;
        target.vulkan3DExtrudeEnabled = source.vulkan3DExtrudeEnabled;
        target.textExtrudeMode = extrudeMode(source.textExtrudeMode);
        target.vulkan3DExtrudeDepth = source.vulkan3DExtrudeDepth;
        target.vulkan3DBevelScale = source.vulkan3DBevelScale;
        target.vulkan3DMeshQuality = source.vulkan3DMeshQuality;
        target.vulkan3DYawDegrees = source.vulkan3DYawDegrees;
        target.vulkan3DPitchDegrees = source.vulkan3DPitchDegrees;
        target.vulkan3DRollDegrees = source.vulkan3DRollDegrees;
        target.vulkan3DDepth = source.vulkan3DDepth;
        target.vulkan3DScale = source.vulkan3DScale;
        target.warpX = source.warpX;
        target.warpY = source.warpY;
        target.warpPerspective = source.warpPerspective;
        return target;
    };
    const auto transformToCore = [](const TimelineClip::TransformKeyframe& source) {
        jcut::EditorTransformKeyframe target;
        target.frame = source.frame;
        target.title = source.title.toStdString();
        target.translationX = source.translationX;
        target.translationY = source.translationY;
        target.rotation = source.rotation;
        target.scaleX = source.scaleX;
        target.scaleY = source.scaleY;
        target.linearInterpolation = source.linearInterpolation;
        target.interpolationMode = source.interpolationMode.toStdString();
        target.rotationX = source.rotationX;
        target.rotationY = source.rotationY;
        target.rotationZ = source.rotationZ;
        target.depth = source.depth;
        target.scale3D = source.scale3D;
        target.warpX = source.warpX;
        target.warpY = source.warpY;
        target.warpPerspective = source.warpPerspective;
        return target;
    };
    const auto transformFromCore = [](const jcut::EditorTransformKeyframe& source) {
        TimelineClip::TransformKeyframe target;
        target.frame = source.frame;
        target.title = QString::fromStdString(source.title);
        target.translationX = source.translationX;
        target.translationY = source.translationY;
        target.rotation = source.rotation;
        target.scaleX = source.scaleX;
        target.scaleY = source.scaleY;
        target.linearInterpolation = source.linearInterpolation;
        target.interpolationMode = QString::fromStdString(source.interpolationMode);
        target.rotationX = source.rotationX;
        target.rotationY = source.rotationY;
        target.rotationZ = source.rotationZ;
        target.depth = source.depth;
        target.scale3D = source.scale3D;
        target.warpX = source.warpX;
        target.warpY = source.warpY;
        target.warpPerspective = source.warpPerspective;
        return target;
    };
    const auto warpToCore = [](const TimelineClip::WarpKeyframe& source) {
        jcut::EditorWarpKeyframe target;
        target.frame = source.frame;
        target.title = source.title.toStdString();
        target.warpX = source.warpX;
        target.warpY = source.warpY;
        target.warpPerspective = source.warpPerspective;
        target.surfaceMode = source.surfaceMode.toStdString();
        target.surfaceAmount = source.surfaceAmount;
        target.surfaceRadius = source.surfaceRadius;
        target.surfacePhase = source.surfacePhase;
        target.surfaceSegments = source.surfaceSegments;
        target.linearInterpolation = source.linearInterpolation;
        target.interpolationMode = source.interpolationMode.toStdString();
        return target;
    };
    const auto warpFromCore = [](const jcut::EditorWarpKeyframe& source) {
        TimelineClip::WarpKeyframe target;
        target.frame = source.frame;
        target.title = QString::fromStdString(source.title);
        target.warpX = source.warpX;
        target.warpY = source.warpY;
        target.warpPerspective = source.warpPerspective;
        target.surfaceMode = QString::fromStdString(source.surfaceMode);
        target.surfaceAmount = source.surfaceAmount;
        target.surfaceRadius = source.surfaceRadius;
        target.surfacePhase = source.surfacePhase;
        target.surfaceSegments = source.surfaceSegments;
        target.linearInterpolation = source.linearInterpolation;
        target.interpolationMode = QString::fromStdString(source.interpolationMode);
        return target;
    };
    jcut::EditorClip coreClip;
    coreClip.label = clip.label.toStdString();
    coreClip.mediaKind = "title";
    coreClip.durationFrames = static_cast<int>(clip.durationFrames);
    coreClip.surfaceBackground360 = clip.surfaceBackground360;
    for (const auto& keyframe : clip.titleKeyframes) {
        coreClip.titleKeyframes.push_back(toCore(keyframe));
    }
    for (const auto& keyframe : clip.transformKeyframes) {
        coreClip.transformKeyframes.push_back(transformToCore(keyframe));
    }
    for (const auto& keyframe : clip.warpKeyframes) {
        coreClip.warpKeyframes.push_back(warpToCore(keyframe));
    }
    jcut::SpeakerTitleFlyInSettingsCore coreSettings;
    coreSettings.style = static_cast<jcut::SpeakerTitleFlyInStyleCore>(
        static_cast<int>(settings.style));
    coreSettings.titleDurationFrames = settings.titleDurationFrames;
    coreSettings.titleStartDelayFrames = settings.titleStartDelayFrames;
    coreSettings.flyInFrames = settings.flyInFrames;
    coreSettings.flyOutFrames = settings.flyOutFrames;
    coreSettings.wrapRadius = settings.wrapRadius;
    coreSettings.wrapDepth = settings.wrapDepth;
    coreSettings.wrapStartAngleDegrees = settings.wrapStartAngleDegrees;
    coreSettings.wrapEndAngleDegrees = settings.wrapEndAngleDegrees;
    coreSettings.wrapPitchDegrees = settings.wrapPitchDegrees;
    coreSettings.wrapRollDegrees = settings.wrapRollDegrees;
    coreSettings.rotationStartXDegrees = settings.rotationStartXDegrees;
    coreSettings.rotationStartYDegrees = settings.rotationStartYDegrees;
    coreSettings.rotationStartZDegrees = settings.rotationStartZDegrees;
    coreSettings.title3DTransformEnabled = settings.title3DTransformEnabled;
    coreSettings.rotationEndXDegrees = settings.rotationEndXDegrees;
    coreSettings.rotationEndYDegrees = settings.rotationEndYDegrees;
    coreSettings.rotationEndZDegrees = settings.rotationEndZDegrees;
    coreSettings.depthStart = settings.depthStart;
    coreSettings.depthEnd = settings.depthEnd;
    coreSettings.title3DScaleStart = settings.title3DScaleStart;
    coreSettings.title3DScaleEnd = settings.title3DScaleEnd;
    coreSettings.warpXStart = settings.warpXStart;
    coreSettings.warpXEnd = settings.warpXEnd;
    coreSettings.warpYStart = settings.warpYStart;
    coreSettings.warpYEnd = settings.warpYEnd;
    coreSettings.warpPerspectiveStart = settings.warpPerspectiveStart;
    coreSettings.warpPerspectiveEnd = settings.warpPerspectiveEnd;
    coreSettings.transformInterpolationMode =
        normalizedSpeakerTitleTransformInterpolationMode(
            settings.transformInterpolationMode).toStdString();
    coreSettings.titleBackgroundEnabled = settings.titleBackgroundEnabled;
    coreSettings.titleTextMaterialStyle = materialName(settings.titleTextMaterialStyle);
    coreSettings.titleBorderMaterialStyle = materialName(settings.titleBorderMaterialStyle);
    coreSettings.titleTextPatternImagePath =
        settings.titleTextPatternImagePath.toStdString();
    coreSettings.titleBorderPatternImagePath =
        settings.titleBorderPatternImagePath.toStdString();
    coreSettings.titlePatternScale = settings.titlePatternScale;
    coreSettings.titleExtrude3D = settings.titleExtrude3D;
    coreSettings.titleExtrudeMode = extrudeName(settings.titleExtrudeMode);
    coreSettings.titleExtrudeDepth = settings.titleExtrudeDepth;
    coreSettings.titleBevelScale = settings.titleBevelScale;
    if (!jcut::applySpeakerTitleFlyInCore(&coreClip, coreSettings)) {
        return false;
    }
    clip.effectSkipAwareTiming = settings.respectSpeechFilterTiming;
    clip.titleKeyframes.clear();
    clip.titleKeyframes.reserve(
        static_cast<qsizetype>(coreClip.titleKeyframes.size()));
    for (const auto& keyframe : coreClip.titleKeyframes) {
        clip.titleKeyframes.push_back(fromCore(keyframe));
    }
    clip.transformKeyframes.clear();
    clip.transformKeyframes.reserve(
        static_cast<qsizetype>(coreClip.transformKeyframes.size()));
    for (const auto& keyframe : coreClip.transformKeyframes) {
        clip.transformKeyframes.push_back(transformFromCore(keyframe));
    }
    clip.warpKeyframes.clear();
    clip.warpKeyframes.reserve(
        static_cast<qsizetype>(coreClip.warpKeyframes.size()));
    for (const auto& keyframe : coreClip.warpKeyframes) {
        clip.warpKeyframes.push_back(warpFromCore(keyframe));
    }
    return true;

#if 0 // Replaced by the Qt-free speaker_title_core adapter above.

    const int64_t duration = qMax<int64_t>(static_cast<int64_t>(kTimelineFps), clip.durationFrames);
    const int64_t inEnd = qMin<int64_t>(duration - 1, qMax<int64_t>(1, settings.flyInFrames));
    const int64_t holdEnd =
        qMin<int64_t>(duration - 1, qMax<int64_t>(inEnd + 1, duration - qMax<int64_t>(1, settings.flyOutFrames)));
    const int64_t outEnd = duration - 1;

    TimelineClip::TitleKeyframe base =
        clip.titleKeyframes.isEmpty() ? TimelineClip::TitleKeyframe{} : clip.titleKeyframes.constFirst();
    if (base.text.trimmed().isEmpty()) {
        base.text = clip.label.trimmed().isEmpty() ? QStringLiteral("Speaker Name") : clip.label;
    }
    constexpr qreal kDefaultLowerThirdX = 0.0;
    constexpr qreal kDefaultLowerThirdY = 112.0;
    constexpr qreal kOffscreenX = 520.0;
    constexpr qreal kVerticalFlyOffset = 190.0;
    if (std::abs(base.translationY) < 4.0) {
        base.translationY = kDefaultLowerThirdY;
    }
    base.windowEnabled = settings.titleBackgroundEnabled;
    base.windowOpacity = qMax<qreal>(base.windowOpacity, 0.55);
    base.windowPadding = qMax<qreal>(base.windowPadding, 22.0);
    base.windowFrameEnabled = settings.titleBackgroundEnabled;
    base.windowFrameOpacity = qMax<qreal>(base.windowFrameOpacity, 0.78);
    base.windowFrameWidth = qMax<qreal>(base.windowFrameWidth, 2.0);
    base.dropShadowEnabled = true;
    base.dropShadowOpacity = qMax<qreal>(base.dropShadowOpacity, 0.72);
    base.textMaterialStyle = settings.titleTextMaterialStyle;
    base.textPatternImagePath = settings.titleTextPatternImagePath;
    base.textPatternScale = qBound<qreal>(0.10, settings.titlePatternScale, 8.0);
    base.windowFrameMaterialStyle = settings.titleBorderMaterialStyle;
    base.windowFramePatternImagePath = settings.titleBorderPatternImagePath;
    base.windowFramePatternScale = qBound<qreal>(0.10, settings.titlePatternScale, 8.0);
    base.vulkan3DExtrudeEnabled = settings.titleExtrude3D;
    base.textExtrudeMode = settings.titleExtrude3D
        ? settings.titleExtrudeMode
        : TimelineClip::TitleKeyframe::TextExtrudeMode::None;
    const bool animated3DRotation =
        std::abs(settings.rotationStartXDegrees) > 0.001 ||
        std::abs(settings.rotationStartYDegrees) > 0.001 ||
        std::abs(settings.rotationStartZDegrees) > 0.001;
    base.vulkan3DEnabled = settings.titleExtrude3D || animated3DRotation;
    base.vulkan3DExtrudeDepth = qBound<qreal>(0.0, settings.titleExtrudeDepth, 2.0);
    base.vulkan3DBevelScale = qBound<qreal>(0.0, settings.titleBevelScale, 2.0);
    base.vulkan3DMeshQuality = 2.0;
    base.dropShadowEnabled = !settings.titleExtrude3D;
    if (settings.titleExtrude3D) {
        base.dropShadowOpacity = 0.0;
    }
    base.linearInterpolation = true;

    if (settings.style == SpeakerTitleFlyInStyle::WrapAroundSpeaker) {
        base.translationY = std::abs(base.translationY) < 4.0 ? kDefaultLowerThirdY : base.translationY;
        base.windowPadding = qMin<qreal>(base.windowPadding, 14.0);
        const int64_t flyFrames = qBound<int64_t>(4, settings.flyInFrames, qMax<int64_t>(4, duration - 1));
        const int64_t arriveFrame = qBound<int64_t>(flyFrames + 1, flyFrames + qMax<int64_t>(2, flyFrames / 5), duration - 1);
        const int64_t holdFrame =
            qMin<int64_t>(duration - 1, qMax<int64_t>(arriveFrame + 1, duration - qMax<int64_t>(1, settings.flyOutFrames)));
        const int64_t outFrame = duration - 1;
        const qreal radius = qBound<qreal>(0.24, settings.wrapRadius, 1.80);
        const qreal depth = qBound<qreal>(0.0, settings.wrapDepth, 1.0);
        const qreal baseFontSize = base.fontSize;
        const qreal orbitFontSize = qMin<qreal>(baseFontSize, 30.0);
        const QString orbitText = base.text.trimmed();
        const qreal startAngle = settings.wrapStartAngleDegrees * M_PI / 180.0;
        const qreal endAngle = settings.wrapEndAngleDegrees * M_PI / 180.0;
        const qreal pitch = qBound<qreal>(-80.0, settings.wrapPitchDegrees, 80.0) * M_PI / 180.0;
        const qreal roll = settings.wrapRollDegrees * M_PI / 180.0;
        const qreal cosPitch = std::cos(pitch);
        const qreal sinPitch = std::sin(pitch);
        const qreal cosRoll = std::cos(roll);
        const qreal sinRoll = std::sin(roll);

        auto smoothStep = [](qreal t) {
            const qreal x = qBound<qreal>(0.0, t, 1.0);
            return x * x * x * (x * (x * 6.0 - 15.0) + 10.0);
        };

        auto orbitKeyframe = [&](qreal frameT) {
            TimelineClip::TitleKeyframe keyframe = base;
            keyframe.text = orbitText;
            keyframe.windowPadding = qMin<qreal>(keyframe.windowPadding, 10.0);
            keyframe.frame = qBound<int64_t>(
                0,
                static_cast<int64_t>(qRound64(frameT * static_cast<qreal>(flyFrames))),
                duration - 1);
            const qreal t = smoothStep(frameT);
            const qreal angle = startAngle + (endAngle - startAngle) * t;
            const qreal angleDegrees = angle * 180.0 / M_PI;
            qreal x = std::sin(angle) * radius;
            qreal y = 0.0;
            qreal z = -std::cos(angle);
            const qreal pitchedY = y * cosPitch - z * sinPitch;
            const qreal pitchedZ = y * sinPitch + z * cosPitch;
            y = pitchedY;
            z = pitchedZ;
            const qreal rolledX = x * cosRoll - y * sinRoll;
            const qreal rolledY = x * sinRoll + y * cosRoll;
            x = rolledX;
            y = rolledY;

            const qreal depthScale = qBound<qreal>(0.48, 1.0 + z * depth * 0.26, 1.22);
            const bool behindMask = z < -0.42 && std::abs(x) < radius * 0.42;
            const qreal visibility = behindMask
                ? qBound<qreal>(0.0, 0.12 - depth * 0.12, 0.12)
                : qBound<qreal>(0.18, 0.72 + z * depth * 0.28, 1.0);

            keyframe.translationX = qBound<qreal>(-620.0, x * 360.0, 620.0);
            keyframe.translationY = qBound<qreal>(-220.0, y * 160.0 - z * 34.0, 220.0);
            keyframe.fontSize = orbitFontSize * depthScale;
            keyframe.opacity = visibility;
            keyframe.vulkan3DEnabled = true;
            keyframe.vulkan3DYawDegrees =
                qBound<qreal>(-720.0,
                              qBound<qreal>(-62.0, -angleDegrees * 0.52, 62.0) +
                                  settings.rotationStartYDegrees * (1.0 - t),
                              720.0);
            keyframe.vulkan3DPitchDegrees = qBound<qreal>(
                -720.0,
                settings.wrapPitchDegrees + settings.rotationStartXDegrees * (1.0 - t),
                720.0);
            keyframe.vulkan3DRollDegrees = qBound<qreal>(
                -720.0,
                settings.wrapRollDegrees + settings.rotationStartZDegrees * (1.0 - t),
                720.0);
            keyframe.vulkan3DDepth = z * depth;
            keyframe.vulkan3DScale = depthScale;
            if (behindMask) {
                keyframe.windowOpacity = 0.0;
                keyframe.windowFrameOpacity = 0.0;
                keyframe.dropShadowOpacity = 0.0;
            } else {
                keyframe.windowOpacity = base.windowOpacity * qBound<qreal>(0.38, visibility, 1.0);
                keyframe.windowFrameOpacity = base.windowFrameOpacity * qBound<qreal>(0.42, visibility, 1.0);
                keyframe.dropShadowOpacity = base.dropShadowOpacity * qBound<qreal>(0.35, visibility, 1.0);
            }
            return keyframe;
        };

        QVector<TimelineClip::TitleKeyframe> keyframes;
        constexpr int kOrbitSamples = 19;
        keyframes.reserve(kOrbitSamples + 3);
        for (int sample = 0; sample < kOrbitSamples; ++sample) {
            const qreal t = static_cast<qreal>(sample) / static_cast<qreal>(kOrbitSamples - 1);
            keyframes.push_back(orbitKeyframe(t));
        }
        keyframes.first().opacity = 0.0;
        keyframes.first().windowOpacity = 0.0;
        keyframes.first().windowFrameOpacity = 0.0;
        keyframes.first().dropShadowOpacity = 0.0;

        TimelineClip::TitleKeyframe arrived = base;
        arrived.frame = arriveFrame;
        arrived.translationX = kDefaultLowerThirdX;
        arrived.opacity = 1.0;
        arrived.vulkan3DEnabled = arrived.vulkan3DExtrudeEnabled;
        arrived.vulkan3DYawDegrees = 0.0;
        arrived.vulkan3DPitchDegrees = 0.0;
        arrived.vulkan3DRollDegrees = 0.0;
        arrived.vulkan3DDepth = 0.0;
        arrived.vulkan3DScale = 1.0;

        TimelineClip::TitleKeyframe hold = arrived;
        hold.frame = holdFrame;

        TimelineClip::TitleKeyframe after = arrived;
        after.frame = outFrame;
        after.translationX = kOffscreenX;
        after.translationY = base.translationY - 0.06;
        after.fontSize = baseFontSize * 0.92;
        after.opacity = 0.0;

        keyframes.push_back(arrived);
        keyframes.push_back(hold);
        keyframes.push_back(after);
        std::sort(keyframes.begin(), keyframes.end(), [](const TimelineClip::TitleKeyframe& a,
                                                         const TimelineClip::TitleKeyframe& b) {
            return a.frame < b.frame;
        });
        clip.titleKeyframes = keyframes;
        return true;
    }

    TimelineClip::TitleKeyframe before = base;
    before.frame = 0;
    before.opacity = 0.0;
    before.vulkan3DPitchDegrees = settings.rotationStartXDegrees;
    before.vulkan3DYawDegrees = settings.rotationStartYDegrees;
    before.vulkan3DRollDegrees = settings.rotationStartZDegrees;

    TimelineClip::TitleKeyframe arrived = base;
    arrived.frame = inEnd;
    arrived.translationX = kDefaultLowerThirdX;
    arrived.opacity = 1.0;
    arrived.vulkan3DPitchDegrees = 0.0;
    arrived.vulkan3DYawDegrees = 0.0;
    arrived.vulkan3DRollDegrees = 0.0;

    TimelineClip::TitleKeyframe hold = arrived;
    hold.frame = holdEnd;

    TimelineClip::TitleKeyframe after = arrived;
    after.frame = outEnd;
    after.opacity = 0.0;

    switch (settings.style) {
    case SpeakerTitleFlyInStyle::SlideFromRight:
        before.translationX = kOffscreenX;
        before.translationY = arrived.translationY;
        after.translationX = -kOffscreenX;
        after.translationY = arrived.translationY;
        break;
    case SpeakerTitleFlyInStyle::RiseFromBottom:
        before.translationX = arrived.translationX;
        before.translationY = arrived.translationY + kVerticalFlyOffset;
        after.translationX = arrived.translationX;
        after.translationY = arrived.translationY + kVerticalFlyOffset * 0.65;
        break;
    case SpeakerTitleFlyInStyle::DropFromTop:
        before.translationX = arrived.translationX;
        before.translationY = arrived.translationY - kVerticalFlyOffset;
        after.translationX = arrived.translationX;
        after.translationY = arrived.translationY + kVerticalFlyOffset * 0.65;
        break;
    case SpeakerTitleFlyInStyle::SlideFromLeft:
    default:
        before.translationX = -kOffscreenX;
        before.translationY = arrived.translationY;
        after.translationX = kOffscreenX;
        after.translationY = arrived.translationY;
        break;
    }

    clip.titleKeyframes = {before, arrived, hold, after};
    return true;
#endif
}

GeneratedClipPlacementResult replaceGeneratedClipsForSource(
    QVector<TimelineClip>& timelineClips,
    QVector<TimelineTrack>& timelineTracks,
    const QString& sourceClipId,
    ClipRole generatedRole,
    QVector<TimelineClip> generatedClips,
    const QString& trackBaseName)
{
    GeneratedClipPlacementResult result;
    const QString sourceId = sourceClipId.trimmed();
    const QString baseName = trackBaseName.trimmed().isEmpty()
                                 ? QStringLiteral("Generated")
                                 : trackBaseName.trimmed();
    int sourceTrackIndex = -1;
    for (const TimelineClip& clip : std::as_const(timelineClips)) {
        if (clip.id.trimmed() == sourceId) {
            sourceTrackIndex = clip.trackIndex;
            break;
        }
    }

    if (generatedRole == ClipRole::Beat) {
        constexpr auto kSharedTrackName = "Generated Audio";
        QSet<int> previousBeatTracks;
        int targetTrack = -1;
        int preservedZLevel = TimelineClip::kAutomaticZLevel;
        bool preservedZLevelUserSet = false;
        bool hasPreservedZLevel = false;
        for (const TimelineClip& clip : std::as_const(timelineClips)) {
            if (clip.clipRole != ClipRole::Beat) {
                continue;
            }
            if (clip.trackIndex >= 0 && clip.trackIndex < timelineTracks.size()) {
                previousBeatTracks.insert(clip.trackIndex);
            }
            if (clip.linkedSourceClipId.trimmed() == sourceId &&
                clip.zLevelUserSet && !hasPreservedZLevel) {
                preservedZLevel = clip.zLevel;
                preservedZLevelUserSet = true;
                hasPreservedZLevel = true;
            }
        }
        QList<int> beatTrackCandidates = previousBeatTracks.values();
        std::sort(beatTrackCandidates.begin(), beatTrackCandidates.end());
        for (const int trackIndex : std::as_const(beatTrackCandidates)) {
            const bool containsOnlyBeats = std::all_of(
                timelineClips.cbegin(), timelineClips.cend(),
                [trackIndex](const TimelineClip& clip) {
                    return clip.trackIndex != trackIndex ||
                        clip.clipRole == ClipRole::Beat;
                });
            if (containsOnlyBeats) {
                targetTrack = trackIndex;
                break;
            }
        }
        if (targetTrack < 0) {
            for (int i = 0; i < timelineTracks.size(); ++i) {
                const bool containsOnlyBeats = std::all_of(
                    timelineClips.cbegin(), timelineClips.cend(),
                    [i](const TimelineClip& clip) {
                        return clip.trackIndex != i ||
                            clip.clipRole == ClipRole::Beat;
                    });
                if (timelineTracks.at(i).name == QString::fromLatin1(kSharedTrackName) &&
                    containsOnlyBeats) {
                    targetTrack = i;
                    break;
                }
            }
        }
        if (targetTrack < 0 && !generatedClips.isEmpty()) {
            targetTrack = appendGeneratedTrack(
                timelineTracks, QString::fromLatin1(kSharedTrackName));
        }

        for (int i = timelineClips.size() - 1; i >= 0; --i) {
            if (timelineClips.at(i).clipRole == ClipRole::Beat &&
                timelineClips.at(i).linkedSourceClipId.trimmed() == sourceId) {
                timelineClips.removeAt(i);
                ++result.removedCount;
            }
        }
        for (TimelineClip clip : generatedClips) {
            if (clip.id.trimmed().isEmpty() || clipIdExists(timelineClips, clip.id)) {
                clip.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            }
            clip.clipRole = ClipRole::Beat;
            clip.linkedSourceClipId = sourceId;
            clip.syncLockedToSource = true;
            clip.locked = true;
            clip.trackIndex = targetTrack;
            clip.audioSpeechFilterAware = false;
            clip.fadeSamples = 0;
            if (hasPreservedZLevel) {
                clip.zLevel = preservedZLevel;
                clip.zLevelUserSet = preservedZLevelUserSet;
            }
            clip.durationFrames = qMax<int64_t>(1, clip.durationFrames);
            timelineClips.push_back(clip);
            if (result.firstInsertedClipId.isEmpty()) {
                result.firstInsertedClipId = clip.id;
            }
            ++result.insertedCount;
        }

        if (targetTrack >= 0) {
            for (TimelineClip& clip : timelineClips) {
                if (clip.clipRole == ClipRole::Beat && clip.trackIndex != targetTrack) {
                    clip.trackIndex = targetTrack;
                    result.changed = true;
                }
            }
            QList<int> removableTracks = previousBeatTracks.values();
            std::sort(removableTracks.begin(), removableTracks.end(), std::greater<int>());
            for (const int trackIndex : std::as_const(removableTracks)) {
                if (trackIndex == targetTrack || trackIndex < 0 ||
                    trackIndex >= timelineTracks.size()) {
                    continue;
                }
                const bool occupied = std::any_of(
                    timelineClips.cbegin(), timelineClips.cend(),
                    [trackIndex](const TimelineClip& clip) {
                        return clip.trackIndex == trackIndex;
                    });
                if (occupied) {
                    continue;
                }
                timelineTracks.removeAt(trackIndex);
                for (TimelineClip& clip : timelineClips) {
                    if (clip.trackIndex > trackIndex) {
                        --clip.trackIndex;
                    }
                }
                if (targetTrack > trackIndex) {
                    --targetTrack;
                }
                result.changed = true;
            }
            TimelineTrack& track = timelineTracks[targetTrack];
            track.name = QString::fromLatin1(kSharedTrackName);
            track.generatedChildTrack = true;
            track.parentClipId.clear();
            track.childClipId.clear();
            track.height = qBound(28, track.height, 56);
            track.audioEnabled = true;
            track.audioWaveformVisible = true;
        }
        result.changed = result.changed || result.removedCount > 0 ||
            result.insertedCount > 0;
        return result;
    }

    QSet<int> previousChildTracks;
    int preservedZLevel = TimelineClip::kAutomaticZLevel;
    bool preservedZLevelUserSet = false;
    bool hasPreservedZLevel = false;

    for (const TimelineClip& clip : std::as_const(timelineClips)) {
        if (clip.clipRole == generatedRole &&
            clip.linkedSourceClipId.trimmed() == sourceId) {
            previousChildTracks.insert(clip.trackIndex);
            if (clip.zLevelUserSet && !hasPreservedZLevel) {
                preservedZLevel = clip.zLevel;
                preservedZLevelUserSet = clip.zLevelUserSet;
                hasPreservedZLevel = true;
            }
        }
    }
    QList<int> reusableChildTracks;
    for (const int trackIndex : std::as_const(previousChildTracks)) {
        const bool sharedGeneratedLane =
            trackIndex >= 0 &&
            trackIndex < timelineTracks.size() &&
            timelineTracks.at(trackIndex)
                .generatedChildTrack;
        const bool dedicated =
            trackIndex >= 0 &&
            trackIndex < timelineTracks.size() &&
            trackIndex != sourceTrackIndex &&
            std::none_of(
                timelineClips.cbegin(), timelineClips.cend(),
                [&](const TimelineClip& clip) {
                    if (clip.trackIndex != trackIndex ||
                        (clip.clipRole == generatedRole &&
                         clip.linkedSourceClipId.trimmed() ==
                             sourceId)) {
                        return false;
                    }
                    return !sharedGeneratedLane ||
                        clip.clipRole != generatedRole;
                });
        if (dedicated) {
            reusableChildTracks.push_back(trackIndex);
        }
    }
    std::sort(reusableChildTracks.begin(),
              reusableChildTracks.end());
    for (int i = timelineClips.size() - 1; i >= 0; --i) {
        if (timelineClips.at(i).clipRole == generatedRole &&
            timelineClips.at(i).linkedSourceClipId.trimmed() == sourceId) {
            timelineClips.removeAt(i);
            ++result.removedCount;
        }
    }
    const int generatedForegroundZLevel =
        generatedRole == ClipRole::SpeakerTitle
            ? automaticSpeakerTitleForegroundZLevel(
                  timelineClips, sourceId)
            : TimelineClip::kAutomaticZLevel;

    int targetTrack =
        generatedClips.isEmpty() ||
            reusableChildTracks.isEmpty()
        ? -1
        : reusableChildTracks.constFirst();
    if (!generatedClips.isEmpty() && targetTrack < 0) {
        targetTrack = appendGeneratedTrack(
            timelineTracks, baseName);
    }
    for (TimelineClip clip : generatedClips) {
        if (clip.id.trimmed().isEmpty() || clipIdExists(timelineClips, clip.id)) {
            clip.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        }
        clip.clipRole = generatedRole;
        clip.linkedSourceClipId = sourceId;
        clip.syncLockedToSource = true;
        clip.locked = true;
        clip.trackIndex = targetTrack;
        if (hasPreservedZLevel) {
            clip.zLevel = preservedZLevel;
            clip.zLevelUserSet = preservedZLevelUserSet;
        } else if (generatedForegroundZLevel != TimelineClip::kAutomaticZLevel) {
            clip.zLevel = generatedForegroundZLevel;
            clip.zLevelUserSet = false;
        }
        if (clip.durationFrames <= 0) {
            clip.durationFrames = 1;
        }
        timelineClips.push_back(clip);
        if (result.firstInsertedClipId.isEmpty()) {
            result.firstInsertedClipId = clip.id;
        }
        ++result.insertedCount;
    }

    if (targetTrack >= 0 && targetTrack < timelineTracks.size() &&
        result.insertedCount > 0) {
        TimelineTrack& track = timelineTracks[targetTrack];
        const bool carriesAudio = generatedTrackCarriesAudio(generatedRole);
        track.generatedChildTrack = true;
        track.parentClipId = sourceId;
        track.childClipId = result.firstInsertedClipId;
        track.name = QStringLiteral("↳ %1").arg(baseName);
        track.height = qBound(28, track.height, 56);
        track.audioEnabled = carriesAudio;
        track.audioWaveformVisible = carriesAudio;
    }

    // Collapse compatibility lanes that used to distribute overlapping
    // introductions across multiple ordinary tracks.
    for (int reusableIndex = reusableChildTracks.size() - 1;
         reusableIndex >= 0; --reusableIndex) {
        const int trackIndex =
            reusableChildTracks.at(reusableIndex);
        if (trackIndex == targetTrack) {
            continue;
        }
        const bool occupied = std::any_of(
            timelineClips.cbegin(), timelineClips.cend(),
            [trackIndex](const TimelineClip& clip) {
                return clip.trackIndex == trackIndex;
            });
        if (occupied || trackIndex < 0 ||
            trackIndex >= timelineTracks.size()) {
            continue;
        }
        timelineTracks.removeAt(trackIndex);
        for (TimelineClip& clip : timelineClips) {
            if (clip.trackIndex > trackIndex) {
                --clip.trackIndex;
            }
        }
        if (targetTrack > trackIndex) {
            --targetTrack;
        }
    }

    result.changed = result.removedCount > 0 || result.insertedCount > 0;
    return result;
}
