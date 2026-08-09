#include <QtTest/QtTest>

#include "../editor_shared_keyframes.h"
#include "../editor_shared_effects.h"
#include "../editor_shared_media.h"
#include "../editor_shared_render_sync.h"
#include "../export_timing.h"
#include "../timeline_fps.h"

#include <QFile>
#include <QRegularExpression>
#include <cmath>

namespace {

QVector<qreal> outputTimelinePositions(int64_t startFrame, int64_t endFrame, qreal outputFps)
{
    const int64_t outputFrameCount =
        jcut::export_timing::outputFrameCountForTimelineRange(startFrame, endFrame, outputFps, 1.0);

    QVector<qreal> positions;
    positions.reserve(static_cast<int>(outputFrameCount));
    for (int64_t outputFrame = 0; outputFrame < outputFrameCount; ++outputFrame) {
        const jcut::export_timing::ExportFrameTiming timing =
            jcut::export_timing::frameTimingForOutputFrame(
                outputFrame,
                startFrame,
                endFrame,
                outputFps,
                1.0);
        positions.push_back(static_cast<qreal>(timing.timelineFramePosition));
    }
    return positions;
}

TimelineClip makeMappedClip(qreal sourceFps)
{
    TimelineClip clip;
    clip.id = QStringLiteral("clip-render-contract");
    clip.mediaType = ClipMediaType::Video;
    clip.startFrame = 0;
    clip.durationFrames = 30;
    clip.sourceInFrame = 0;
    clip.sourceDurationFrames = 60;
    clip.sourceFps = sourceFps;
    clip.playbackRate = 1.0;
    return clip;
}

} // namespace

class TestRealtimeRenderContract : public QObject {
    Q_OBJECT

private slots:
    void outputFpsSamplingProducesFractionalTimelinePositions();
    void integralDurationDoesNotGainFrameFromFloatingPointNoise();
    void exportFrameTimingNamesOutputTimeAndTimelineDomains();
    void fractionalSourceMappingDoesNotDuplicateThirtyFpsFrames();
    void renderTransformsInterpolateAtOutputFpsPositions();
    void perspectiveLinearTransformInterpolationUsesScaleAsDepth();
    void powerLawTransformInterpolationUsesNonlinearSpeed();
    void transform3DWarpFieldsInterpolateForAllVisualClips();
    void childTransformLockUsesSourceTransformWhenEnabled();
    void maskMatteMappingAlwaysUsesParentClockAndMarkers();
    void maskMatteVisualEffectsUseParentClockAndMarkerIdentity();
    void childMaskMatteOwnsIndependentKeyframedGrade();
    void hiddenParentStillProvidesMediaForVisibleMaskMatte();
    void exportLoopPassesFractionalPositionToRenderer();
};

void TestRealtimeRenderContract::outputFpsSamplingProducesFractionalTimelinePositions()
{
    const QVector<qreal> positions = outputTimelinePositions(0, 29, 60.0);

    QCOMPARE(positions.size(), 60);
    QCOMPARE(positions.constFirst(), 0.0);
    QVERIFY2(std::abs(positions.at(1) - 0.5) < 0.000001,
             "60 fps output must sample between 30 fps edit frames");
    QVERIFY2(std::abs(positions.at(2) - 1.0) < 0.000001,
             "output PTS mapping must advance by output-frame duration");
    QCOMPARE(positions.constLast(), 29.0);
}

void TestRealtimeRenderContract::
    integralDurationDoesNotGainFrameFromFloatingPointNoise()
{
    QCOMPARE(
        jcut::export_timing::outputFrameCountForTimelineRange(
            0, 30, 30.0, 1.0),
        std::int64_t(31));
    QCOMPARE(
        jcut::export_timing::outputFrameCountForTimelineRange(
            31, 61, 30.0, 1.0),
        std::int64_t(31));
}

