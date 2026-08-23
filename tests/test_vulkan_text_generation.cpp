#include <QtTest/QtTest>

#include "editor_shared_transcript.h"
#include "titles.h"
#include "vulkan_text_renderer.h"
#include "title_mesh_extrusion.h"
#include "title_3d_projection_core.h"
#include "transform_3d_warp_engine.h"

#include <QFile>
#include <QImage>
#include <QMatrix4x4>
#include <QTemporaryDir>
#include <QVector3D>
#include <QVector4D>

class TestVulkanTextGeneration : public QObject {
    Q_OBJECT

private slots:
    void speakerLabelGeneratesGlyphAtlasAndSeparateCards();
    void speakerLabelStyleControlsAffectLayout();
    void sharedTextExtrudeModesAffectSpeakerAndTranscriptAtlases();
    void transcriptOverlayGeneratesBackgroundHighlightAndGlyphs();
    void transcriptOverlayStyleControlsAffectGlyphPasses();
    void transcriptOverlayCanDisableCurrentWordHighlight();
    void transcriptOverlayKeepsExpectedScaleWhenTitleIsEnabled();
    void transcriptOverlayCrowdedBoxUsesSingleReadableLine();
    void transcriptOverlayLayoutsRemainReadableAcrossPreviewSizes();
    void transcriptOverlaySeparatesAtlasKeyFromActiveWordLayout();
    void transcriptOverlayKeepsFirstLineStableAcrossLineCounts();
    void emptyInputsDoNotGenerateText();
    void titlePreparationIsSharedForPreviewAndExportInputs();
    void titleTransformKeyframesDrivePreparedVulkanTitle();
    void titleTransformKeyframesUsePlaybackTimingContext();
    void titleOcclusionPlanUsesExplicitRearMaskAndFrontZ();
    void subtitleTransformKeyframesDriveOverlayRect();
    void genericSurfaceWarpEngineMapsCylinderAndFlat();
    void skipAwareTitleUsesTransportClockExactlyOnce();
    void titleContourMeshHasFrontBackSideAndBevelGeometry();
    void neutralTitleProjectionMatchesQtVulkanMvp();
    void title3DProjectionIsInvariantUnderPreviewZoomMapping();
    void extrudedTitleMeshDoesNotInventCameraTilt();
    void titleMeshCacheIsBoundedAndFrameSlotSafe();
    void titleBackgroundUsesInkBoundsAndSurfaceMesh();
    void titleImageAfterTextFitsConfiguredArcWithAngularPadding();
};

namespace {

bool rectsContainedIn(const QVector<QRectF>& rects, const QRectF& bounds)
{
    for (const QRectF& rect : rects) {
        if (rect.isEmpty() || !bounds.contains(rect.center())) {
            return false;
        }
    }
    return true;
}

bool colorsContainApprox(const QVector<QColor>& colors,
                         int red,
                         int green,
                         int blue,
                         int alpha,
                         int tolerance = 2)
{
    for (const QColor& color : colors) {
        if (color.red() == red &&
            color.green() == green &&
            color.blue() == blue &&
            std::abs(color.alpha() - alpha) <= tolerance) {
            return true;
        }
    }
    return false;
}

render_detail::SpeakerLabelOverlaySpec speakerSpec()
{
    render_detail::SpeakerLabelOverlaySpec spec;
    spec.showName = true;
    spec.showOrganization = true;
    spec.name = QStringLiteral("Izzy Patoka");
    spec.organization = QStringLiteral("Baltimore County Council");
    spec.nameTextScale = 1.35;
    spec.organizationTextScale = 1.05;
    spec.nameVerticalPosition = 0.82;
    spec.organizationVerticalPosition = 0.91;
    return spec;
}

TimelineClip transcriptClip()
{
    TimelineClip clip;
    clip.id = QStringLiteral("clip-transcript");
    clip.transcriptOverlay.enabled = true;
    clip.transcriptOverlay.fontFamily = kDefaultFontFamily;
    clip.transcriptOverlay.fontPointSize = 58.0;
    clip.transcriptOverlay.bold = true;
    clip.transcriptOverlay.italic = false;
    clip.transcriptOverlay.showBackground = true;
    clip.transcriptOverlay.showShadow = true;
    clip.transcriptOverlay.showSpeakerTitle = true;
    clip.transcriptOverlay.textColor = QColor(QStringLiteral("#f4f8fc"));
    clip.transcriptOverlay.boxWidth = 920.0;
    clip.transcriptOverlay.boxHeight = 260.0;
    return clip;
}

TranscriptOverlayLayout transcriptLayout(int activeWord, const QString& replacement = QString())
{
    TranscriptOverlayLine line1;
    line1.words = QStringList{QStringLiteral("Meet"), QStringLiteral("the"), QStringLiteral("candidates")};
    line1.activeWord = activeWord;

    TranscriptOverlayLine line2;
    line2.words = QStringList{QStringLiteral("for"), QStringLiteral("Baltimore"), replacement.isEmpty() ? QStringLiteral("County") : replacement};
    line2.activeWord = -1;

    TranscriptOverlayLayout layout;
    layout.lines = QVector<TranscriptOverlayLine>{line1, line2};
    return layout;
}

} // namespace

void TestVulkanTextGeneration::speakerLabelGeneratesGlyphAtlasAndSeparateCards()
{
    VulkanTextRenderer renderer;
    const QSize outputSize(1080, 1920);
    const VulkanTextLayoutDebug debug =
        renderer.buildSpeakerLabelLayoutForTesting(outputSize, speakerSpec());

    QVERIFY2(debug.valid, "speaker label layout should be generated without a Vulkan device");
    QCOMPARE(debug.atlasSize, QSize(2048, 2048));
    QCOMPARE(debug.cardCount, 2);
    QVERIFY(debug.glyphAtlasEntryCount > 10);
    QVERIFY(debug.glyphDrawCount > debug.glyphAtlasEntryCount);
    QVERIFY(rectsContainedIn(debug.cards, QRectF(QPointF(0, 0), QSizeF(outputSize))));
    QVERIFY(rectsContainedIn(debug.glyphRects, QRectF(QPointF(0, 0), QSizeF(outputSize))));
}

void TestVulkanTextGeneration::speakerLabelStyleControlsAffectLayout()
{
    VulkanTextRenderer renderer;
    render_detail::SpeakerLabelOverlaySpec spec = speakerSpec();
    spec.nameColor = QColor(QStringLiteral("#ff3366"));
    spec.organizationColor = QColor(QStringLiteral("#44ccff"));
    spec.shadowColor = QColor(1, 2, 3, 77);
    spec.showShadow = true;
    const VulkanTextLayoutDebug shadowed =
        renderer.buildSpeakerLabelLayoutForTesting(QSize(1080, 1920), spec);

    QVERIFY2(shadowed.valid, "styled speaker label layout should be generated");
    QVERIFY(shadowed.glyphColors.contains(spec.nameColor));
    QVERIFY(shadowed.glyphColors.contains(spec.organizationColor));
    QVERIFY(shadowed.glyphColors.contains(spec.shadowColor));

    spec.showShadow = false;
    const VulkanTextLayoutDebug unshadowed =
        renderer.buildSpeakerLabelLayoutForTesting(QSize(1080, 1920), spec);
    QVERIFY2(unshadowed.valid, "speaker label layout should survive disabled shadows");
    QVERIFY(!unshadowed.glyphColors.contains(spec.shadowColor));
    QVERIFY(unshadowed.glyphDrawCount < shadowed.glyphDrawCount);
}

void TestVulkanTextGeneration::sharedTextExtrudeModesAffectSpeakerAndTranscriptAtlases()
{
    using Mode = TimelineClip::TitleKeyframe::TextExtrudeMode;
    VulkanTextRenderer renderer;
    render_detail::SpeakerLabelOverlaySpec speaker = speakerSpec();
    const auto flatSpeaker = renderer.buildSpeakerLabelLayoutForTesting(QSize(1080, 1920), speaker);
    speaker.textExtrudeMode = Mode::ErodedSolid;
    const auto erodedSpeaker = renderer.buildSpeakerLabelLayoutForTesting(QSize(1080, 1920), speaker);
    QVERIFY(flatSpeaker.valid && erodedSpeaker.valid);
    QVERIFY(flatSpeaker.atlasKey != erodedSpeaker.atlasKey);
    QVERIFY(flatSpeaker.layoutKey != erodedSpeaker.layoutKey);

    TimelineClip clip = transcriptClip();
    const TranscriptOverlayLayout layout = transcriptLayout(-1);
    const QRectF rect(90, 1400, 900, 300);
    const auto flatTranscript = renderer.buildTranscriptOverlayLayoutForTesting(
        QSize(1080, 1920), clip, layout, rect, QStringLiteral("Speaker"));
    clip.transcriptOverlay.textExtrudeMode = Mode::StackedCopies;
    const auto stackedTranscript = renderer.buildTranscriptOverlayLayoutForTesting(
        QSize(1080, 1920), clip, layout, rect, QStringLiteral("Speaker"));
    clip.transcriptOverlay.textExtrudeMode = Mode::ErodedSolid;
    const auto erodedTranscript = renderer.buildTranscriptOverlayLayoutForTesting(
        QSize(1080, 1920), clip, layout, rect, QStringLiteral("Speaker"));
    QVERIFY(flatTranscript.atlasKey != stackedTranscript.atlasKey);
    QVERIFY(stackedTranscript.atlasKey != erodedTranscript.atlasKey);
    QVERIFY(stackedTranscript.layoutKey != erodedTranscript.layoutKey);
}

