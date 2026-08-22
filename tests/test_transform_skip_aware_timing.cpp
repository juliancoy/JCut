#include <QtTest/QtTest>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <cmath>

#include "../editor_shared.h"
#include "../editor_shared_effects.h"
#include "../render_compositing_policy.h"
#include "../transform_skip_aware_timing.h"

namespace {

bool writeTranscriptJson(const QString& path, const QJsonArray& words) {
    QJsonObject segment;
    segment[QStringLiteral("words")] = words;
    QJsonArray segments;
    segments.push_back(segment);

    QJsonObject root;
    root[QStringLiteral("segments")] = segments;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Indented);
    return file.write(payload) == payload.size();
}

QJsonObject wordObj(double startSeconds, double endSeconds, bool skipped = false) {
    QJsonObject word;
    word[QStringLiteral("word")] = QStringLiteral("w");
    word[QStringLiteral("start")] = startSeconds;
    word[QStringLiteral("end")] = endSeconds;
    word[QStringLiteral("skipped")] = skipped;
    return word;
}

TimelineClip makeClip(const QString& id, const QString& path) {
    TimelineClip clip;
    clip.id = id;
    clip.filePath = path;
    clip.mediaType = ClipMediaType::Audio;
    clip.hasAudio = true;
    clip.startFrame = 100;
    clip.durationFrames = 60;
    clip.sourceInFrame = 0;
    clip.sourceDurationFrames = 120;
    clip.transformSkipAwareTiming = true;
    return clip;
}

} // namespace

class TestTransformSkipAwareTiming : public QObject {
    Q_OBJECT

private slots:
    void init() {
        clearAllActiveTranscriptPaths();
        setTransformSkipAwareTimelineRanges({});
    }

    void cleanup() {
        clearAllActiveTranscriptPaths();
        setTransformSkipAwareTimelineRanges({});
    }

    void testUsesGlobalTimelineRangesWhenProvided();
    void testFilelessTitleWarpUsesGlobalTimelineRanges();
    void testPartialRenderDoesNotRebaseGlobalTitleRotation();
    void testClipPlaybackFramePositionUsesGlobalTimelineRanges();
    void testVisualEffectKeyframesUsePlaybackTime();
    void testPostFilterOverlayKeyframesUseRawTransportTime();
    void testCompositingPolicyOrdersPostFilterOverlaysAfterSpeechFilterTransitions();
    void testFallsBackToTranscriptRangesWhenGlobalRangesEmpty();
    void testTranscriptRangeMetadataValidationIsBounded();
    void testDisabledSkipAwareReturnsBaseInterpolation();
};

void TestTransformSkipAwareTiming::testUsesGlobalTimelineRangesWhenProvided() {
    TimelineClip clip = makeClip(QStringLiteral("clip-a"), QStringLiteral("/tmp/nonexistent-a.wav"));

    QVector<ExportRangeSegment> ranges;
    ranges.push_back(ExportRangeSegment{100, 109});
    ranges.push_back(ExportRangeSegment{120, 129});
    setTransformSkipAwareTimelineRanges(ranges);

    // local [0,30] maps to timeline [100,130]
    // effective spoken duration over span = 20 frames.
    // local 15 (timeline 115, in gap) has accumulated effective 10 frames.
    const qreal tMidGap = interpolationFactorForTransformFrames(clip, 0.0, 30.0, 15.0);
    QVERIFY(std::abs(tMidGap - 0.5) < 0.0001);

    // local 25 (timeline 125) has accumulated effective 15/20 => 0.75
    const qreal tLate = interpolationFactorForTransformFrames(clip, 0.0, 30.0, 25.0);
    QVERIFY(std::abs(tLate - 0.75) < 0.0001);
}

void TestTransformSkipAwareTiming::testFilelessTitleWarpUsesGlobalTimelineRanges() {
    TimelineClip clip = makeClip(QStringLiteral("title-overlay"), QString());
    clip.mediaType = ClipMediaType::Title;
    clip.hasAudio = false;
    clip.startFrame = 100;
    clip.durationFrames = 40;

    TimelineClip::WarpKeyframe start;
    start.frame = 0;
    start.surfaceMode = QStringLiteral("cylinder_y");
    start.surfacePhase = 0.0;
    TimelineClip::WarpKeyframe end = start;
    end.frame = 30;
    end.surfacePhase = -360.0;
    clip.warpKeyframes = {start, end};

    setTransformSkipAwareTimelineRanges({
        ExportRangeSegment{100, 109},
        ExportRangeSegment{120, 129},
    });

    const TimelineClip::WarpKeyframe evaluated =
        evaluateClipWarpAtPosition(clip, 125.0);
    QVERIFY(std::abs(evaluated.surfacePhase - (-270.0)) < 0.001);
}