void TestRealtimeRenderContract::exportFrameTimingNamesOutputTimeAndTimelineDomains()
{
    const std::int64_t outputFrameCount =
        jcut::export_timing::outputFrameCountForTimelineRange(100, 129, 60.0, 0.5);
    QCOMPARE(outputFrameCount, std::int64_t(120));

    const jcut::export_timing::ExportFrameTiming timing =
        jcut::export_timing::frameTimingForOutputFrame(3, 100, 129, 60.0, 0.5);

    QCOMPARE(timing.outputFrame, std::int64_t(3));
    QVERIFY2(std::abs(timing.outputTimeSeconds - 0.05) < 0.000001,
             "export timing must start from explicit output PTS seconds");
    QVERIFY2(std::abs(timing.timelineFramePosition - 100.75) < 0.000001,
             "export output time must project through timeline fps and playback speed");
    QCOMPARE(timing.timelineFrame, std::int64_t(100));

    const jcut::export_timing::ExportFrameTiming clamped =
        jcut::export_timing::frameTimingForOutputFrame(999, 100, 129, 60.0, 1.0);
    QCOMPARE(clamped.timelineFramePosition, 129.0);
    QCOMPARE(clamped.timelineFrame, std::int64_t(129));
}

void TestRealtimeRenderContract::fractionalSourceMappingDoesNotDuplicateThirtyFpsFrames()
{
    const TimelineClip clip = makeMappedClip(60.0);
    const QVector<qreal> positions = outputTimelinePositions(0, 29, 60.0);

    QVector<qreal> sourcePositions;
    sourcePositions.reserve(positions.size());
    for (const qreal timelinePosition : positions) {
        sourcePositions.push_back(
            sourceFramePositionForClipAtTimelinePosition(clip, timelinePosition, {}));
    }

    QVERIFY2(std::abs(sourcePositions.at(0) - 0.0) < 0.000001,
             "first output frame should map to first source frame");
    QVERIFY2(std::abs(sourcePositions.at(1) - 1.0) < 0.000001,
             "second 60 fps output frame should map to the next 60 fps source frame");
    QVERIFY2(std::abs(sourcePositions.at(2) - 2.0) < 0.000001,
             "source mapping must not duplicate every other source frame at 60 fps");

    for (int i = 1; i < sourcePositions.size(); ++i) {
        QVERIFY2(sourcePositions.at(i) >= sourcePositions.at(i - 1),
                 "source positions must be monotonic during real-time render sampling");
        QVERIFY2(std::abs((sourcePositions.at(i) - sourcePositions.at(i - 1)) - 1.0) < 0.000001 ||
                     i == sourcePositions.size() - 1,
                 "60 fps output from 60 fps media should advance one source frame per output PTS");
    }
}

void TestRealtimeRenderContract::renderTransformsInterpolateAtOutputFpsPositions()
{
    TimelineClip clip = makeMappedClip(30.0);
    clip.baseTranslationX = 0.0;
    clip.baseTranslationY = 0.0;
    clip.transformKeyframes = QVector<TimelineClip::TransformKeyframe>{
        TimelineClip::TransformKeyframe{0, QString(), 0.0, 0.0, 0.0, 1.0, 1.0, true},
        TimelineClip::TransformKeyframe{1, QString(), 10.0, 20.0, 0.0, 1.0, 1.0, true},
    };

    const TimelineClip::TransformKeyframe atHalfFrame =
        evaluateClipRenderTransformAtPosition(clip, 0.5, QSize(1920, 1080));

    QVERIFY2(std::abs(atHalfFrame.translationX - 5.0) < 0.000001,
             "render transforms must evaluate at fractional output-frame positions");
    QVERIFY2(std::abs(atHalfFrame.translationY - 10.0) < 0.000001,
             "fractional render transform evaluation prevents visible half-frame stepping");
}

void TestRealtimeRenderContract::perspectiveLinearTransformInterpolationUsesScaleAsDepth()
{
    TimelineClip clip = makeMappedClip(30.0);
    TimelineClip::TransformKeyframe start;
    start.frame = 0;
    start.translationX = 0.0;
    start.translationY = 0.0;
    start.scaleX = 1.0;
    start.scaleY = 1.0;
    start.linearInterpolation = true;
    start.interpolationMode = QStringLiteral("linear");
    TimelineClip::TransformKeyframe end = start;
    end.frame = 10;
    end.translationX = 100.0;
    end.translationY = 50.0;
    end.scaleX = 4.0;
    end.scaleY = 4.0;
    end.interpolationMode = QStringLiteral("perspective_linear");
    clip.transformKeyframes = {start, end};

    const TimelineClip::TransformKeyframe midpoint =
        evaluateClipRenderTransformAtPosition(clip, 5.0, QSize(1920, 1080));

    QVERIFY2(std::abs(midpoint.scaleX - 1.6) < 0.000001,
             "perspective-linear scale should interpolate reciprocal depth, not raw scale");
    QVERIFY2(std::abs(midpoint.translationX - 20.0) < 0.000001,
             "perspective-linear X should interpolate in depth/world space before projection");
    QVERIFY2(std::abs(midpoint.translationY - 10.0) < 0.000001,
             "perspective-linear Y should interpolate in depth/world space before projection");
    QCOMPARE(midpoint.interpolationMode, QStringLiteral("perspective_linear"));
}