void TestVulkanTextGeneration::transcriptOverlayGeneratesBackgroundHighlightAndGlyphs()
{
    VulkanTextRenderer renderer;
    const QSize outputSize(1080, 1920);
    const QRectF outputRect(80.0, 1320.0, 920.0, 260.0);
    const TimelineClip clip = transcriptClip();
    const VulkanTextLayoutDebug debug = renderer.buildTranscriptOverlayLayoutForTesting(
        outputSize,
        clip,
        transcriptLayout(2),
        outputRect,
        QStringLiteral("Council District 2"));

    QVERIFY2(debug.valid, "transcript layout should generate Vulkan text geometry");
    QCOMPARE(debug.atlasSize, QSize(2048, 2048));
    QCOMPARE(debug.backgroundCount, 1);
    QCOMPARE(debug.highlightCount, 1);
    QVERIFY2(debug.glyphAtlasEntryCount >= 190,
             "transcript atlas must prewarm printable ASCII for body and title text");
    QVERIFY(debug.glyphDrawCount > 12);
    QVERIFY(rectsContainedIn(debug.backgrounds, QRectF(QPointF(0, 0), QSizeF(outputSize))));
    QVERIFY(rectsContainedIn(debug.highlights, outputRect));
    QVERIFY(rectsContainedIn(debug.glyphRects, outputRect.adjusted(-8.0, -8.0, 8.0, 8.0)));
}

void TestVulkanTextGeneration::transcriptOverlayStyleControlsAffectGlyphPasses()
{
    VulkanTextRenderer renderer;
    const QSize outputSize(1080, 1920);
    const QRectF outputRect(80.0, 1320.0, 920.0, 260.0);
    TimelineClip clip = transcriptClip();
    clip.transcriptOverlay.showSpeakerTitle = false;
    clip.transcriptOverlay.showShadow = true;
    clip.transcriptOverlay.shadowColor = QColor(7, 11, 13);
    clip.transcriptOverlay.shadowOpacity = 0.42;

    const VulkanTextLayoutDebug shadowed = renderer.buildTranscriptOverlayLayoutForTesting(
        outputSize,
        clip,
        transcriptLayout(-1),
        outputRect,
        QString());
    QVERIFY2(shadowed.valid, "shadowed transcript layout should be generated");
    QVERIFY(colorsContainApprox(shadowed.glyphColors, 7, 11, 13, 107));

    clip.transcriptOverlay.showShadow = false;
    const VulkanTextLayoutDebug unshadowed = renderer.buildTranscriptOverlayLayoutForTesting(
        outputSize,
        clip,
        transcriptLayout(-1),
        outputRect,
        QString());
    QVERIFY2(unshadowed.valid, "transcript layout should survive disabled shadows");
    QVERIFY(unshadowed.glyphDrawCount < shadowed.glyphDrawCount);

    clip.transcriptOverlay.textOutlineEnabled = true;
    clip.transcriptOverlay.textOutlineWidth = 2.0;
    clip.transcriptOverlay.textOutlineColor = QColor(3, 5, 9);
    clip.transcriptOverlay.textOutlineOpacity = 0.75;
    const VulkanTextLayoutDebug dilated = renderer.buildTranscriptOverlayLayoutForTesting(
        outputSize,
        clip,
        transcriptLayout(-1),
        outputRect,
        QString());
    QVERIFY2(dilated.valid, "dilated transcript layout should be generated");
    QVERIFY(dilated.glyphDrawCount > unshadowed.glyphDrawCount);
    QVERIFY(colorsContainApprox(dilated.glyphColors, 3, 5, 9, 191));
}

void TestVulkanTextGeneration::transcriptOverlayCanDisableCurrentWordHighlight()
{
    VulkanTextRenderer renderer;
    const QSize outputSize(1080, 1920);
    const QRectF outputRect(80.0, 1320.0, 920.0, 260.0);
    TimelineClip clip = transcriptClip();
    clip.transcriptOverlay.highlightCurrentWord = false;
    const VulkanTextLayoutDebug debug = renderer.buildTranscriptOverlayLayoutForTesting(
        outputSize,
        clip,
        transcriptLayout(2),
        outputRect,
        QStringLiteral("Council District 2"));

    QVERIFY(debug.valid);
    QCOMPARE(debug.highlightCount, 0);
    QVERIFY(debug.highlights.isEmpty());
}

void TestVulkanTextGeneration::transcriptOverlayKeepsExpectedScaleWhenTitleIsEnabled()
{
    VulkanTextRenderer renderer;
    const QSize outputSize(1080, 1920);
    const QRectF outputRect(80.0, 1320.0, 920.0, 260.0);
    TimelineClip clip = transcriptClip();
    clip.transcriptOverlay.fontPointSize = 42;
    clip.transcriptOverlay.maxLines = 6;
    clip.transcriptOverlay.boxHeight = outputRect.height();
    clip.transcriptOverlay.showSpeakerTitle = true;

    TranscriptOverlayLayout layout;
    for (int i = 0; i < transcriptOverlayEffectiveLinesForBox(clip); ++i) {
        TranscriptOverlayLine line;
        line.words = QStringList{QStringLiteral("steady"), QStringLiteral("caption"), QStringLiteral("scale")};
        line.activeWord = i == 0 ? 1 : -1;
        layout.lines.push_back(line);
    }

    const VulkanTextLayoutDebug debug = renderer.buildTranscriptOverlayLayoutForTesting(
        outputSize,
        clip,
        layout,
        outputRect,
        QStringLiteral("Council District 2"));

    QVERIFY(debug.valid);
    QVERIFY(!debug.glyphRects.isEmpty());
    qreal tallestGlyph = 0.0;
    for (const QRectF& rect : debug.glyphRects) {
        tallestGlyph = qMax(tallestGlyph, rect.height());
    }
    QVERIFY2(tallestGlyph > clip.transcriptOverlay.fontPointSize * 0.45,
             "title reservation should prevent whole-caption shrink below expected subtitle scale");
}

void TestVulkanTextGeneration::transcriptOverlayCrowdedBoxUsesSingleReadableLine()
{
    VulkanTextRenderer renderer;
    const QSize outputSize(1080, 1920);
    const QRectF outputRect(260.0, 1220.0, 560.0, 120.0);
    TimelineClip clip = transcriptClip();
    clip.transcriptOverlay.fontPointSize = 42;
    clip.transcriptOverlay.maxLines = 3;
    clip.transcriptOverlay.boxWidth = outputRect.width();
    clip.transcriptOverlay.boxHeight = outputRect.height();
    clip.transcriptOverlay.showSpeakerTitle = false;
    clip.transcriptOverlay.showShadow = true;

    QCOMPARE(transcriptOverlayEffectiveLinesForBox(clip), 1);

    TranscriptOverlayLine line;
    line.words = QStringList{QStringLiteral("this"), QStringLiteral("must"), QStringLiteral("stay"), QStringLiteral("readable")};
    line.activeWord = 2;
    TranscriptOverlayLayout layout;
    layout.lines = QVector<TranscriptOverlayLine>{line};

    const VulkanTextLayoutDebug debug = renderer.buildTranscriptOverlayLayoutForTesting(
        outputSize,
        clip,
        layout,
        outputRect,
        QString());

    QVERIFY(debug.valid);
    QVERIFY(rectsContainedIn(debug.glyphRects, outputRect));
    QVERIFY(rectsContainedIn(debug.highlights, outputRect));
    QCOMPARE(debug.glyphRects.size(), debug.glyphColors.size());
    QVERIFY(!debug.highlights.isEmpty());
    for (int i = 0; i < debug.glyphRects.size(); ++i) {
        const QColor color = debug.glyphColors.at(i);
        const bool isShadow = color.red() == 0 && color.green() == 0 && color.blue() == 0 && color.alpha() >= 180;
        QVERIFY2(!isShadow || !debug.highlights.constFirst().contains(debug.glyphRects.at(i).center()),
                 "highlighted active words must not receive black shadow glyphs");
    }
}

void TestVulkanTextGeneration::transcriptOverlayLayoutsRemainReadableAcrossPreviewSizes()
{
    struct Case {
        QSize outputSize;
        QRectF outputRect;
        qreal fontPointSize;
    };
    const QVector<Case> cases{
        {QSize(512, 512), QRectF(50.0, 320.0, 412.0, 132.0), 36.0},
        {QSize(608, 1080), QRectF(64.0, 760.0, 480.0, 170.0), 42.0},
        {QSize(1080, 1920), QRectF(80.0, 1320.0, 920.0, 260.0), 58.0},
        {QSize(1920, 1080), QRectF(430.0, 720.0, 1060.0, 220.0), 52.0}
    };

    VulkanTextRenderer renderer;
    for (const Case& item : cases) {
        TimelineClip clip = transcriptClip();
        clip.transcriptOverlay.fontPointSize = item.fontPointSize;
        clip.transcriptOverlay.boxWidth = item.outputRect.width();
        clip.transcriptOverlay.boxHeight = item.outputRect.height();

        const VulkanTextLayoutDebug debug = renderer.buildTranscriptOverlayLayoutForTesting(
            item.outputSize,
            clip,
            transcriptLayout(2),
            item.outputRect,
            QStringLiteral("Council District 2"));

        QVERIFY2(debug.valid,
                 qPrintable(QStringLiteral("GPU text layout should be valid for %1x%2")
                                .arg(item.outputSize.width())
                                .arg(item.outputSize.height())));
        QVERIFY2(rectsContainedIn(debug.backgrounds, QRectF(QPointF(0, 0), QSizeF(item.outputSize))),
                 "subtitle background must stay inside the preview surface");
        QVERIFY2(rectsContainedIn(debug.highlights, item.outputRect),
                 "active-word highlight must stay inside the subtitle box");
        QVERIFY2(rectsContainedIn(debug.glyphRects, item.outputRect.adjusted(-8.0, -8.0, 8.0, 8.0)),
                 "subtitle glyphs must stay inside the subtitle box");

        qreal tallestGlyph = 0.0;
        qreal widestGlyph = 0.0;
        for (const QRectF& rect : debug.glyphRects) {
            tallestGlyph = qMax(tallestGlyph, rect.height());
            widestGlyph = qMax(widestGlyph, rect.width());
        }
        QVERIFY2(tallestGlyph >= item.fontPointSize * 0.42,
                 qPrintable(QStringLiteral("GPU text glyphs too small for %1x%2: tallest=%3 font=%4")
                                .arg(item.outputSize.width())
                                .arg(item.outputSize.height())
                                .arg(tallestGlyph)
                                .arg(item.fontPointSize)));
        QVERIFY2(widestGlyph > tallestGlyph * 0.15,
                 "glyph dimensions must look like real glyph rectangles, not collapsed quads");
    }
}