void TestTransformSkipAwareTiming::testPartialRenderDoesNotRebaseGlobalTitleRotation() {
    TimelineClip clip = makeClip(QStringLiteral("global-title-rotation"), QString());
    clip.mediaType = ClipMediaType::Title;
    clip.hasAudio = false;
    clip.startFrame = 100;
    clip.durationFrames = 40;

    TimelineClip::WarpKeyframe start;
    start.frame = 0;
    start.surfaceMode = QStringLiteral("cylinder_y");
    start.surfacePhase = 0.0;
    TimelineClip::WarpKeyframe end = start;
    end.frame = 30;
    end.surfacePhase = -360.0;
    clip.warpKeyframes = {start, end};

    PlaybackTimingContext fullRender;
    fullRender.playbackRanges = {
        ExportRangeSegment{100, 109},
        ExportRangeSegment{120, 129},
    };
    fullRender.transformRanges = fullRender.playbackRanges;

    PlaybackTimingContext partialRender;
    partialRender.playbackRanges = {ExportRangeSegment{120, 129}};
    partialRender.transformRanges = fullRender.transformRanges;

    const qreal fullPhase =
        evaluateClipWarpAtPosition(clip, 125.0, fullRender).surfacePhase;
    const qreal partialPhase =
        evaluateClipWarpAtPosition(clip, 125.0, partialRender).surfacePhase;
    QVERIFY(std::abs(fullPhase - (-270.0)) < 0.001);
    QVERIFY(std::abs(partialPhase - fullPhase) < 0.001);

    partialRender.transformRanges.clear();
    const qreal incorrectlyRebasedPhase =
        evaluateClipWarpAtPosition(clip, 125.0, partialRender).surfacePhase;
    QVERIFY(std::abs(incorrectlyRebasedPhase - fullPhase) > 1.0);
}

void TestTransformSkipAwareTiming::testClipPlaybackFramePositionUsesGlobalTimelineRanges() {
    TimelineClip clip = makeClip(QStringLiteral("clip-play-time"), QStringLiteral("/tmp/nonexistent-play-time.wav"));
    clip.startFrame = 100;
    clip.durationFrames = 40;

    setTransformSkipAwareTimelineRanges({
        ExportRangeSegment{100, 109},
        ExportRangeSegment{120, 129},
    });

    QCOMPARE(clipPlaybackFramePositionForTimelineFrame(clip, 100.0), 0.0);
    QCOMPARE(clipPlaybackFramePositionForTimelineFrame(clip, 115.0), 10.0);
    QCOMPARE(clipPlaybackFramePositionForTimelineFrame(clip, 120.0), 10.0);
    QCOMPARE(clipPlaybackFramePositionForTimelineFrame(clip, 125.0), 15.0);
    QCOMPARE(clipPlaybackDurationFrames(clip), 20.0);
}

void TestTransformSkipAwareTiming::testVisualEffectKeyframesUsePlaybackTime() {
    TimelineClip clip = makeClip(QStringLiteral("clip-grade-play-time"), QStringLiteral("/tmp/nonexistent-grade.wav"));
    clip.startFrame = 100;
    clip.durationFrames = 40;
    clip.brightness = 0.0;
    TimelineClip::GradingKeyframe first;
    first.frame = 0;
    first.brightness = 0.0;
    TimelineClip::GradingKeyframe second;
    second.frame = 30;
    second.brightness = 0.9;
    second.linearInterpolation = true;
    clip.gradingKeyframes = {first, second};

    setTransformSkipAwareTimelineRanges({
        ExportRangeSegment{100, 109},
        ExportRangeSegment{120, 129},
    });
    const PlaybackTimingContext timing{{
        ExportRangeSegment{100, 109},
        ExportRangeSegment{120, 129},
    }};
    setTransformSkipAwareTimelineRanges({});

    const EffectiveVisualEffects effects = evaluateEffectiveVisualEffectsAtPosition(
        clip, {}, 120.0, {}, timing);
    QVERIFY(std::abs(effects.grading.brightness - 0.3) < 0.0001);
}