void TestRealtimeRenderContract::powerLawTransformInterpolationUsesNonlinearSpeed()
{
    TimelineClip clip = makeMappedClip(30.0);
    TimelineClip::TransformKeyframe start;
    start.frame = 0;
    start.translationX = 0.0;
    start.translationY = 0.0;
    start.rotation = 0.0;
    start.scaleX = 1.0;
    start.scaleY = 1.0;
    start.linearInterpolation = true;
    start.interpolationMode = QStringLiteral("linear");
    TimelineClip::TransformKeyframe end = start;
    end.frame = 10;
    end.translationX = 100.0;
    end.translationY = 50.0;
    end.rotation = 90.0;
    end.scaleX = 3.0;
    end.scaleY = 5.0;
    end.interpolationMode = QStringLiteral("power_law");
    clip.transformKeyframes = {start, end};

    const TimelineClip::TransformKeyframe quarter =
        evaluateClipRenderTransformAtPosition(clip, 2.5, QSize(1920, 1080));
    const TimelineClip::TransformKeyframe midpoint =
        evaluateClipRenderTransformAtPosition(clip, 5.0, QSize(1920, 1080));

    QVERIFY2(std::abs(quarter.translationX - 12.5) < 0.000001,
             "power-law transform interpolation should ease slower than linear at the first quarter");
    QVERIFY2(std::abs(quarter.translationY - 6.25) < 0.000001,
             "power-law transform interpolation should apply to Y translation");
    QVERIFY2(std::abs(quarter.rotation - 11.25) < 0.000001,
             "power-law transform interpolation should apply to rotation");
    QVERIFY2(std::abs(quarter.scaleX - 1.25) < 0.000001,
             "power-law transform interpolation should apply to scale");
    QVERIFY2(std::abs(midpoint.translationX - 50.0) < 0.000001,
             "power-law transform interpolation should preserve the midpoint");
    QCOMPARE(quarter.interpolationMode, QStringLiteral("power_law"));
}

void TestRealtimeRenderContract::transform3DWarpFieldsInterpolateForAllVisualClips()
{
    TimelineClip clip = makeMappedClip(30.0);
    TimelineClip::TransformKeyframe start;
    start.frame = 0;
    start.scale3D = 1.0;
    TimelineClip::TransformKeyframe end = start;
    end.frame = 10;
    end.rotationX = 40.0;
    end.rotationY = -20.0;
    end.rotationZ = 10.0;
    end.depth = 0.5;
    end.scale3D = 1.5;
    end.warpX = 0.4;
    end.warpY = -0.2;
    end.warpPerspective = 0.3;
    end.linearInterpolation = true;
    end.interpolationMode = QStringLiteral("linear");
    clip.transformKeyframes = {start, end};

    const TimelineClip::TransformKeyframe midpoint =
        evaluateClipRenderTransformAtPosition(clip, 5.0, QSize(1920, 1080));

    QCOMPARE(midpoint.rotationX, 20.0);
    QCOMPARE(midpoint.rotationY, -10.0);
    QCOMPARE(midpoint.rotationZ, 5.0);
    QCOMPARE(midpoint.depth, 0.25);
    QCOMPARE(midpoint.scale3D, 1.25);
    QCOMPARE(midpoint.warpX, 0.2);
    QCOMPARE(midpoint.warpY, -0.1);
    QCOMPARE(midpoint.warpPerspective, 0.15);
}

