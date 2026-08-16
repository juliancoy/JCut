#pragma once

#include "cpu_overlay_render_backend.h"
#include "editor_shared_font_defaults.h"
#include "editor_timeline_types.h"
#include "playback_timing_context.h"

#include <QColor>
#include <QRect>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QVector>

using TitleMaterialStyle = TimelineClip::TitleKeyframe::MaterialStyle;
using TextExtrudeMode = TimelineClip::TitleKeyframe::TextExtrudeMode;

// Evaluated title state at a specific frame — the result of interpolating
// between TitleKeyframes. Used by both the preview renderer and the export pipeline.
struct EvaluatedTitle {
    QString text;
    qreal x = 0.0;
    qreal y = 0.0;
    qreal fontSize = 48.0;
    bool autoFitToOutput = false;
    qreal opacity = 1.0;
    QString fontFamily = kDefaultFontFamily;
    bool bold = true;
    bool italic = false;
    QColor color = QColor(Qt::white);
    QString logoPath;
    TitleMaterialStyle textMaterialStyle = TitleMaterialStyle::Solid;
    QString textPatternImagePath;
    qreal textPatternScale = 1.0;
    bool dropShadowEnabled = true;
    QColor dropShadowColor = QColor(Qt::black);
    qreal dropShadowOpacity = 0.6;
    qreal dropShadowOffsetX = 2.0;
    qreal dropShadowOffsetY = 2.0;
    bool windowEnabled = false;
    QColor windowColor = QColor(Qt::black);
    qreal windowOpacity = 0.35;
    qreal windowPadding = 16.0;
    qreal windowWidth = 0.0;
    bool windowFrameEnabled = false;
    QColor windowFrameColor = QColor(Qt::white);
    qreal windowFrameOpacity = 1.0;
    qreal windowFrameWidth = 2.0;
    qreal windowFrameGap = 4.0;
    TitleMaterialStyle windowFrameMaterialStyle = TitleMaterialStyle::Solid;
    QString windowFramePatternImagePath;
    qreal windowFramePatternScale = 1.0;
    bool vulkan3DEnabled = false;
    bool vulkan3DExtrudeEnabled = false;
    TextExtrudeMode textExtrudeMode = TextExtrudeMode::None;
    qreal vulkan3DExtrudeDepth = 0.0;
    qreal vulkan3DBevelScale = 0.0;
    qreal vulkan3DMeshQuality = 2.0;
    qreal vulkan3DYawDegrees = 0.0;
    qreal vulkan3DPitchDegrees = 0.0;
    qreal vulkan3DRollDegrees = 0.0;
    qreal vulkan3DDepth = 0.0;
    qreal vulkan3DAnchorDepth = 0.0;
    bool vulkan3DSubjectDepthSplit = false;
    qreal vulkan3DScale = 1.0;
    qreal surfaceBrightness = 1.0;
    qreal warpX = 0.0;
    qreal warpY = 0.0;
    qreal warpPerspective = 0.0;
    QString surfaceMode = QStringLiteral("flat");
    qreal surfaceAmount = 0.0;
    qreal surfaceRadius = 1.0;
    qreal surfacePhase = 0.0;
    qreal surfaceSegments = 32.0;
    bool valid = false;  // false if no keyframes exist
};

struct TitleOccluderCandidate {
    QString clipId;
    QRectF normalizedBounds;
    int zLevel = 0;
};

struct TitleOcclusionPlan {
    EvaluatedTitle title;
    QString occluderClipId;
    int rearZ = 0;
    int maskZ = 0;
    int frontZ = 0;
    bool split = false;
};

struct TitleLayoutMetrics {
    qreal width = 0.0;
    qreal lineHeight = 0.0;
    int lineCount = 0;
    qreal height = 0.0;
};

// Evaluate the title state for a clip at a given local frame (0-based within the clip).
EvaluatedTitle evaluateTitleAtLocalFrame(const TimelineClip& clip, qreal localFrame);
EvaluatedTitle evaluateTitleAtTimelinePosition(const TimelineClip& clip,
                                               qreal timelineFramePosition,
                                               const PlaybackTimingContext& timing);
EvaluatedTitle composeTitleWithOpacity(const EvaluatedTitle& title, qreal opacityMultiplier);
EvaluatedTitle prepareRenderableTitleForVulkanText(const TimelineClip& clip,
                                                   qreal visualTimelineFramePosition,
                                                   qreal transportTimelineFramePosition,
                                                   const PlaybackTimingContext& timing,
                                                   qreal opacityMultiplier,
                                                   const QSize& outputSize);
qreal titleApparentDepthFromMaskBounds(const QRectF& normalizedMaskBounds);
EvaluatedTitle anchorTitle3DToSubjectDepth(const EvaluatedTitle& title,
                                           const QRectF& normalizedMaskBounds);
bool titleUsesSubjectDepthSplit(const EvaluatedTitle& title);
TitleOcclusionPlan resolveTitleOcclusionPlan(
    const EvaluatedTitle& title,
    int titleZ,
    const QVector<TitleOccluderCandidate>& candidates);
TitleLayoutMetrics measureTitleLayout(const EvaluatedTitle& title, qreal fontScale = 1.0);
QRectF titleRenderBounds(const EvaluatedTitle& title, const QSize& outputSize);
EvaluatedTitle fitTitleToOutput(const EvaluatedTitle& title,
                                const QSize& outputSize,
                                qreal safeWidthFraction = 0.90,
                                qreal safeHeightFraction = 0.86);

// Create a default title clip ready for insertion into the timeline.
// Returns a TimelineClip with ClipMediaType::Title, one default TitleKeyframe,
// and no filePath (titles have no source media).
TimelineClip createDefaultTitleClip(int64_t startFrame, int trackIndex,
                                     int64_t durationFrames = 90);

render_detail::OverlayImage renderTitleOverlay(const QSize& imageSize,
                                               const EvaluatedTitle& title,
                                               const QSize& outputSize);