void TestTransformSkipAwareTiming::testPostFilterOverlayKeyframesUseRawTransportTime() {
    TimelineClip clip = makeClip(QStringLiteral("clip-overlay-post-filter"), QStringLiteral("/tmp/nonexistent-overlay.wav"));
    clip.startFrame = 100;
    clip.durationFrames = 60;
    clip.brightness = 0.0;
    TimelineClip::GradingKeyframe first;
    first.frame = 0;
    first.brightness = 0.0;
    TimelineClip::GradingKeyframe second;
    second.frame = 30;
    second.brightness = 0.9;
    second.linearInterpolation = true;
    clip.gradingKeyframes = {first, second};

    PlaybackTimingContext timing;
    timing.playbackRanges = {
        ExportRangeSegment{100, 109},
        ExportRangeSegment{120, 129},
    };

    const EffectiveVisualEffects sourceVideo =
        evaluateEffectiveVisualEffectsForRenderLayerAtPosition(
            clip, {}, 120.0, {}, timing, RenderLayerTimingPolicy::SourceVideo);
    const EffectiveVisualEffects postFilterOverlay =
        evaluateEffectiveVisualEffectsForRenderLayerAtPosition(
            clip, {}, 120.0, {}, timing, RenderLayerTimingPolicy::PostFilterOverlay);

    QVERIFY(std::abs(sourceVideo.grading.brightness - 0.3) < 0.0001);
    QVERIFY(std::abs(postFilterOverlay.grading.brightness - 0.6) < 0.0001);
}

void TestTransformSkipAwareTiming::testCompositingPolicyOrdersPostFilterOverlaysAfterSpeechFilterTransitions() {
    const RenderCompositionGraph graph = canonicalRenderCompositionGraph();
    const RenderCompositingPolicy source = sourceVideoCompositingPolicy();
    const RenderCompositingPolicy sourceEffect = sourceBoundEffectCompositingPolicy();
    const RenderCompositingPolicy transition = speechFilterTransitionCompositingPolicy();
    const RenderCompositingPolicy generated = generatedSourceEffectCompositingPolicy();
    const RenderCompositingPolicy overlay = postFilterOverlayCompositingPolicy();
    const RenderCompositingPolicy guides = exportGuideCompositingPolicy();

    QVERIFY(graph.sourceMedia == RenderCompositingPass::SourceMedia);
    QVERIFY(graph.speechFilterTransition == RenderCompositingPass::SpeechFilterTransition);
    QVERIFY(graph.postFilterOverlay == RenderCompositingPass::PostFilterOverlay);

    QVERIFY(source.timing == RenderLayerTimingPolicy::SourceVideo);
    QVERIFY(source.effects == RenderEffectPolicy::SourceBound);
    QCOMPARE(source.participatesInSpeechFilterTransition, true);

    QVERIFY(sourceEffect.timing == RenderLayerTimingPolicy::SourceVideo);
    QVERIFY(sourceEffect.effects == RenderEffectPolicy::SourceBound);
    QVERIFY(sourceEffect.blend == RenderBlendPolicy::PremultipliedAlpha);
    QCOMPARE(sourceEffect.participatesInSpeechFilterTransition, true);

    QVERIFY(transition.timing == RenderLayerTimingPolicy::SourceVideo);
    QVERIFY(transition.effects == RenderEffectPolicy::SourceBound);
    QVERIFY(transition.blend == RenderBlendPolicy::PremultipliedAlpha);
    QCOMPARE(transition.participatesInSpeechFilterTransition, true);

    QVERIFY(overlay.timing == RenderLayerTimingPolicy::PostFilterOverlay);
    QVERIFY(overlay.effects == RenderEffectPolicy::AuthoredOverlayOnly);
    QVERIFY(overlay.blend == RenderBlendPolicy::PremultipliedAlpha);
    QCOMPARE(overlay.participatesInSpeechFilterTransition, false);
    QVERIFY(renderCompositingPolicyIsValidPostFilterOverlay(overlay));
    QVERIFY(!renderCompositingPolicyIsValidPostFilterOverlay(source));
    QVERIFY(!renderCompositingPolicyIsValidPostFilterOverlay(transition));

    QVERIFY(renderCompositingPassOrder(RenderCompositingPass::SpeechFilterTransition) <
            renderCompositingPassOrder(generated.pass));
    QVERIFY(renderCompositingPassOrder(generated.pass) <
            renderCompositingPassOrder(overlay.pass));
    QVERIFY(renderCompositingPassOrder(overlay.pass) <
            renderCompositingPassOrder(guides.pass));
}