void TestRealtimeRenderContract::childTransformLockUsesSourceTransformWhenEnabled()
{
    TimelineClip source = makeMappedClip(30.0);
    source.id = QStringLiteral("source");
    source.baseTranslationX = 100.0;
    source.baseTranslationY = 25.0;
    source.baseRotation = 7.5;
    source.baseScaleX = 1.5;
    source.baseScaleY = 1.25;

    TimelineClip child = makeMappedClip(30.0);
    child.id = QStringLiteral("child");
    child.linkedSourceClipId = source.id;
    child.baseTranslationX = -200.0;
    child.baseTranslationY = -75.0;
    child.baseRotation = -12.0;
    child.baseScaleX = 0.5;
    child.baseScaleY = 0.5;

    const QVector<TimelineClip> clips{source, child};
    const TimelineClip::TransformKeyframe unlocked =
        evaluateClipRenderTransformWithSourceLockAtPosition(
            child, clips, 10.0, {}, QSize(1920, 1080));
    QCOMPARE(unlocked.translationX, child.baseTranslationX);
    QCOMPARE(unlocked.translationY, child.baseTranslationY);

    child.sourceTransformLocked = true;
    const QVector<TimelineClip> lockedClips{source, child};
    const TimelineClip::TransformKeyframe locked =
        evaluateClipRenderTransformWithSourceLockAtPosition(
            child, lockedClips, 10.0, {}, QSize(1920, 1080));
    QCOMPARE(locked.translationX, source.baseTranslationX);
    QCOMPARE(locked.translationY, source.baseTranslationY);
    QCOMPARE(locked.rotation, source.baseRotation);
    QCOMPARE(locked.scaleX, source.baseScaleX);
    QCOMPARE(locked.scaleY, source.baseScaleY);
}

void TestRealtimeRenderContract::maskMatteMappingAlwaysUsesParentClockAndMarkers()
{
    TimelineClip source = makeMappedClip(24.0);
    source.id = QStringLiteral("mapping-parent");
    source.startFrame = 100;
    source.durationFrames = 60;
    source.sourceInFrame = 24;
    source.sourceDurationFrames = 240;
    source.baseTranslationX = 120.0;

    TimelineClip matte = makeMappedClip(60.0);
    matte.id = QStringLiteral("mapping-matte");
    matte.clipRole = ClipRole::MaskMatte;
    matte.linkedSourceClipId = source.id;
    // Deliberately model stale legacy caches and lock flags. Role + parent ID
    // still define a strict Mask Matte follower at render time.
    matte.startFrame = 0;
    matte.sourceInFrame = 0;
    matte.sourceTransformLocked = false;
    matte.syncLockedToSource = false;
    matte.baseTranslationX = -300.0;

    RenderSyncMarker marker;
    marker.clipId = source.id;
    marker.frame = 105;
    marker.action = RenderSyncAction::SkipFrame;
    marker.count = 2;
    const QVector<TimelineClip> clips{source, matte};
    const QVector<RenderSyncMarker> markers{marker};
    const RenderFrameClock clock = renderFrameClockForTimelinePosition(106.0);

    const ClipFrameMapping parentMapping =
        clipFrameMappingForClock(source, clock, markers);
    const ClipFrameMapping matteMapping =
        clipFrameMappingForClock(matte, clips, clock, markers);
    QCOMPARE(matteMapping.sourceSample, parentMapping.sourceSample);
    QCOMPARE(matteMapping.sourceFrame, parentMapping.sourceFrame);
    QCOMPARE(matteMapping.transcriptFrame, parentMapping.transcriptFrame);
    QCOMPARE(&resolvedClipTimingSource(matte, clips), &clips.constFirst());

    const TimelineClip::TransformKeyframe matteTransform =
        evaluateClipRenderTransformWithSourceLockAtPosition(
            clips.constLast(), clips, 106.0, markers, QSize(1920, 1080));
    QCOMPARE(matteTransform.translationX, source.baseTranslationX);
}