void TestVulkanTextGeneration::transcriptOverlaySeparatesAtlasKeyFromActiveWordLayout()
{
    VulkanTextRenderer renderer;
    const QSize outputSize(1080, 1920);
    const QRectF outputRect(80.0, 1320.0, 920.0, 260.0);
    const TimelineClip clip = transcriptClip();

    const VulkanTextLayoutDebug activeFirst = renderer.buildTranscriptOverlayLayoutForTesting(
        outputSize, clip, transcriptLayout(0), outputRect, QStringLiteral("Council District 2"));
    const VulkanTextLayoutDebug activeThird = renderer.buildTranscriptOverlayLayoutForTesting(
        outputSize, clip, transcriptLayout(2), outputRect, QStringLiteral("Council District 2"));
    const VulkanTextLayoutDebug changedText = renderer.buildTranscriptOverlayLayoutForTesting(
        outputSize, clip, transcriptLayout(2, QStringLiteral("Council")), outputRect, QStringLiteral("Council District 2"));
    const VulkanTextLayoutDebug changedRepertoire = renderer.buildTranscriptOverlayLayoutForTesting(
        outputSize, clip, transcriptLayout(2, QStringLiteral("Concejo")), outputRect, QStringLiteral("Distrito número 2"));

    QVERIFY(activeFirst.valid);
    QVERIFY(activeThird.valid);
    QVERIFY(changedText.valid);
    QVERIFY(changedRepertoire.valid);
    QVERIFY2(activeFirst.layoutKey != activeThird.layoutKey,
             "active word changes must still invalidate transcript layout geometry");
    QVERIFY2(activeFirst.atlasKey == activeThird.atlasKey,
             "active word changes must reuse the transcript glyph atlas");
    QVERIFY2(activeThird.atlasKey == changedText.atlasKey,
             "ASCII transcript phrase changes must reuse the resident font atlas");
    QVERIFY2(activeThird.atlasKey != changedRepertoire.atlasKey,
             "new non-ASCII glyphs must invalidate the transcript glyph atlas");
}

void TestVulkanTextGeneration::transcriptOverlayKeepsFirstLineStableAcrossLineCounts()
{
    VulkanTextRenderer renderer;
    const QSize outputSize(1080, 1920);
    const QRectF outputRect(90.0, 830.0, 900.0, 262.0);
    TimelineClip clip = transcriptClip();
    clip.transcriptOverlay.showShadow = false;
    clip.transcriptOverlay.showSpeakerTitle = false;
    clip.transcriptOverlay.fontPointSize = 42;
    clip.transcriptOverlay.boxWidth = outputRect.width();
    clip.transcriptOverlay.boxHeight = outputRect.height();

    TranscriptOverlayLine line;
    line.words = QStringList{QStringLiteral("steady"), QStringLiteral("first"), QStringLiteral("line")};
    line.activeWord = 1;

    TranscriptOverlayLine secondLine;
    secondLine.words = QStringList{QStringLiteral("second"), QStringLiteral("line")};
    secondLine.activeWord = -1;

    TranscriptOverlayLayout oneLine;
    oneLine.lines = QVector<TranscriptOverlayLine>{line};
    TranscriptOverlayLayout twoLines;
    twoLines.lines = QVector<TranscriptOverlayLine>{line, secondLine};

    const VulkanTextLayoutDebug oneLineDebug = renderer.buildTranscriptOverlayLayoutForTesting(
        outputSize, clip, oneLine, outputRect, QString());
    const VulkanTextLayoutDebug twoLineDebug = renderer.buildTranscriptOverlayLayoutForTesting(
        outputSize, clip, twoLines, outputRect, QString());

    QVERIFY(oneLineDebug.valid);
    QVERIFY(twoLineDebug.valid);
    QVERIFY(!oneLineDebug.glyphRects.isEmpty());
    QVERIFY(!twoLineDebug.glyphRects.isEmpty());

    auto minGlyphTop = [](const QVector<QRectF>& rects) {
        qreal top = std::numeric_limits<qreal>::max();
        for (const QRectF& rect : rects) {
            top = qMin(top, rect.top());
        }
        return top;
    };

    QVERIFY2(std::abs(minGlyphTop(oneLineDebug.glyphRects) -
                      minGlyphTop(twoLineDebug.glyphRects)) < 1.0,
             "the first transcript line should not bounce vertically when a second line appears");
}

void TestVulkanTextGeneration::emptyInputsDoNotGenerateText()
{
    VulkanTextRenderer renderer;
    render_detail::SpeakerLabelOverlaySpec emptySpeaker;
    emptySpeaker.showName = true;
    emptySpeaker.showOrganization = true;
    QVERIFY(!renderer.buildSpeakerLabelLayoutForTesting(QSize(1080, 1920), emptySpeaker).valid);

    QVERIFY(!renderer.buildTranscriptOverlayLayoutForTesting(
        QSize(1080, 1920), transcriptClip(), TranscriptOverlayLayout{}, QRectF(0, 0, 900, 220), QString()).valid);
}

void TestVulkanTextGeneration::titlePreparationIsSharedForPreviewAndExportInputs()
{
    TimelineClip clip;
    clip.mediaType = ClipMediaType::Title;
    clip.startFrame = 100;
    clip.durationFrames = 120;
    clip.sourceDurationFrames = 120;

    TimelineClip::TitleKeyframe keyframe;
    keyframe.frame = 0;
    keyframe.text = QStringLiteral("Shared Vulkan Title");
    keyframe.fontSize = 80.0;
    keyframe.autoFitToOutput = true;
    keyframe.opacity = 0.8;
    keyframe.translationX = 12.0;
    keyframe.translationY = -20.0;
    keyframe.vulkan3DEnabled = true;
    keyframe.vulkan3DExtrudeEnabled = true;
    keyframe.vulkan3DExtrudeDepth = 12.0;
    clip.titleKeyframes.push_back(keyframe);

    PlaybackTimingContext timing;
    const QSize outputSize(1080, 1920);
    const qreal timelineFrame = 115.0;
    const qreal opacityMultiplier = 0.5;

    const EvaluatedTitle prepared = prepareRenderableTitleForVulkanText(
        clip,
        timelineFrame,
        timelineFrame,
        timing,
        opacityMultiplier,
        outputSize);
    const EvaluatedTitle manual = fitTitleToOutput(
        composeTitleWithOpacity(
            evaluateTitleAtTimelinePosition(clip, timelineFrame, timing),
            opacityMultiplier),
        outputSize);

    QVERIFY(prepared.valid);
    QCOMPARE(prepared.text, manual.text);
    QCOMPARE(prepared.x, manual.x);
    QCOMPARE(prepared.y, manual.y);
    QCOMPARE(prepared.fontFamily, manual.fontFamily);
    QCOMPARE(prepared.vulkan3DEnabled, manual.vulkan3DEnabled);
    QCOMPARE(prepared.vulkan3DExtrudeEnabled, manual.vulkan3DExtrudeEnabled);
    QCOMPARE(prepared.vulkan3DExtrudeDepth, manual.vulkan3DExtrudeDepth);
    QVERIFY(std::abs(prepared.opacity - 0.4) < 0.001);
    QCOMPARE(prepared.fontSize, manual.fontSize);

    clip.titleKeyframes[0].text = QStringLiteral("   ");
    const EvaluatedTitle blank = prepareRenderableTitleForVulkanText(
        clip,
        timelineFrame,
        timelineFrame,
        timing,
        1.0,
        outputSize);
    QVERIFY(!blank.valid);
}