void TestTransformSkipAwareTiming::testFallsBackToTranscriptRangesWhenGlobalRangesEmpty() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString clipPath = dir.filePath(QStringLiteral("clip.wav"));
    QVERIFY(QFile(clipPath).open(QIODevice::WriteOnly));

    // Ensure no global active ranges so fallback uses transcript speech ranges.
    setTransformSkipAwareTimelineRanges({});

    const QString editablePath = transcriptEditablePathForClipFile(clipPath);
    QJsonArray words;
    // 0-10 frames and 20-30 frames at 30fps
    words.push_back(wordObj(0.0, 10.0 / 30.0, false));
    words.push_back(wordObj(20.0 / 30.0, 30.0 / 30.0, false));
    QVERIFY(writeTranscriptJson(editablePath, words));

    TimelineClip clip = makeClip(QStringLiteral("clip-b"), clipPath);
    clip.startFrame = 0;
    clip.sourceInFrame = 0;
    clip.durationFrames = 40;
    clip.sourceDurationFrames = 40;

    // local [0,30] => effective span = 20 frames
    // local 15 has effective 10 -> 0.5
    const qreal tMidGap = interpolationFactorForTransformFrames(clip, 0.0, 30.0, 15.0);
    QVERIFY(std::abs(tMidGap - 0.5) < 0.001);

    // local 25 has effective 15 -> 0.75
    const qreal tLate = interpolationFactorForTransformFrames(clip, 0.0, 30.0, 25.0);
    QVERIFY(std::abs(tLate - 0.75) < 0.001);
}

void TestTransformSkipAwareTiming::testTranscriptRangeMetadataValidationIsBounded() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString clipPath = dir.filePath(QStringLiteral("bounded-cache.wav"));
    QVERIFY(QFile(clipPath).open(QIODevice::WriteOnly));

    TimelineClip clip = makeClip(QStringLiteral("bounded-cache"), clipPath);
    clip.startFrame = 0;
    clip.durationFrames = 40;
    clip.sourceDurationFrames = 40;
    const QString editablePath = transcriptEditablePathForClipFile(clipPath);

    // A missing transcript is cached too, so generated clips cannot stat the
    // same absent sidecar on every transform evaluation.
    const qreal baseT = interpolationFactorForTransformFrames(clip, 0.0, 30.0, 25.0);
    QVERIFY(std::abs(baseT - (25.0 / 30.0)) < 0.001);

    QJsonArray gappedWords;
    gappedWords.push_back(wordObj(0.0, 10.0 / 30.0, false));
    gappedWords.push_back(wordObj(20.0 / 30.0, 30.0 / 30.0, false));
    QVERIFY(writeTranscriptJson(editablePath, gappedWords));

    const qreal negativeCacheT =
        interpolationFactorForTransformFrames(clip, 0.0, 30.0, 25.0);
    QVERIFY(std::abs(negativeCacheT - baseT) < 0.001);

    QTRY_VERIFY_WITH_TIMEOUT(
        std::abs(interpolationFactorForTransformFrames(clip, 0.0, 30.0, 25.0) - 0.75) <
            0.001,
        2000);

    // Once populated, the positive cache is also memory-first until its
    // bounded validation window expires.
    QJsonArray continuousWords;
    continuousWords.push_back(wordObj(0.0, 30.0 / 30.0, false));
    QVERIFY(writeTranscriptJson(editablePath, continuousWords));
    const qreal positiveCacheT =
        interpolationFactorForTransformFrames(clip, 0.0, 30.0, 25.0);
    QVERIFY(std::abs(positiveCacheT - 0.75) < 0.001);

    QTRY_VERIFY_WITH_TIMEOUT(
        std::abs(interpolationFactorForTransformFrames(clip, 0.0, 30.0, 25.0) -
                 (25.0 / 30.0)) <
            0.001,
        2000);
}

void TestTransformSkipAwareTiming::testDisabledSkipAwareReturnsBaseInterpolation() {
    TimelineClip clip = makeClip(QStringLiteral("clip-c"), QStringLiteral("/tmp/nonexistent-c.wav"));
    clip.transformSkipAwareTiming = false;

    setTransformSkipAwareTimelineRanges({ExportRangeSegment{100, 109}});
    const qreal t = interpolationFactorForTransformFrames(clip, 0.0, 40.0, 10.0);
    QVERIFY(std::abs(t - 0.25) < 0.0001);
}

QTEST_MAIN(TestTransformSkipAwareTiming)
#include "test_transform_skip_aware_timing.moc"