void TestRealtimeRenderContract::childMaskMatteOwnsIndependentKeyframedGrade()
{
    TimelineClip source = makeMappedClip(30.0);
    source.id = QStringLiteral("source");
    source.gradingKeyframes = {
        TimelineClip::GradingKeyframe{0, 0.1, 1.0, 1.0},
    };

    TimelineClip matte = source;
    matte.id = QStringLiteral("source-mask-matte");
    matte.clipRole = ClipRole::MaskMatte;
    matte.linkedSourceClipId = source.id;
    matte.gradingKeyframes = {
        TimelineClip::GradingKeyframe{0, 0.0, 1.0, 1.0},
        TimelineClip::GradingKeyframe{10, 0.8, 1.4, 0.6},
    };

    const TimelineClip::GradingKeyframe sourceGrade =
        evaluateEffectiveClipGradingAtPosition(source, {}, 5.0);
    const TimelineClip::GradingKeyframe matteGrade =
        evaluateEffectiveClipGradingAtPosition(matte, {}, 5.0);

    QVERIFY(std::abs(sourceGrade.brightness - 0.1) < 0.000001);
    QVERIFY2(std::abs(matteGrade.brightness - 0.4) < 0.000001,
             "virtual matte brightness must interpolate on the matte's own grading timeline");
    QVERIFY2(std::abs(matteGrade.contrast - 1.2) < 0.000001,
             "virtual matte contrast must not fall back to the linked source grade");
    QVERIFY2(std::abs(matteGrade.saturation - 0.8) < 0.000001,
             "virtual matte saturation must not fall back to the linked source grade");
    QVERIFY2(std::abs(sourceGrade.brightness - matteGrade.brightness) > 0.1,
             "grading the virtual matte must leave the linked source grade independent");
    QVERIFY2(matte.clipRole != ClipRole::Media,
             "virtual matte grading must not participate in file-based parent speaker overrides");
}

void TestRealtimeRenderContract::maskMatteVisualEffectsUseParentClockAndMarkerIdentity()
{
    TimelineClip source = makeMappedClip(30.0);
    source.id = QStringLiteral("effect-parent");
    source.startFrame = 100;
    source.durationFrames = 60;
    source.effectSkipAwareTiming = false;

    TimelineClip matte = makeMappedClip(60.0);
    matte.id = QStringLiteral("effect-child");
    matte.clipRole = ClipRole::MaskMatte;
    matte.linkedSourceClipId = source.id;
    matte.syncLockedToSource = false;
    matte.startFrame = 0;
    matte.durationFrames = 10;
    matte.effectPreset = ClipEffectPreset::SourceTile;
    matte.effectSkipAwareTiming = true;
    matte.gradingKeyframes = {
        TimelineClip::GradingKeyframe{0, 0.0, 1.0, 1.0},
        TimelineClip::GradingKeyframe{20, 1.0, 1.0, 1.0},
    };

    RenderSyncMarker marker;
    marker.clipId = source.id;
    marker.frame = 105;
    marker.action = RenderSyncAction::SkipFrame;
    marker.count = 2;
    const QVector<TimelineClip> clips{source, matte};
    const TimelineClip timedMatte =
        clipWithResolvedTimingOwner(clips.constLast(), clips);

    QCOMPARE(timedMatte.id, source.id);
    QCOMPARE(timedMatte.startFrame, source.startFrame);
    QCOMPARE(timedMatte.durationFrames, source.durationFrames);
    QCOMPARE(timedMatte.effectPreset, matte.effectPreset);
    QVERIFY(timedMatte.effectSkipAwareTiming);
    QCOMPARE(timedMatte.gradingKeyframes.size(), matte.gradingKeyframes.size());
    QCOMPARE(timedMatte.gradingKeyframes.constLast().brightness,
             matte.gradingKeyframes.constLast().brightness);

    const EffectiveVisualEffects effects = evaluateEffectiveVisualEffectsAtPosition(
        timedMatte, {}, 106.0, {marker}, {});
    QVERIFY2(std::abs(effects.grading.brightness - 0.4) < 0.000001,
             "the child grade must use its own keyframes at the parent marker-adjusted local frame");
}