void TestVulkanTextGeneration::titleTransformKeyframesDrivePreparedVulkanTitle()
{
    TimelineClip clip;
    clip.mediaType = ClipMediaType::Title;
    clip.startFrame = 30;
    clip.durationFrames = 120;
    clip.sourceDurationFrames = 120;

    TimelineClip::TitleKeyframe title;
    title.frame = 0;
    title.text = QStringLiteral("Transform Authority");
    title.fontSize = 64.0;
    title.translationX = 10.0;
    title.translationY = -12.0;
    clip.titleKeyframes.push_back(title);

    TimelineClip::TransformKeyframe transform;
    transform.frame = 0;
    transform.translationX = 35.0;
    transform.translationY = 18.0;
    transform.rotationX = 11.0;
    transform.rotationY = -7.0;
    transform.rotation = 4.0;
    transform.rotationZ = 2.0;
    transform.scaleX = 2.0;
    transform.scaleY = 2.0;
    transform.depth = 3.0;
    transform.scale3D = 1.25;
    transform.warpX = 0.2;
    transform.warpY = -0.1;
    transform.warpPerspective = 0.05;
    transform.surfaceMode = QStringLiteral("cylinder_y");
    transform.surfaceAmount = 1.5;
    transform.surfaceRadius = 2.0;
    transform.surfacePhase = 45.0;
    transform.surfaceSegments = 48.0;
    clip.transformKeyframes.push_back(transform);

    TimelineClip baselineClip = clip;
    baselineClip.transformKeyframes.clear();
    const PlaybackTimingContext timing;
    const QSize outputSize(1080, 1920);
    const qreal frame = 40.0;

    const EvaluatedTitle baseline = prepareRenderableTitleForVulkanText(
        baselineClip, frame, frame, timing, 1.0, outputSize);
    const EvaluatedTitle prepared = prepareRenderableTitleForVulkanText(
        clip, frame, frame, timing, 1.0, outputSize);

    QVERIFY(prepared.valid);
    QVERIFY(std::abs((prepared.x - baseline.x) - 35.0) < 0.001);
    QVERIFY(std::abs((prepared.y - baseline.y) - 18.0) < 0.001);
    QVERIFY(std::abs(prepared.fontSize - (baseline.fontSize * 2.0)) < 0.001);
    QVERIFY(prepared.vulkan3DEnabled);
    QVERIFY(std::abs((prepared.vulkan3DPitchDegrees - baseline.vulkan3DPitchDegrees) - 11.0) < 0.001);
    QVERIFY(std::abs((prepared.vulkan3DYawDegrees - baseline.vulkan3DYawDegrees) + 7.0) < 0.001);
    QVERIFY(std::abs((prepared.vulkan3DRollDegrees - baseline.vulkan3DRollDegrees) - 6.0) < 0.001);
    QVERIFY(std::abs((prepared.vulkan3DDepth - baseline.vulkan3DDepth) - 3.0) < 0.001);
    QVERIFY(std::abs(prepared.vulkan3DScale - (baseline.vulkan3DScale * 1.25)) < 0.001);
    QVERIFY(std::abs((prepared.warpX - baseline.warpX) - 0.2) < 0.001);
    QVERIFY(std::abs((prepared.warpY - baseline.warpY) + 0.1) < 0.001);
    QVERIFY(std::abs((prepared.warpPerspective - baseline.warpPerspective) - 0.05) < 0.001);
    QCOMPARE(prepared.surfaceMode, QStringLiteral("cylinder_y"));
    QVERIFY(std::abs(prepared.surfaceAmount - 1.5) < 0.001);
    QVERIFY(std::abs(prepared.surfaceRadius - 2.0) < 0.001);
    QVERIFY(std::abs(prepared.surfacePhase - 45.0) < 0.001);
    QVERIFY(std::abs(prepared.surfaceSegments - 48.0) < 0.001);
}

void TestVulkanTextGeneration::titleTransformKeyframesUsePlaybackTimingContext()
{
    TimelineClip clip;
    clip.mediaType = ClipMediaType::Title;
    clip.startFrame = 0;
    clip.durationFrames = 40;
    clip.sourceDurationFrames = 40;
    clip.effectSkipAwareTiming = false;
    clip.transformSkipAwareTiming = true;

    TimelineClip::TitleKeyframe title;
    title.frame = 0;
    title.text = QStringLiteral("Timed transform");
    title.fontSize = 64.0;
    title.translationX = 0.0;
    clip.titleKeyframes.push_back(title);

    TimelineClip::TransformKeyframe first;
    first.frame = 0;
    first.translationX = 0.0;
    first.linearInterpolation = true;
    TimelineClip::TransformKeyframe second = first;
    second.frame = 20;
    second.translationX = 200.0;
    clip.transformKeyframes = {first, second};

    PlaybackTimingContext timing;
    timing.playbackRanges = {
        ExportRangeSegment{0, 9},
        ExportRangeSegment{20, 29},
    };

    const QSize outputSize(1080, 1920);
    const qreal transportFrame = 7.0;
    const qreal visualFrame = transportFrame;
    const EvaluatedTitle baseline = prepareRenderableTitleForVulkanText(
        TimelineClip{clip},
        visualFrame,
        transportFrame,
        PlaybackTimingContext{},
        1.0,
        outputSize);
    const EvaluatedTitle prepared = prepareRenderableTitleForVulkanText(
        clip,
        visualFrame,
        transportFrame,
        timing,
        1.0,
        outputSize);

    QVERIFY(prepared.valid);
    QVERIFY(baseline.valid);
    QVERIFY(std::abs(prepared.x - baseline.x) > 60.0);
    QVERIFY(std::abs((prepared.x - baseline.x) - 70.0) < 0.001);
}

void TestVulkanTextGeneration::titleOcclusionPlanUsesExplicitRearMaskAndFrontZ()
{
    EvaluatedTitle title;
    title.valid = true;
    title.text = QStringLiteral("Orbit");
    title.vulkan3DDepth = 0.2;
    title.surfaceMode = QStringLiteral("cylinder_y");
    title.surfaceAmount = 1.0;

    const QVector<TitleOccluderCandidate> candidates{
        {QStringLiteral("lower-mask"), QRectF(0.2, 0.2, 0.6, 0.6), 600},
        {QStringLiteral("small-mask"), QRectF(0.4, 0.2, 0.2, 0.4), 700},
        {QStringLiteral("subject-mask"), QRectF(0.25, 0.1, 0.5, 0.8), 700},
        {QStringLiteral("above-title"), QRectF(0.1, 0.1, 0.8, 0.8), 950},
    };
    const QSize outputSize(1000, 1000);
    const TitleOcclusionPlan plan =
        resolveTitleOcclusionPlan(title, 900, candidates, outputSize);

    QVERIFY(plan.split);
    QCOMPARE(plan.occluderClipId, QStringLiteral("subject-mask"));
    QCOMPARE(plan.rearZ, 699);
    QCOMPARE(plan.maskZ, 700);
    QCOMPARE(plan.frontZ, 900);
    QVERIFY(plan.title.vulkan3DSubjectDepthSplit);
    QVERIFY(titleUsesSubjectDepthSplit(plan.title));
    QCOMPARE(plan.title.vulkan3DDepth, title.vulkan3DDepth);

    QVector<TitleOccluderCandidate> changedBounds = candidates;
    changedBounds[2].normalizedBounds = QRectF(0.0, 0.1, 0.95, 0.8);
    const TitleOcclusionPlan changedBoundsPlan =
        resolveTitleOcclusionPlan(title, 900, changedBounds, outputSize);
    QVERIFY(changedBoundsPlan.split);
    QCOMPARE(changedBoundsPlan.occluderClipId, plan.occluderClipId);
    QCOMPARE(changedBoundsPlan.title.vulkan3DDepth, title.vulkan3DDepth);
    QCOMPARE(changedBoundsPlan.title.x, title.x);
    QCOMPARE(changedBoundsPlan.title.y, title.y);

    title.surfaceMode = QStringLiteral("flat");
    const TitleOcclusionPlan flatPlan =
        resolveTitleOcclusionPlan(title, 900, candidates, outputSize);
    QVERIFY(!flatPlan.split);
    QVERIFY(flatPlan.occluderClipId.isEmpty());
    QCOMPARE(flatPlan.rearZ, 900);
    QCOMPARE(flatPlan.frontZ, 900);

    title.surfaceMode = QStringLiteral("cylinder_y");
    title.y = -440.0;
    const TitleOcclusionPlan separatedPlan =
        resolveTitleOcclusionPlan(title, 900, candidates, outputSize);
    QVERIFY(!separatedPlan.split);
    QVERIFY(separatedPlan.occluderClipId.isEmpty());
}

void TestVulkanTextGeneration::subtitleTransformKeyframesDriveOverlayRect()
{
    TimelineClip clip = transcriptClip();
    clip.mediaType = ClipMediaType::Title;
    clip.clipRole = ClipRole::TranscriptSubtitle;
    clip.startFrame = 100;
    clip.durationFrames = 80;
    clip.transcriptOverlay.useManualPlacement = true;
    clip.transcriptOverlay.placement.translationX = 1.0;
    clip.transcriptOverlay.placement.translationY = 1.0;
    clip.transcriptOverlay.boxWidth = 400.0;
    clip.transcriptOverlay.boxHeight = 120.0;

    TimelineClip::TransformKeyframe transform;
    transform.frame = 0;
    transform.translationX = 90.0;
    transform.translationY = -45.0;
    transform.scaleX = 1.5;
    transform.scaleY = 0.5;
    clip.transformKeyframes.push_back(transform);

    const QSize outputSize(1000, 800);
    const QRectF rect = transcriptOverlayRectInOutputSpace(
        clip, outputSize, QString(), {}, 0);

    QCOMPARE(rect.width(), 600.0);
    QCOMPARE(rect.height(), 60.0);
    QCOMPARE(rect.center(), QPointF(590.0, 355.0));
}

void TestVulkanTextGeneration::genericSurfaceWarpEngineMapsCylinderAndFlat()
{
    const QVector3D point(0.5f, 0.25f, 0.0f);
    jcut::warp3d::SurfaceWarp flat;
    flat.mode = QStringLiteral("flat");
    flat.amount = 4.0;
    QCOMPARE(jcut::warp3d::applySurfaceWarp(point, flat), point);

    jcut::warp3d::SurfaceWarp cylinder;
    cylinder.mode = QStringLiteral("cylinder_y");
    cylinder.amount = 1.0;
    cylinder.radius = 1.0;
    cylinder.phaseDegrees = 0.0;
    const QVector3D warped = jcut::warp3d::applySurfaceWarp(point, cylinder);
    QVERIFY(std::abs(warped.x() - std::sin(0.5)) < 0.001);
    QCOMPARE(warped.y(), point.y());
    QVERIFY(std::abs(warped.z() - (std::cos(0.5) - 1.0)) < 0.001);

    const QVector3D raisedPoint(0.5f, 0.25f, 0.2f);
    const QVector3D raised =
        jcut::warp3d::applySurfaceWarp(raisedPoint, cylinder);
    QVERIFY(std::abs(raised.x() - (std::sin(0.5) * 1.2)) < 0.001);
    QVERIFY(std::abs(raised.z() - ((std::cos(0.5) * 1.2) - 1.0)) < 0.001);

    cylinder.phaseDegrees = 360.0;
    const QVector3D spun = jcut::warp3d::applySurfaceWarp(point, cylinder);
    QVERIFY(std::abs(spun.x() - warped.x()) < 0.001);
    QVERIFY(std::abs(spun.y() - warped.y()) < 0.001);
    QVERIFY(std::abs(spun.z() - warped.z()) < 0.001);
}

void TestVulkanTextGeneration::skipAwareTitleUsesTransportClockExactlyOnce()
{
    TimelineClip clip;
    clip.mediaType = ClipMediaType::Title;
    clip.startFrame = 0;
    clip.durationFrames = 50;
    clip.sourceDurationFrames = 50;
    clip.effectSkipAwareTiming = true;

    TimelineClip::TitleKeyframe first;
    first.frame = 0;
    first.text = QStringLiteral("Boundary title");
    first.fontSize = 64.0;
    first.translationX = 0.0;
    first.linearInterpolation = true;
    TimelineClip::TitleKeyframe second = first;
    second.frame = 20;
    second.translationX = 200.0;
    clip.titleKeyframes = {first, second};

    PlaybackTimingContext timing;
    timing.playbackRanges = {
        ExportRangeSegment{0, 9},
        ExportRangeSegment{20, 29},
    };
    timing.frameTransitionMode =
        PlaybackFrameTransitionMode::SmoothStepSpeedThrough;
    timing.frameCrossfadeFrames = 4;

    const qreal transportFrame = 7.0;
    const qreal visualFrame =
        playbackVisualTimelineFramePosition(transportFrame, timing);
    QVERIFY(std::abs(visualFrame - transportFrame) > 0.001);

    const QSize outputSize(1080, 1920);
    const EvaluatedTitle prepared = prepareRenderableTitleForVulkanText(
        clip, visualFrame, transportFrame, timing, 1.0, outputSize);
    const EvaluatedTitle expected = fitTitleToOutput(
        evaluateTitleAtTimelinePosition(clip, transportFrame, timing),
        outputSize);
    const EvaluatedTitle doubleProjected = fitTitleToOutput(
        evaluateTitleAtTimelinePosition(clip, visualFrame, timing),
        outputSize);

    QVERIFY(prepared.valid);
    QVERIFY(std::abs(prepared.x - expected.x) < 0.001);
    QVERIFY(std::abs(prepared.x - doubleProjected.x) > 0.001);
}

void TestVulkanTextGeneration::titleContourMeshHasFrontBackSideAndBevelGeometry()
{
    TitleMeshExtrusionOptions options;
    options.fontFamily = kDefaultFontFamily;
    options.bold = true;
    options.pixelHeight = 96;
    options.depth = 0.35;
    options.bevelScale = 0.8;
    QString error;
    const QVector<TitleMeshVertex> mesh = buildExtrudedTitleMesh(QStringLiteral("O8"), options, &error);
    QVERIFY2(!mesh.isEmpty(), qPrintable(error));
    QCOMPARE(mesh.size() % 3, 0);
    bool front = false, back = false, side = false, bevel = false;
    bool hasBoundaryCoverage = false;
    bool hasInteriorTriangleEdge = false;
    bool sideWallHasMultipleCoverageEdges = false;
    bool frontCapRole = false, backCapRole = false, wallRole = false;
    for (const TitleMeshVertex& vertex : mesh) {
        front = front || vertex.normal.z() > 0.99f;
        back = back || vertex.normal.z() < -0.99f;
        side = side || std::abs(vertex.normal.z()) < 0.05f;
        bevel = bevel || (std::abs(vertex.normal.z()) > 0.1f && std::abs(vertex.normal.z()) < 0.99f);
        frontCapRole = frontCapRole || vertex.faceRole > 0.5f;
        backCapRole = backCapRole || vertex.faceRole < -0.5f;
        wallRole = wallRole || std::abs(vertex.faceRole) < 0.5f;
        hasBoundaryCoverage = hasBoundaryCoverage ||
            vertex.edgeMask.x() > 0.5f || vertex.edgeMask.y() > 0.5f || vertex.edgeMask.z() > 0.5f;
        hasInteriorTriangleEdge = hasInteriorTriangleEdge ||
            vertex.edgeMask.x() < 0.5f || vertex.edgeMask.y() < 0.5f || vertex.edgeMask.z() < 0.5f;
        if (std::abs(vertex.normal.z()) < 0.99f) {
            const int coverageEdges = (vertex.edgeMask.x() > 0.5f ? 1 : 0) +
                (vertex.edgeMask.y() > 0.5f ? 1 : 0) +
                (vertex.edgeMask.z() > 0.5f ? 1 : 0);
            if (coverageEdges > 1) {
                sideWallHasMultipleCoverageEdges = true;
            }
        }
    }
    QVERIFY(front);
    QVERIFY(back);
    QVERIFY(side);
    QVERIFY(bevel);
    QVERIFY2(frontCapRole && backCapRole && wallRole,
             "title mesh vertices must retain cap and wall roles for deterministic painter ordering");
    QVERIFY2(hasBoundaryCoverage,
             "extruded title meshes should mark true silhouette/outline edges for analytic antialiasing");
    QVERIFY2(hasInteriorTriangleEdge,
             "extruded title meshes should not antialias every triangulation edge as a visible seam");
    QVERIFY2(!sideWallHasMultipleCoverageEdges,
             "extruded title side walls should not expose contour segment joins or diagonals as antialias seams");

    const QVector<TitleMeshVertex> multiline =
        buildExtrudedTitleMesh(QStringLiteral("A\nA"), options, &error);
    QVERIFY2(!multiline.isEmpty(), qPrintable(error));

    const QVector<TitleMeshVertex> upright =
        buildExtrudedTitleMesh(QStringLiteral("L"), options, &error);
    QVERIFY2(!upright.isEmpty(), qPrintable(error));
    qreal frontY = 0.0;
    int frontCount = 0;
    for (const TitleMeshVertex& vertex : upright) {
        if (vertex.normal.z() > 0.99f) {
            frontY += vertex.position.y();
            ++frontCount;
        }
    }
    QVERIFY(frontCount > 0);
    QVERIFY2(frontY / frontCount > 0.0,
             "screen-space mesh orientation must keep the foot of L below its stem");

    TitleMeshExtrusionOptions highQuality = options;
    highQuality.pixelHeight = 192;
    highQuality.depth = 0.42;
    highQuality.bevelScale = 1.0;
    const QVector<TitleMeshVertex> complex =
        buildExtrudedTitleMesh(QStringLiteral("Queen 8&g"), highQuality, &error);
    QVERIFY2(!complex.isEmpty(), qPrintable(error));
    QCOMPARE(complex.size() % 3, 0);
    QVERIFY2(complex.size() > 900,
             "curved professional title glyphs should retain enough tessellation density for smooth extrusion");
    for (int i = 0; i + 2 < complex.size(); i += 3) {
        const TitleMeshVertex& a = complex.at(i);
        const TitleMeshVertex& b = complex.at(i + 1);
        const TitleMeshVertex& c = complex.at(i + 2);
        QVERIFY(std::isfinite(a.position.x()));
        QVERIFY(std::isfinite(a.position.y()));
        QVERIFY(std::isfinite(a.position.z()));
        QVERIFY(std::isfinite(b.position.x()));
        QVERIFY(std::isfinite(b.position.y()));
        QVERIFY(std::isfinite(b.position.z()));
        QVERIFY(std::isfinite(c.position.x()));
        QVERIFY(std::isfinite(c.position.y()));
        QVERIFY(std::isfinite(c.position.z()));
        const QVector3D triangleNormal =
            QVector3D::crossProduct(b.position - a.position, c.position - a.position);
        QVERIFY2(triangleNormal.lengthSquared() > 1e-10f,
                 "extruded title meshes must not contain degenerate triangles");
        for (const TitleMeshVertex& vertex : {a, b, c}) {
            QVERIFY2(vertex.normal.lengthSquared() > 0.70f &&
                         vertex.normal.lengthSquared() < 1.30f,
                     "extruded title mesh normals should stay normalized for stable lighting");
            QVERIFY2(vertex.barycentric.x() + vertex.barycentric.y() + vertex.barycentric.z() > 0.99f &&
                         vertex.barycentric.x() + vertex.barycentric.y() + vertex.barycentric.z() < 1.01f,
                     "extruded title mesh vertices should carry barycentric coverage coordinates");
        }
    }
}