void TestRealtimeRenderContract::hiddenParentStillProvidesMediaForVisibleMaskMatte()
{
    TimelineClip source = makeMappedClip(30.0);
    source.id = QStringLiteral("hidden-parent");
    source.videoEnabled = false;

    TimelineClip matte = source;
    matte.id = QStringLiteral("visible-mask-child");
    matte.clipRole = ClipRole::MaskMatte;
    matte.linkedSourceClipId = source.id;
    matte.videoEnabled = true;
    matte.maskEnabled = true;

    const QVector<TimelineClip> clips{source, matte};
    QVERIFY(!clipVisualPlaybackEnabled(source, {}));
    QVERIFY(clipVisualPlaybackEnabled(matte, {}));
    QVERIFY2(clipProvidesMediaForVisibleMaskMatte(source, clips, {}),
             "a hidden parent must remain a decode provider for its visible child mask clip");
    QVERIFY2(clipContributesVisualMedia(source, clips, {}),
             "shared render policy must retain a hidden source for its visible mask matte");

    TimelineClip synth = matte;
    synth.id = QStringLiteral("visible-effect-child");
    synth.clipRole = ClipRole::EffectSynth;
    QVERIFY(clipIsChildOf(synth, source));
    QVERIFY(clipChildPlaybackEnabled(synth, {}));
    QVERIFY2(clipHasVisibleChild(source, {source, synth}, {}),
             "decode ownership must consider every visible child role");
    QVERIFY(clipContributesVisualMedia(source, {source, synth}, {}));
    ClipParentChildIndex relationships;
    relationships.rebuild({source, synth}, 42);
    QCOMPARE(relationships.timelineRevision(), quint64(42));
    QVERIFY(relationships.hasVisibleChild(source, {source, synth}, {}));
    QVERIFY(clipContributesVisualMedia(source, {source, synth}, {}, &relationships));

    matte.maskEnabled = false;
    QVERIFY2(!clipProvidesMediaForVisibleMaskMatte(source, {source, matte}, {}),
             "a disabled child mask must not keep its parent active as a media provider");
    QVERIFY(!clipContributesVisualMedia(source, {source, matte}, {}));

    matte.maskEnabled = true;
    matte.videoEnabled = false;
    QVERIFY2(!clipProvidesMediaForVisibleMaskMatte(source, {source, matte}, {}),
             "a hidden child mask must not keep its parent active as a media provider");
    QVERIFY(!clipContributesVisualMedia(source, {source, matte}, {}));

    matte.videoEnabled = true;
    matte.trackIndex = 0;
    TimelineTrack hiddenChildTrack;
    hiddenChildTrack.visualMode = TrackVisualMode::Hidden;
    QVERIFY2(!clipProvidesMediaForVisibleMaskMatte(
                 source, {source, matte}, {hiddenChildTrack}),
             "a hidden Mask Matte track must not keep its parent active or composite");
    QVERIFY(!clipContributesVisualMedia(
        source, {source, matte}, {hiddenChildTrack}));
}