void TestVulkanTextGeneration::neutralTitleProjectionMatchesQtVulkanMvp()
{
    constexpr int width = 640;
    constexpr int height = 360;
    constexpr float cameraDistance = 5.2f;
    constexpr float fovDegrees = 43.0f;
    const QRectF rect(95.0, 74.0, 218.0, 82.0);
    const QPointF titleCenter(331.0, 193.0);
    const qreal aspect =
        static_cast<qreal>(width) / static_cast<qreal>(height);
    const qreal halfViewHeight =
        std::tan((fovDegrees * M_PI / 180.0) * 0.5) *
        cameraDistance;
    const qreal halfViewWidth = halfViewHeight * aspect;
    const auto screenToWorld = [&](const QPointF& point) {
        return QVector3D(
            static_cast<float>(
                ((2.0 * point.x() / width) - 1.0) *
                halfViewWidth),
            static_cast<float>(
                ((2.0 * point.y() / height) - 1.0) *
                halfViewHeight),
            0.0f);
    };
    const QVector3D centerWorld =
        screenToWorld(titleCenter);
    const QPointF localCenter =
        rect.center() - titleCenter;
    const QVector3D localWorld(
        static_cast<float>(
            (localCenter.x() / width) * 2.0 *
            halfViewWidth),
        static_cast<float>(
            (localCenter.y() / height) * 2.0 *
            halfViewHeight),
        0.0f);

    jcut::Title3DProjectionCore projection;
    projection.enabled = true;
    projection.yawDegrees = 37.0;
    projection.pitchDegrees = -19.0;
    projection.rollDegrees = 11.0;
    projection.depth = 0.85;
    projection.scale = 1.27;

    QMatrix4x4 qtProjection;
    qtProjection.perspective(
        fovDegrees,
        static_cast<float>(aspect),
        0.1f,
        32.0f);
    QMatrix4x4 view;
    view.lookAt(
        QVector3D(0.0f, 0.0f, cameraDistance),
        QVector3D(0.0f, 0.0f, 0.0f),
        QVector3D(0.0f, 1.0f, 0.0f));
    QMatrix4x4 model;
    model.translate(centerWorld);
    model.rotate(
        static_cast<float>(projection.yawDegrees),
        0.0f,
        1.0f,
        0.0f);
    model.rotate(
        static_cast<float>(projection.pitchDegrees),
        1.0f,
        0.0f,
        0.0f);
    model.rotate(
        static_cast<float>(projection.rollDegrees),
        0.0f,
        0.0f,
        1.0f);
    model.translate(
        localWorld.x(),
        localWorld.y(),
        static_cast<float>(projection.depth));
    model.scale(
        static_cast<float>(
            (rect.width() / width) *
            halfViewWidth *
            projection.scale),
        static_cast<float>(
            (rect.height() / height) *
            halfViewHeight *
            projection.scale),
        1.0f);
    const QMatrix4x4 mvp =
        qtProjection * view * model;

    for (const auto& corner : {
             std::pair{-1.0, -1.0},
             std::pair{1.0, -1.0},
             std::pair{-1.0, 1.0},
             std::pair{1.0, 1.0}}) {
        const QVector4D clip =
            mvp * QVector4D(
                      static_cast<float>(corner.first),
                      static_cast<float>(corner.second),
                      0.0f,
                      1.0f);
        QVERIFY(std::abs(clip.w()) > 0.0001f);
        const double expectedX =
            (clip.x() / clip.w() + 1.0) *
            width * 0.5;
        const double expectedY =
            (clip.y() / clip.w() + 1.0) *
            height * 0.5;
        const double sourceX =
            corner.first < 0.0 ? rect.left() : rect.right();
        const double sourceY =
            corner.second < 0.0 ? rect.top() : rect.bottom();
        const jcut::TitleProjectedPointCore actual =
            jcut::projectTitle3DPointCore(
                sourceX,
                sourceY,
                rect.center().x(),
                rect.center().y(),
                titleCenter.x(),
                titleCenter.y(),
                width,
                height,
                projection);
        QVERIFY(actual.valid);
        QVERIFY2(
            std::abs(actual.x - expectedX) < 0.001,
            "neutral title X projection diverged from Qt's Vulkan MVP");
        QVERIFY2(
            std::abs(actual.y - expectedY) < 0.001,
            "neutral title Y projection diverged from Qt's Vulkan MVP");
    }

    projection.enabled = false;
    const auto identity = jcut::projectTitle3DPointCore(
        17.25,
        28.5,
        rect.center().x(),
        rect.center().y(),
        titleCenter.x(),
        titleCenter.y(),
        width,
        height,
        projection);
    QVERIFY(identity.valid);
    QCOMPARE(identity.x, 17.25);
    QCOMPARE(identity.y, 28.5);
}

void TestVulkanTextGeneration::title3DProjectionIsInvariantUnderPreviewZoomMapping()
{
    constexpr int outputWidth = 1080;
    constexpr int outputHeight = 1920;
    const QRectF glyphRect(308.0, 1320.0, 426.0, 96.0);
    const QPointF titleCenter(540.0, 1380.0);

    jcut::Title3DProjectionCore projection;
    projection.enabled = true;
    projection.yawDegrees = -34.0;
    projection.pitchDegrees = 9.0;
    projection.rollDegrees = 4.0;
    projection.depth = 0.35;
    projection.scale = 1.0;

    const auto projectedOutput =
        jcut::projectTitle3DPointCore(
            glyphRect.right(),
            glyphRect.bottom(),
            glyphRect.center().x(),
            glyphRect.center().y(),
            titleCenter.x(),
            titleCenter.y(),
            outputWidth,
            outputHeight,
            projection);
    QVERIFY(projectedOutput.valid);

    const jcut::TitlePreviewTargetCore fitTarget{48.0, 24.0, 405.0, 720.0};
    const jcut::TitlePreviewTargetCore zoomedTarget{-154.5, -336.0, 810.0, 1440.0};
    const auto fitPoint =
        jcut::projectTitle3DPointToPreviewTargetCore(
            glyphRect.right(),
            glyphRect.bottom(),
            glyphRect.center().x(),
            glyphRect.center().y(),
            titleCenter.x(),
            titleCenter.y(),
            outputWidth,
            outputHeight,
            projection,
            fitTarget);
    const auto zoomedPoint =
        jcut::projectTitle3DPointToPreviewTargetCore(
            glyphRect.right(),
            glyphRect.bottom(),
            glyphRect.center().x(),
            glyphRect.center().y(),
            titleCenter.x(),
            titleCenter.y(),
            outputWidth,
            outputHeight,
            projection,
            zoomedTarget);
    QVERIFY(fitPoint.valid);
    QVERIFY(zoomedPoint.valid);

    const auto recoverOutput = [&](const jcut::TitleProjectedPointCore& point,
                                   const jcut::TitlePreviewTargetCore& target) {
        return QPointF(
            ((point.x - target.x) / target.width) * outputWidth,
            ((point.y - target.y) / target.height) * outputHeight);
    };
    const QPointF recoveredFit = recoverOutput(fitPoint, fitTarget);
    const QPointF recoveredZoomed = recoverOutput(zoomedPoint, zoomedTarget);

    QVERIFY(std::abs(recoveredFit.x() - projectedOutput.x) < 0.001);
    QVERIFY(std::abs(recoveredFit.y() - projectedOutput.y) < 0.001);
    QVERIFY(std::abs(recoveredZoomed.x() - projectedOutput.x) < 0.001);
    QVERIFY(std::abs(recoveredZoomed.y() - projectedOutput.y) < 0.001);
    QVERIFY(std::abs(recoveredFit.x() - recoveredZoomed.x()) < 0.001);
    QVERIFY(std::abs(recoveredFit.y() - recoveredZoomed.y()) < 0.001);
}

void TestVulkanTextGeneration::extrudedTitleMeshDoesNotInventCameraTilt()
{
    QFile source(QStringLiteral(JCUT_SOURCE_DIR "/vulkan_text_renderer.cpp"));
    QVERIFY2(source.open(QIODevice::ReadOnly), "vulkan_text_renderer.cpp must be readable");
    const QString text = QString::fromUtf8(source.readAll());
    QVERIFY2(!text.contains(QStringLiteral("meshTitle.vulkan3DYawDegrees = -32.0")),
             "zero title yaw must stay zero; Transform is the only title pose authority");
    QVERIFY2(!text.contains(QStringLiteral("meshTitle.vulkan3DPitchDegrees = 8.0")),
             "zero title pitch must stay zero; Transform is the only title pose authority");
    QVERIFY2(!text.contains(QStringLiteral("readable default")),
             "extrusion readability must not be implemented as hidden camera tilt");
    QVERIFY2(text.contains(QStringLiteral("title.fontSize * 4.0 * meshQuality")),
             "3D title mesh quality should improve source tessellation before considering global MSAA");
    QVERIFY2(text.contains(QStringLiteral("QString::number(meshQuality, 'f', 2)")),
             "mesh quality must be part of the title mesh cache key");
    QVERIFY2(text.contains(QStringLiteral("subdividedTitleMeshForSurfaceWarp")),
             "straight glyph strokes must be subdivided before cylinder/surface warps");
    QVERIFY2(text.contains(QStringLiteral("kMaxSurfaceWarpTitleVertices")) &&
                 text.contains(QStringLiteral("kMaxSurfaceWarpSubdivisionDepth")) &&
                 text.contains(QStringLiteral("vertexBudget")),
             "surface-warp tessellation must be bounded so a title cannot make live preview lose the GPU");
}

void TestVulkanTextGeneration::titleMeshCacheIsBoundedAndFrameSlotSafe()
{
    QFile header(QStringLiteral(JCUT_SOURCE_DIR "/vulkan_text_renderer.h"));
    QFile source(QStringLiteral(JCUT_SOURCE_DIR "/vulkan_text_renderer.cpp"));
    QVERIFY2(header.open(QIODevice::ReadOnly), "vulkan_text_renderer.h must be readable");
    QVERIFY2(source.open(QIODevice::ReadOnly), "vulkan_text_renderer.cpp must be readable");
    const QString headerText = QString::fromUtf8(header.readAll());
    const QString sourceText = QString::fromUtf8(source.readAll());

    QVERIFY2(sourceText.contains(QStringLiteral("kMaxResidentTitleMeshBuffers")) &&
                 sourceText.contains(QStringLiteral("kMaxResidentTitleMeshBytes")) &&
                 sourceText.contains(QStringLiteral("pruneTitleMeshBuffersForCurrentFrameSlot")),
             "animated title meshes need explicit resident entry and byte limits");
    QVERIFY2(headerText.contains(QStringLiteral("lastUseFrameSlot")) &&
                 headerText.contains(QStringLiteral("lastUseFrameGeneration")) &&
                 sourceText.contains(QStringLiteral(
                     "it->lastUseFrameGeneration >= m_titleMeshFrameGeneration")),
             "mesh eviction must only reclaim allocations from a completed frame-slot generation");
    QVERIFY2(headerText.contains(QStringLiteral("VulkanTitleMeshCacheStats")) &&
                 sourceText.contains(QStringLiteral("titleMeshCacheStats() const")),
             "mesh cache occupancy and rebuild activity must be observable");
    QVERIFY2(sourceText.contains(QStringLiteral("canonicalTitleMeshWarp")) &&
                 sourceText.contains(QStringLiteral("titleMeshDepthPassShaderMode")) &&
                 !sourceText.contains(QStringLiteral("preparedBehindVertexCount")),
             "paired subject-depth title passes must share canonical GPU geometry and split in the shader");
    QVERIFY2(sourceText.contains(QStringLiteral(
                 "vkCmdDraw(commandBuffer, vertexCount, 1, firstVertex, 0)")) &&
                 sourceText.contains(QStringLiteral("drawVertexCount")),
             "shared title meshes must draw the canonical buffer through the requested shader pass");
    QVERIFY2(!sourceText.contains(QStringLiteral(
                 "QString::number(static_cast<int>(depthPass))")),
             "depth-pass identity must not duplicate otherwise identical title meshes");

    const qsizetype drawMeshStart = sourceText.indexOf(
        QStringLiteral("bool VulkanTextRenderer::drawTitleMesh"));
    const qsizetype drawBackgroundStart = sourceText.indexOf(
        QStringLiteral("bool VulkanTextRenderer::drawTitleSurfaceBackground"),
        drawMeshStart);
    QVERIFY(drawMeshStart >= 0 && drawBackgroundStart > drawMeshStart);
    const QString drawMeshSource = sourceText.mid(
        drawMeshStart, drawBackgroundStart - drawMeshStart);
    const qsizetype meshKeyStart = drawMeshSource.indexOf(
        QStringLiteral("const QString meshBufferKey"));
    const qsizetype meshLookupStart = drawMeshSource.indexOf(
        QStringLiteral("m_titleMeshBuffers.find(meshBufferKey)"), meshKeyStart);
    QVERIFY(meshKeyStart >= 0 && meshLookupStart > meshKeyStart);
    const QString meshKeySource = drawMeshSource.mid(
        meshKeyStart, meshLookupStart - meshKeyStart);
    QVERIFY2(!meshKeySource.contains(QStringLiteral("phaseDegrees")) &&
                 !meshKeySource.contains(QStringLiteral("surfaceWarp.amount")) &&
                 !meshKeySource.contains(QStringLiteral("surfaceWarp.radius")) &&
                 !meshKeySource.contains(QStringLiteral("vulkan3DYawDegrees")) &&
                 !meshKeySource.contains(QStringLiteral("vulkan3DPitchDegrees")) &&
                 !meshKeySource.contains(QStringLiteral("vulkan3DRollDegrees")) &&
                 !meshKeySource.contains(QStringLiteral("depthPass")),
             "per-frame phase, pose, and compositing pass must not enter the title mesh cache key");

    const QString drawBackgroundSource = sourceText.mid(drawBackgroundStart);
    const qsizetype backgroundKeyStart = drawBackgroundSource.indexOf(
        QStringLiteral("const QString meshBufferKey"));
    const qsizetype backgroundLookupStart = drawBackgroundSource.indexOf(
        QStringLiteral("m_titleMeshBuffers.find(meshBufferKey)"), backgroundKeyStart);
    QVERIFY(backgroundKeyStart >= 0 && backgroundLookupStart > backgroundKeyStart);
    const QString backgroundKeySource = drawBackgroundSource.mid(
        backgroundKeyStart, backgroundLookupStart - backgroundKeyStart);
    QVERIFY2(!backgroundKeySource.contains(QStringLiteral("phaseDegrees")) &&
                 !backgroundKeySource.contains(QStringLiteral("surfaceWarp.amount")) &&
                 !backgroundKeySource.contains(QStringLiteral("surfaceWarp.radius")) &&
                 !backgroundKeySource.contains(QStringLiteral("vulkan3DYawDegrees")) &&
                 !backgroundKeySource.contains(QStringLiteral("vulkan3DPitchDegrees")) &&
                 !backgroundKeySource.contains(QStringLiteral("vulkan3DRollDegrees")) &&
                 !backgroundKeySource.contains(QStringLiteral("depthPass")),
             "per-frame phase, pose, and compositing pass must not enter the 360-degree background mesh cache key");
}

void TestVulkanTextGeneration::titleBackgroundUsesInkBoundsAndSurfaceMesh()
{
    QFile source(QStringLiteral(JCUT_SOURCE_DIR "/vulkan_text_renderer.cpp"));
    QVERIFY2(source.open(QIODevice::ReadOnly), "vulkan_text_renderer.cpp must be readable");
    const QString text = QString::fromUtf8(source.readAll());
    QVERIFY2(text.contains(QStringLiteral("QRectF inkBounds")),
             "title background fit should be derived from actual glyph ink bounds");
    QVERIFY2(text.contains(QStringLiteral("panelContentRect = inkBounds.isNull() ? contentRect : inkBounds")),
             "title background should fall back to metrics only when no glyph ink exists");
    QVERIFY2(text.contains(QStringLiteral("drawTitleSurfaceBackground")),
             "surface-warped title backgrounds should use the shared surface mesh path");
    QVERIFY2(text.contains(QStringLiteral("titleSurfaceRectMesh")),
             "surface-warped title backgrounds should be subdivided, not drawn as one flat panel");
    QVERIFY2(!text.contains(QStringLiteral("background.materialStyle == 5")),
             "local/logo style title backgrounds must not bypass the shared surface warp engine");
    QVERIFY2(text.contains(QStringLiteral("qBound(0, background.materialStyle, 5)")),
             "surface-warped title backgrounds should preserve the selected material style");
    QVERIFY2(text.contains(QStringLiteral("push.extra[0]")),
            "surface-warped title backgrounds should pass roll separately from atlas UVs");
    QVERIFY2(text.contains(QStringLiteral("push.extra[1]")) &&
                 text.contains(QStringLiteral("surfaceBrightness")),
             "warped title brightness must be explicit in the title UI/model and passed to the mesh shader");
    QVERIFY2(text.contains(QStringLiteral("m_titleMeshBuffers.find(meshBufferKey)")) &&
                 text.contains(QStringLiteral("TitleMeshBufferEntry* meshBuffer")),
             "surface-warped title text and backgrounds need separate keyed mesh buffers so one draw cannot overwrite another");
    QVERIFY2(text.contains(QStringLiteral("shadowMeshDrawn")) &&
                 text.contains(QStringLiteral("QPointF(title.dropShadowOffsetX")) &&
                 text.contains(QStringLiteral("colorOverride")) &&
                 text.contains(QStringLiteral("if (shadowMeshDrawn && !glyph.extrudable) continue;")),
             "surface-warped 3D title shadows must use the same mesh/projection path as the title instead of stale flat glyph quads");
    QVERIFY2(text.contains(QStringLiteral("titleMeshDepthPassShaderMode")) &&
                 text.contains(QStringLiteral("TitleDepthPass::BehindSubject")) &&
                 text.contains(QStringLiteral("TitleDepthPass::InFrontOfSubject")),
             "surface-warped title meshes must expose shader front/back passes so a linked foreground mask can occlude the receding cylinder side");
    QVERIFY2(text.contains(QStringLiteral("depthPassOpacityMultiplier")) &&
                 text.contains(QStringLiteral("depthPassOpacityMultiplier = 1.0")) &&
                 !text.contains(QStringLiteral("TitleDepthPass::BehindSubject ? 0.38 : 1.0")),
             "depth splitting must only change compositing order, not the title's authored opacity");
    QVERIFY2(text.contains(QStringLiteral(
                 "if (depthPass == TitleDepthPass::BehindSubject)")) &&
                 text.contains(QStringLiteral("push.extra[2] = forwardFacing")) &&
                 !text.contains(QStringLiteral("? -forwardFacing")),
             "a 360-degree backing must omit its rear-facing half instead of "
             "flashing it through the behind-subject pass");
    const qsizetype titleMeshDraw = text.indexOf(QStringLiteral(
        "const bool meshDrawn = contourMeshRequired"));
    const qsizetype foregroundLogoDraw = text.indexOf(QStringLiteral(
        "Logos are authored as foreground title elements"));
    QVERIFY2(titleMeshDraw >= 0 && foregroundLogoDraw > titleMeshDraw,
             "the title logo must be submitted after the glyph mesh so text "
             "cannot paint over it at the cylinder seam");
    QVERIFY2(text.contains(QStringLiteral("const bool foregroundImageBackground =")) &&
                 text.contains(QStringLiteral(
                     "foregroundImageBackground &&\n"
                     "        depthPass == TitleDepthPass::BehindSubject")) &&
                 text.contains(QStringLiteral(
                     "} else if (foregroundImageBackground) {")) &&
                 text.contains(QStringLiteral("push.extra[3] = 0.0f")),
             "the title image must be omitted from the rear pass and drawn "
             "without subject-depth clipping above both backing passes");

    QFile fragmentShader(QStringLiteral(JCUT_SOURCE_DIR "/shaders/vulkan/title_mesh.frag"));
    QVERIFY2(fragmentShader.open(QIODevice::ReadOnly), "title_mesh.frag must be readable");
    const QString fragment = QString::fromUtf8(fragmentShader.readAll());
    QFile vertexShader(QStringLiteral(JCUT_SOURCE_DIR "/shaders/vulkan/title_mesh.vert"));
    QVERIFY2(vertexShader.open(QIODevice::ReadOnly), "title_mesh.vert must be readable");
    const QString vertex = QString::fromUtf8(vertexShader.readAll());
    QVERIFY2(vertex.contains(QStringLiteral("vSubjectDepth = 5.2 - gl_Position.w")) &&
                 vertex.contains(QStringLiteral("surfaceMode == 1")) &&
                 vertex.contains(QStringLiteral("warpPoint")) &&
                 vertex.contains(QStringLiteral("pc.u_mesh.w")),
             "animated cylinder phase, amount, radius, and subject-depth classification must execute in the mesh shader");
    QVERIFY2(fragment.contains(QStringLiteral("vSubjectDepth")) &&
                 fragment.contains(QStringLiteral("pc.u_extra.w")) &&
                 fragment.contains(QStringLiteral("discard")),
             "title front/back and reverse-facing rejection must not rebuild CPU meshes per animation frame");
    QVERIFY2(fragment.contains(QStringLiteral("texture(u_glyphAtlas, vTexCoord)")),
             "the shared title surface mesh shader must sample the atlas for textured backgrounds");
    QVERIFY2(fragment.contains(QStringLiteral("style == 5")),
             "local/logo style backgrounds should render through the shared title surface mesh shader");
    QVERIFY2(text.contains(QStringLiteral("const bool fullCylinderBackground =")) &&
                 text.contains(QStringLiteral(
                     "(fullCylinderBackground ? 10.0f : 0.0f)")),
             "a local logo must not inherit the normalized full-cylinder mesh "
             "mode from the title backing");
    QVERIFY2(fragment.contains(QStringLiteral("fwidth(vBarycentric)")),
             "surface-warped title mesh edges should use derivative-based analytic antialiasing");
    QVERIFY2(fragment.contains(QStringLiteral("boundaryCoverage()")),
             "title mesh shader should centralize boundary coverage for text and background meshes");
    QVERIFY2(fragment.contains(QStringLiteral("warpBrightness")) &&
                 fragment.contains(QStringLiteral("const float specular")) &&
                 fragment.contains(QStringLiteral("const float rim")),
             "warped title meshes should expose brightness control and use rotating specular and rim highlights");
    QVERIFY2(text.contains(QStringLiteral("if (extrusionMeshRequired && !meshDrawn)")) &&
                 !text.contains(QStringLiteral("Build a continuous sidewall")),
             "requested 3D extrusion must fail closed instead of silently downgrading to offset 2D glyph copies");
}