void TestRealtimeRenderContract::exportLoopPassesFractionalPositionToRenderer()
{
    QFile file(QStringLiteral(JCUT_SOURCE_DIR) + QStringLiteral("/render_export.cpp"));
    QVERIFY2(file.open(QIODevice::ReadOnly), "render_export.cpp must be readable");
    const QString source = QString::fromUtf8(file.readAll());

    QVERIFY2(source.contains(QStringLiteral("const qreal timelineFramePosition")),
             "export must derive a fractional timeline position from output PTS");
    QVERIFY2(source.contains(QStringLiteral("frameTimingForOutputFrame")),
             "export must use the shared output-time timing helper");
    QVERIFY2(source.contains(QStringLiteral("exportFrameTiming.timelineFramePosition")),
             "export must pass the helper's explicit fractional timeline position through to rendering");
    QVERIFY2(source.contains(QStringLiteral(
                 "playbackTimelineFrameClocks(timelineFramePosition")) &&
                 source.contains(QStringLiteral(
                     "activeRenderer->renderFrameToOutput(request,")) &&
                 source.contains(QStringLiteral(
                     "frameClocks.visualTimelineFrame")),
             "Vulkan export must derive the renderer's visual clock from the "
             "fractional timeline position, not the floored edit frame");
    QVERIFY2(!source.contains(QStringLiteral("renderTimelineFrameToOutput(request,")),
             "export must not contain the removed CPU render fallback path");
    QVERIFY2(!source.contains(QStringLiteral("renderTranscriptOverlay(")),
             "Vulkan export must not run a post-render CPU transcript overlay pass");
    QVERIFY2(!source.contains(QStringLiteral("!hasTranscriptOverlay")),
             "Transcript overlays must not disable direct Vulkan handoff or GPU color conversion");

    QFile vulkanFile(QStringLiteral(JCUT_SOURCE_DIR) + QStringLiteral("/offscreen_vulkan_renderer_backend.cpp"));
    QVERIFY2(vulkanFile.open(QIODevice::ReadOnly),
             "offscreen_vulkan_renderer_backend.cpp must be readable");
    const QString vulkanSource = QString::fromUtf8(vulkanFile.readAll());
    QFile sharedRenderFile(
        QStringLiteral(JCUT_SOURCE_DIR) +
        QStringLiteral("/render_vulkan_shared.cpp"));
    QVERIFY2(sharedRenderFile.open(QIODevice::ReadOnly),
             "render_vulkan_shared.cpp must be readable");
    const QString sharedRenderSource =
        QString::fromUtf8(sharedRenderFile.readAll());
    QFile compositionFile(
        QStringLiteral(JCUT_SOURCE_DIR) +
        QStringLiteral("/offscreen_vulkan_renderer_composition.h"));
    QVERIFY2(compositionFile.open(QIODevice::ReadOnly),
             "offscreen_vulkan_renderer_composition.h must be readable");
    const QString compositionSource =
        QString::fromUtf8(compositionFile.readAll());
    QFile maskPreprocessorFile(
        QStringLiteral(JCUT_SOURCE_DIR) +
        QStringLiteral("/vulkan_mask_preprocessor.cpp"));
    QVERIFY2(maskPreprocessorFile.open(QIODevice::ReadOnly),
             "vulkan_mask_preprocessor.cpp must be readable");
    const QString maskPreprocessorSource =
        QString::fromUtf8(maskPreprocessorFile.readAll());
    QFile vulkanResourcesFile(
        QStringLiteral(JCUT_SOURCE_DIR) +
        QStringLiteral("/vulkan_resources.cpp"));
    QVERIFY2(vulkanResourcesFile.open(QIODevice::ReadOnly),
             "vulkan_resources.cpp must be readable");
    const QString vulkanResourcesSource =
        QString::fromUtf8(vulkanResourcesFile.readAll());
    QVERIFY2(vulkanSource.contains(QStringLiteral(
                 "if (!frameContext.externalVulkanOutput)")) &&
                 vulkanSource.contains(QStringLiteral(
                     "lastRenderedVulkanFrame(&output->vulkanFrame")),
             "Vulkan export must make canonical external Vulkan output mode explicit");
    QVERIFY2(vulkanSource.contains(QStringLiteral("textInputs.title3D.push_back(title)")) &&
                 !vulkanSource.contains(QStringLiteral("titleOverlay = renderTitleOverlay")) &&
                 !vulkanSource.contains(QStringLiteral("layer.overlayImage = titleOverlay")) &&
                 vulkanSource.contains(QStringLiteral("if (!titleClip && !clip.titleKeyframes.isEmpty())")),
             "Standalone and embedded title clips must use the GPU-native text path without CPU title images");
    QVERIFY2(compositionSource.contains(QStringLiteral("uploadFrame(layer.frame, false")) &&
                 compositionSource.contains(QStringLiteral("image fallback is disabled")) &&
                 compositionSource.contains(QStringLiteral("QImage rgba")),
             "GPU-output render path must not fall back to CPU image uploads when hardware handoff fails");
    QVERIFY2(vulkanSource.contains(QStringLiteral(
                 "timingSource.id.trimmed() != clip.linkedSourceClipId.trimmed()")) &&
                 vulkanSource.contains(QStringLiteral(
                     "timingSource.clipRole != ClipRole::Media")),
             "export must fail closed for orphaned mattes and unsupported parent roles");
    QVERIFY2(sharedRenderSource.contains(QStringLiteral(
                 "vulkanMaskCorrectionStorageData")) &&
                 maskPreprocessorSource.contains(QStringLiteral(
                     "VK_DESCRIPTOR_TYPE_STORAGE_BUFFER")) &&
                 vulkanResourcesSource.contains(QStringLiteral(
                     "m_maskPreprocessor.record(")) &&
                 !vulkanSource.contains(QStringLiteral(
                     "applyCorrectionPolygonsToMaskBuffer")) &&
                 !vulkanSource.contains(QStringLiteral(
                     "rawClipMaskImageBlocking(matteOwner, frame)")) &&
                 !vulkanSource.contains(QStringLiteral(
                     "rgbaMaskImageForUpload")) &&
                 !vulkanSource.contains(QStringLiteral(
                     "QImage maskImage")) &&
                 !vulkanSource.contains(QStringLiteral(
                     "QImage whiteMask")),
             "export must apply child corrections in the Vulkan mask compute "
             "path without introducing QImage or RGBA mask staging");
}

QTEST_MAIN(TestRealtimeRenderContract)
#include "test_realtime_render_contract.moc"