void TestVulkanTextGeneration::titleImageAfterTextFitsConfiguredArcWithAngularPadding()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString imagePath = directory.filePath(QStringLiteral("banner.png"));
    QImage image(320, 120, QImage::Format_RGBA8888);
    image.fill(QColor(QStringLiteral("#ff1744")));
    QVERIFY(image.save(imagePath));

    EvaluatedTitle title;
    title.valid = true;
    title.text = QStringLiteral("Tech Unity");
    title.fontSize = 72.0;
    title.dropShadowEnabled = false;
    title.logoPath = imagePath;
    title.logoAfterTextArcFit = true;
    title.logoArcPaddingDegrees = 10.0;
    title.logoScale = 0.7;
    title.surfaceMode = QStringLiteral("cylinder_y");
    title.surfaceAmount = M_PI;
    title.surfaceRadius = 1.0;

    VulkanTextRenderer renderer;
    const VulkanTextLayoutDebug layout =
        renderer.buildTitleLayoutForTesting(QSize(1920, 1080), title);
    QVERIFY(layout.valid);
    QCOMPARE(layout.backgrounds.size(), 1);
    QVERIFY(!layout.glyphRects.isEmpty());

    QRectF textBounds;
    for (const QRectF& rect : layout.glyphRects) {
        textBounds = textBounds.isNull() ? rect : textBounds.united(rect);
    }
    const QRectF imageRect = layout.backgrounds.constFirst();
    QVERIFY(imageRect.left() > textBounds.right());
    const qreal configuredArcGap =
        (textBounds.width() + imageRect.width()) * title.logoArcPaddingDegrees /
        (360.0 - title.logoArcPaddingDegrees);
    QVERIFY2(imageRect.left() - textBounds.right() >= configuredArcGap - 0.01,
             "logoArcPaddingDegrees must reserve actual space between the text "
             "and inline image, not only expand the outside of the combined arc");
    QVERIFY(std::abs((imageRect.width() / imageRect.height()) - (320.0 / 120.0)) < 0.03);
    QVERIFY2(imageRect.height() < textBounds.height() * 0.75,
             "The inline brand banner should remain subordinate to the title text");
    QVERIFY2(std::abs(imageRect.center().y() - textBounds.center().y()) < 0.01,
             "The inline image must be vertically centered on the visible text");

    const QRectF occupied = textBounds.united(imageRect);
    const qreal expectedFraction = (360.0 - 20.0) / 360.0;
    QVERIFY(std::abs((occupied.width() / layout.surfaceRect.width()) - expectedFraction) < 0.002);
    QVERIFY(std::abs(occupied.center().x() - layout.surfaceRect.center().x()) < 0.01);
    QCOMPARE(layout.visibleSurfaceTextTriangleCount, layout.surfaceTextTriangleCount);

    EvaluatedTitle culledTitle = title;
    culledTitle.hideReverseFacing = true;
    const VulkanTextLayoutDebug culledLayout =
        renderer.buildTitleLayoutForTesting(QSize(1920, 1080), culledTitle);
    QVERIFY(culledLayout.surfaceTextTriangleCount > 0);
    QVERIFY2(culledLayout.visibleSurfaceTextTriangleCount > 0 &&
                 culledLayout.visibleSurfaceTextTriangleCount <
                     culledLayout.surfaceTextTriangleCount,
             "Back-face culling must retain the camera-facing cylinder half and remove the reverse half");

    const qreal surfaceHalfWidth = layout.surfaceRect.width() * 0.5;
    const qreal expectedMeshLeft =
        (textBounds.left() - layout.surfaceRect.center().x()) / surfaceHalfWidth;
    const qreal expectedMeshRight =
        (textBounds.right() - layout.surfaceRect.center().x()) / surfaceHalfWidth;
    QVERIFY2(std::abs(layout.titleMeshSurfaceBounds.left() - expectedMeshLeft) < 0.002,
             "The 3D contour must start at the shared text arc boundary");
    QVERIFY2(std::abs(layout.titleMeshSurfaceBounds.right() - expectedMeshRight) < 0.002,
             "The 3D contour must stop before the following image arc");

    EvaluatedTitle windowTitle = title;
    windowTitle.windowEnabled = true;
    windowTitle.windowOpacity = 1.0;
    windowTitle.windowPadding = 20.0;
    windowTitle.windowFrameMaterialStyle = TitleMaterialStyle::Grid;
    windowTitle.windowFramePatternScale = 1.4;
    const VulkanTextLayoutDebug windowLayout =
        renderer.buildTitleLayoutForTesting(QSize(1920, 1080), windowTitle);
    QCOMPARE(windowLayout.backgrounds.size(), 2);
    QCOMPARE(windowLayout.backgroundMaterialStyles.size(), 2);
    QCOMPARE(windowLayout.backgroundMaterialStyles.constFirst(), 3);
    QCOMPARE(windowLayout.surfaceBackgrounds.size(), 2);
    const QRectF windowRect = windowLayout.backgrounds.constFirst();
    const qreal expectedVerticalPadding = windowTitle.windowPadding / std::abs(windowTitle.surfaceAmount);
    QVERIFY2(std::abs((windowLayout.textRect.top() - windowRect.top()) - expectedVerticalPadding) < 0.01,
             "Cylinder mapping must not multiply the visible vertical window padding");
    QVERIFY2(std::abs((windowRect.bottom() - windowLayout.textRect.bottom()) - expectedVerticalPadding) < 0.01,
             "The title window must remain tightly aligned below the visible text");
    const qreal halfSurfaceWidth = windowLayout.surfaceRect.width() * 0.5;
    const qreal expectedSurfaceHeight =
        (windowRect.height() / halfSurfaceWidth) * std::abs(windowTitle.surfaceAmount);
    QVERIFY2(std::abs(windowLayout.surfaceBackgrounds.constFirst().height() - expectedSurfaceHeight) < 0.002,
             "Surface mapping must not enlarge the background while scaling its Y dimension");
    EvaluatedTitle fullCylinderBackgroundTitle = windowTitle;
    fullCylinderBackgroundTitle.surfaceBackground360 = true;
    fullCylinderBackgroundTitle.surfaceAmount = 1.0;
    fullCylinderBackgroundTitle.surfaceRadius = 2.0;
    const VulkanTextLayoutDebug fullCylinderBackgroundLayout =
        renderer.buildTitleLayoutForTesting(QSize(1920, 1080), fullCylinderBackgroundTitle);
    QVERIFY(fullCylinderBackgroundLayout.valid);
    QCOMPARE(fullCylinderBackgroundLayout.surfaceBackgrounds.size(), 2);
    QVERIFY2(std::abs(fullCylinderBackgroundLayout.surfaceBackgrounds.constFirst().width() -
                      (2.0 * M_PI * fullCylinderBackgroundTitle.surfaceRadius)) < 0.002,
             "The 360 cylinder background must cover one full circumference while foreground content keeps its own arc");
    QVERIFY2(fullCylinderBackgroundLayout.surfaceBackgrounds.at(1).width() <
                 fullCylinderBackgroundLayout.surfaceBackgrounds.constFirst().width() * 0.5,
             "The image/logo layer must stay at its own surface size instead of stretching around the backing cylinder");
    EvaluatedTitle unitAmountTitle = title;
    unitAmountTitle.logoArcPaddingDegrees = 0.0;
    unitAmountTitle.surfaceAmount = 1.0;
    const VulkanTextLayoutDebug unitAmountLayout =
        renderer.buildTitleLayoutForTesting(QSize(1920, 1080), unitAmountTitle);
    EvaluatedTitle fullTurnTitle = unitAmountTitle;
    fullTurnTitle.surfaceAmount = M_PI;
    const VulkanTextLayoutDebug fullTurnLayout =
        renderer.buildTitleLayoutForTesting(QSize(1920, 1080), fullTurnTitle);
    QVERIFY(unitAmountLayout.valid);
    QVERIFY(fullTurnLayout.valid);
    QVERIFY2(std::abs((fullTurnLayout.titleMeshSurfaceBounds.height() /
                       unitAmountLayout.titleMeshSurfaceBounds.height()) - M_PI) < 0.002,
             "Cylinder fitting must scale Y with the wrapped X arc to preserve content aspect");
}

QTEST_MAIN(TestVulkanTextGeneration)
#include "test_vulkan_text_generation.moc"
