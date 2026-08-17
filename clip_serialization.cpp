#include "clip_serialization.h"
#include "overlay_text_style.h"
#include "timeline_fps.h"

#include <QColor>
#include <QFileInfo>
#include <QJsonArray> 
#include <QImageReader>

#include <cmath>

namespace editor
{

QString effectPresetToJson(ClipEffectPreset preset)
{
    switch (preset) {
    case ClipEffectPreset::NewsLogoTicker:
        return QStringLiteral("news_logo_ticker");
    case ClipEffectPreset::PersonOrbit:
        return QStringLiteral("person_orbit");
    case ClipEffectPreset::AlternatingMotionBackground:
        return QStringLiteral("alternating_motion_background");
    case ClipEffectPreset::FreezePattern:
        return QStringLiteral("freeze_pattern");
    case ClipEffectPreset::StepRepeat:
        return QStringLiteral("step_repeat");
    case ClipEffectPreset::StepRepeatFill:
        return QStringLiteral("step_repeat_fill");
    case ClipEffectPreset::SourceMosaicGrid:
        return QStringLiteral("source_mosaic_grid");
    case ClipEffectPreset::SourceMosaicStagger:
        return QStringLiteral("source_mosaic_stagger");
    case ClipEffectPreset::SourceMosaicHex:
        return QStringLiteral("source_mosaic_hex");
    case ClipEffectPreset::SourceMosaicRadial:
        return QStringLiteral("source_mosaic_radial");
    case ClipEffectPreset::SourceMosaicFlow:
        return QStringLiteral("source_mosaic_flow");
    case ClipEffectPreset::DirectionalTrimTicker:
        return QStringLiteral("directional_trim_ticker");
    case ClipEffectPreset::SourceTile:
        return QStringLiteral("source_tile");
    case ClipEffectPreset::Vulkan3DSynth:
        return QStringLiteral("vulkan_3d_synth");
    case ClipEffectPreset::DifferenceMatte:
        return QStringLiteral("difference_matte");
    case ClipEffectPreset::TemporalEcho:
        return QStringLiteral("temporal_echo");
    case ClipEffectPreset::MirrorRing:
        return QStringLiteral("mirror_ring");
    case ClipEffectPreset::Tessellation:
        return QStringLiteral("tessellation");
    case ClipEffectPreset::Kaleidoscope: return QStringLiteral("kaleidoscope");
    case ClipEffectPreset::HexagonalPrism: return QStringLiteral("hexagonal_prism");
    case ClipEffectPreset::Droste: return QStringLiteral("droste");
    case ClipEffectPreset::RecursiveZoomTile: return QStringLiteral("recursive_zoom_tile");
    case ClipEffectPreset::RecursiveZoomTunnel: return QStringLiteral("recursive_zoom_tunnel");
    case ClipEffectPreset::RecursiveZoomMirrorBox: return QStringLiteral("recursive_zoom_mirror_box");
    case ClipEffectPreset::RecursiveZoomSpiral: return QStringLiteral("recursive_zoom_spiral");
    case ClipEffectPreset::RecursiveZoomKaleidoscope: return QStringLiteral("recursive_zoom_kaleidoscope");
    case ClipEffectPreset::RecursiveZoomRadialRepeat: return QStringLiteral("recursive_zoom_radial_repeat");
    case ClipEffectPreset::RecursiveZoomPixelMosaic: return QStringLiteral("recursive_zoom_pixel_mosaic");
    case ClipEffectPreset::PolarTunnel: return QStringLiteral("polar_tunnel");
    case ClipEffectPreset::TinyPlanet: return QStringLiteral("tiny_planet");
    case ClipEffectPreset::InfiniteMirror: return QStringLiteral("infinite_mirror");
    case ClipEffectPreset::QuadMirror: return QStringLiteral("quad_mirror");
    case ClipEffectPreset::SlitScan: return QStringLiteral("slit_scan");
    case ClipEffectPreset::DisplacementMap: return QStringLiteral("displacement_map");
    case ClipEffectPreset::TwirlVortex: return QStringLiteral("twirl_vortex");
    case ClipEffectPreset::RippleShockwave: return QStringLiteral("ripple_shockwave");
    case ClipEffectPreset::PixelSorting: return QStringLiteral("pixel_sorting");
    case ClipEffectPreset::DatamoshGlitch: return QStringLiteral("datamosh_glitch");
    case ClipEffectPreset::RgbSplit: return QStringLiteral("rgb_split");
    case ClipEffectPreset::HalftoneMosaic: return QStringLiteral("halftone_mosaic");
    case ClipEffectPreset::GlassRefraction: return QStringLiteral("glass_refraction");
    case ClipEffectPreset::SobelEdges: return QStringLiteral("sobel_edges");
    case ClipEffectPreset::NeonGlow: return QStringLiteral("neon_glow");
    case ClipEffectPreset::SpeakerMaskDilation: return QStringLiteral("speaker_mask_dilation");
    case ClipEffectPreset::SpeakerMaskDilationPulse: return QStringLiteral("speaker_mask_dilation_pulse");
    case ClipEffectPreset::SpeakerMaskDilationRings: return QStringLiteral("speaker_mask_dilation_rings");
    case ClipEffectPreset::DirectionalFrameEcho: return QStringLiteral("directional_frame_echo");
    case ClipEffectPreset::SmoothEdge: return QStringLiteral("smooth_edge");
    case ClipEffectPreset::None:
    default:
        return QStringLiteral("none");
    }
}

ClipEffectPreset effectPresetFromJson(const QString& value)
{
    const QString normalized = value.trimmed().toLower();
    if (normalized == QStringLiteral("news_logo_ticker") ||
        normalized == QStringLiteral("ticker") ||
        normalized == QStringLiteral("stock_ticker")) {
        return ClipEffectPreset::NewsLogoTicker;
    }
    if (normalized == QStringLiteral("person_orbit") ||
        normalized == QStringLiteral("orbit") ||
        normalized == QStringLiteral("encircle")) {
        return ClipEffectPreset::PersonOrbit;
    }
    if (normalized == QStringLiteral("alternating_motion_background") ||
        normalized == QStringLiteral("alternating_background") ||
        normalized == QStringLiteral("motion_background") ||
        normalized == QStringLiteral("background_tiler")) {
        return ClipEffectPreset::AlternatingMotionBackground;
    }
    if (normalized == QStringLiteral("freeze_pattern") ||
        normalized == QStringLiteral("freeze") ||
        normalized == QStringLiteral("stutter_freeze")) {
        return ClipEffectPreset::FreezePattern;
    }
    if (normalized == QStringLiteral("step_repeat") ||
        normalized == QStringLiteral("repeater") ||
        normalized == QStringLiteral("video_arpeggiator")) {
        return ClipEffectPreset::StepRepeat;
    }
    if (normalized == QStringLiteral("step_repeat_fill") ||
        normalized == QStringLiteral("mosaic_echo_fill") ||
        normalized == QStringLiteral("repeat_fill")) {
        return ClipEffectPreset::StepRepeatFill;
    }
    if (normalized == QStringLiteral("source_mosaic_grid") ||
        normalized == QStringLiteral("photomosaic_grid") ||
        normalized == QStringLiteral("macro_tile_mosaic")) {
        return ClipEffectPreset::SourceMosaicGrid;
    }
    if (normalized == QStringLiteral("source_mosaic_stagger") ||
        normalized == QStringLiteral("photomosaic_stagger")) {
        return ClipEffectPreset::SourceMosaicStagger;
    }
    if (normalized == QStringLiteral("source_mosaic_hex") ||
        normalized == QStringLiteral("photomosaic_hex")) {
        return ClipEffectPreset::SourceMosaicHex;
    }
    if (normalized == QStringLiteral("source_mosaic_radial") ||
        normalized == QStringLiteral("photomosaic_radial")) {
        return ClipEffectPreset::SourceMosaicRadial;
    }
    if (normalized == QStringLiteral("source_mosaic_flow") ||
        normalized == QStringLiteral("photomosaic_flow")) {
        return ClipEffectPreset::SourceMosaicFlow;
    }
    if (normalized == QStringLiteral("directional_trim_ticker") ||
        normalized == QStringLiteral("trim_ticker") ||
        normalized == QStringLiteral("directional_ticker")) {
        return ClipEffectPreset::DirectionalTrimTicker;
    }
    if (normalized == QStringLiteral("source_tile") ||
        normalized == QStringLiteral("source_tiling") ||
        normalized == QStringLiteral("image_tile") ||
        normalized == QStringLiteral("tiled_source")) {
        return ClipEffectPreset::SourceTile;
    }
    if (normalized == QStringLiteral("vulkan_3d_synth") ||
        normalized == QStringLiteral("3d_synth") ||
        normalized == QStringLiteral("vulkan_synth") ||
        normalized == QStringLiteral("image_synth")) {
        return ClipEffectPreset::Vulkan3DSynth;
    }
    if (normalized == QStringLiteral("difference_matte") || normalized == QStringLiteral("difference")) {
        return ClipEffectPreset::DifferenceMatte;
    }
    if (normalized == QStringLiteral("temporal_echo") || normalized == QStringLiteral("echo") ||
        normalized == QStringLiteral("trails")) {
        return ClipEffectPreset::TemporalEcho;
    }
    if (normalized == QStringLiteral("mirror_ring") || normalized == QStringLiteral("mirror ring")) {
        return ClipEffectPreset::MirrorRing;
    }
    if (normalized == QStringLiteral("tessellation") || normalized == QStringLiteral("tessellate")) {
        return ClipEffectPreset::Tessellation;
    }
    if (normalized == QStringLiteral("kaleidoscope")) return ClipEffectPreset::Kaleidoscope;
    if (normalized == QStringLiteral("hexagonal_prism")) return ClipEffectPreset::HexagonalPrism;
    if (normalized == QStringLiteral("droste")) return ClipEffectPreset::Droste;
    if (normalized == QStringLiteral("recursive_zoom_tile") ||
        normalized == QStringLiteral("infinite_zoom_tile") ||
        normalized == QStringLiteral("recursive_tile_zoom")) {
        return ClipEffectPreset::RecursiveZoomTile;
    }
    if (normalized == QStringLiteral("recursive_zoom_tunnel") ||
        normalized == QStringLiteral("infinite_zoom_tunnel") ||
        normalized == QStringLiteral("recursive_tunnel_zoom")) {
        return ClipEffectPreset::RecursiveZoomTunnel;
    }
    if (normalized == QStringLiteral("recursive_zoom_mirror_box") ||
        normalized == QStringLiteral("recursive_mirror_box") ||
        normalized == QStringLiteral("infinite_mirror_box")) {
        return ClipEffectPreset::RecursiveZoomMirrorBox;
    }
    if (normalized == QStringLiteral("recursive_zoom_spiral") ||
        normalized == QStringLiteral("infinite_zoom_spiral") ||
        normalized == QStringLiteral("recursive_spiral_zoom")) {
        return ClipEffectPreset::RecursiveZoomSpiral;
    }
    if (normalized == QStringLiteral("recursive_zoom_kaleidoscope") ||
        normalized == QStringLiteral("recursive_kaleidoscope") ||
        normalized == QStringLiteral("infinite_kaleidoscope")) {
        return ClipEffectPreset::RecursiveZoomKaleidoscope;
    }
    if (normalized == QStringLiteral("recursive_zoom_radial_repeat") ||
        normalized == QStringLiteral("recursive_radial_repeat") ||
        normalized == QStringLiteral("radial_recursive_zoom")) {
        return ClipEffectPreset::RecursiveZoomRadialRepeat;
    }
    if (normalized == QStringLiteral("recursive_zoom_pixel_mosaic") ||
        normalized == QStringLiteral("recursive_pixel_mosaic") ||
        normalized == QStringLiteral("pixel_recursive_zoom")) {
        return ClipEffectPreset::RecursiveZoomPixelMosaic;
    }
    if (normalized == QStringLiteral("polar_tunnel")) return ClipEffectPreset::PolarTunnel;
    if (normalized == QStringLiteral("tiny_planet")) return ClipEffectPreset::TinyPlanet;
    if (normalized == QStringLiteral("infinite_mirror")) return ClipEffectPreset::InfiniteMirror;
    if (normalized == QStringLiteral("quad_mirror")) return ClipEffectPreset::QuadMirror;
    if (normalized == QStringLiteral("slit_scan")) return ClipEffectPreset::SlitScan;
    if (normalized == QStringLiteral("displacement_map")) return ClipEffectPreset::DisplacementMap;
    if (normalized == QStringLiteral("twirl_vortex")) return ClipEffectPreset::TwirlVortex;
    if (normalized == QStringLiteral("ripple_shockwave")) return ClipEffectPreset::RippleShockwave;
    if (normalized == QStringLiteral("pixel_sorting")) return ClipEffectPreset::PixelSorting;
    if (normalized == QStringLiteral("datamosh_glitch")) return ClipEffectPreset::DatamoshGlitch;
    if (normalized == QStringLiteral("rgb_split")) return ClipEffectPreset::RgbSplit;
    if (normalized == QStringLiteral("halftone_mosaic")) return ClipEffectPreset::HalftoneMosaic;
    if (normalized == QStringLiteral("glass_refraction")) return ClipEffectPreset::GlassRefraction;
    if (normalized == QStringLiteral("sobel_edges") || normalized == QStringLiteral("sorbel_edges")) return ClipEffectPreset::SobelEdges;
    if (normalized == QStringLiteral("neon_glow")) return ClipEffectPreset::NeonGlow;
    if (normalized == QStringLiteral("speaker_mask_dilation")) return ClipEffectPreset::SpeakerMaskDilation;
    if (normalized == QStringLiteral("speaker_mask_dilation_pulse")) return ClipEffectPreset::SpeakerMaskDilationPulse;
    if (normalized == QStringLiteral("speaker_mask_dilation_rings")) return ClipEffectPreset::SpeakerMaskDilationRings;
    if (normalized == QStringLiteral("directional_frame_echo")) return ClipEffectPreset::DirectionalFrameEcho;
    if (normalized == QStringLiteral("smooth_edge") ||
        normalized == QStringLiteral("smooth edge") ||
        normalized == QStringLiteral("bezier_edge") ||
        normalized == QStringLiteral("nurbs_edge")) {
        return ClipEffectPreset::SmoothEdge;
    }
    return ClipEffectPreset::None;
}

QString titleLifetimeEffectToJson(TitleLifetimeEffect effect)
{
    switch (effect) {
    case TitleLifetimeEffect::NewsFlyInLeft:
        return QStringLiteral("news_fly_in_left");
    case TitleLifetimeEffect::NewsFlyInRight:
        return QStringLiteral("news_fly_in_right");
    case TitleLifetimeEffect::SportsLowerThird:
        return QStringLiteral("sports_lower_third");
    case TitleLifetimeEffect::SportsScorebug:
        return QStringLiteral("sports_scorebug");
    case TitleLifetimeEffect::SportsStatCard:
        return QStringLiteral("sports_stat_card");
    case TitleLifetimeEffect::SportsMatchupBanner:
        return QStringLiteral("sports_matchup_banner");
    case TitleLifetimeEffect::SportsReplayTag:
        return QStringLiteral("sports_replay_tag");
    case TitleLifetimeEffect::None:
    default:
        return QStringLiteral("none");
    }
}

TitleLifetimeEffect titleLifetimeEffectFromJson(const QString& value)
{
    const QString normalized = value.trimmed().toLower();
    if (normalized == QStringLiteral("news_fly_in_left") ||
        normalized == QStringLiteral("fly_in_left") ||
        normalized == QStringLiteral("slide_from_left")) {
        return TitleLifetimeEffect::NewsFlyInLeft;
    }
    if (normalized == QStringLiteral("news_fly_in_right") ||
        normalized == QStringLiteral("fly_in_right") ||
        normalized == QStringLiteral("slide_from_right")) {
        return TitleLifetimeEffect::NewsFlyInRight;
    }
    if (normalized == QStringLiteral("sports_lower_third") ||
        normalized == QStringLiteral("lower_third") ||
        normalized == QStringLiteral("player_card")) {
        return TitleLifetimeEffect::SportsLowerThird;
    }
    if (normalized == QStringLiteral("sports_scorebug") ||
        normalized == QStringLiteral("scorebug") ||
        normalized == QStringLiteral("score_bug")) {
        return TitleLifetimeEffect::SportsScorebug;
    }
    if (normalized == QStringLiteral("sports_stat_card") ||
        normalized == QStringLiteral("stat_card") ||
        normalized == QStringLiteral("stats_card")) {
        return TitleLifetimeEffect::SportsStatCard;
    }
    if (normalized == QStringLiteral("sports_matchup_banner") ||
        normalized == QStringLiteral("matchup_banner") ||
        normalized == QStringLiteral("matchup")) {
        return TitleLifetimeEffect::SportsMatchupBanner;
    }
    if (normalized == QStringLiteral("sports_replay_tag") ||
        normalized == QStringLiteral("replay_tag") ||
        normalized == QStringLiteral("replay")) {
        return TitleLifetimeEffect::SportsReplayTag;
    }
    return TitleLifetimeEffect::None;
}

QString tilingPatternToJson(ClipTilingPattern pattern)
{
    switch (pattern) {
    case ClipTilingPattern::Encircle:
        return QStringLiteral("encircle");
    case ClipTilingPattern::SpiralXY:
        return QStringLiteral("spiral");
    case ClipTilingPattern::SpiralXZ:
        return QStringLiteral("spiral_xz");
    case ClipTilingPattern::SpiralYZ:
        return QStringLiteral("spiral_yz");
    case ClipTilingPattern::Diamond:
        return QStringLiteral("diamond");
    case ClipTilingPattern::Houndstooth:
        return QStringLiteral("houndstooth");
    case ClipTilingPattern::Kente:
        return QStringLiteral("kente");
    case ClipTilingPattern::Grid:
    default:
        return QStringLiteral("grid");
    }
}

ClipTilingPattern tilingPatternFromJson(const QString& value)
{
    const QString normalized = value.trimmed().toLower();
    if (normalized == QStringLiteral("encircle") ||
        normalized == QStringLiteral("orbit") ||
        normalized == QStringLiteral("ring")) {
        return ClipTilingPattern::Encircle;
    }
    if (normalized == QStringLiteral("spiral") ||
        normalized == QStringLiteral("spiral_xy") ||
        normalized == QStringLiteral("xy_spiral")) {
        return ClipTilingPattern::SpiralXY;
    }
    if (normalized == QStringLiteral("spiral_xz") ||
        normalized == QStringLiteral("xz_spiral")) {
        return ClipTilingPattern::SpiralXZ;
    }
    if (normalized == QStringLiteral("spiral_yz") ||
        normalized == QStringLiteral("yz_spiral")) {
        return ClipTilingPattern::SpiralYZ;
    }
    if (normalized == QStringLiteral("diamond") ||
        normalized == QStringLiteral("rhombus")) {
        return ClipTilingPattern::Diamond;
    }
    if (normalized == QStringLiteral("houndstooth") ||
        normalized == QStringLiteral("broken_check") ||
        normalized == QStringLiteral("broken-check")) {
        return ClipTilingPattern::Houndstooth;
    }
    if (normalized == QStringLiteral("kente") ||
        normalized == QStringLiteral("woven_stripes") ||
        normalized == QStringLiteral("woven-stripes")) {
        return ClipTilingPattern::Kente;
    }
    return ClipTilingPattern::Grid;
}

namespace {

QString titleMaterialStyleToJson(TimelineClip::TitleKeyframe::MaterialStyle style)
{
    using MaterialStyle = TimelineClip::TitleKeyframe::MaterialStyle;
    switch (style) {
    case MaterialStyle::Neon:
        return QStringLiteral("neon");
    case MaterialStyle::DiagonalStripes:
        return QStringLiteral("diagonal_stripes");
    case MaterialStyle::Grid:
        return QStringLiteral("grid");
    case MaterialStyle::ImagePattern:
        return QStringLiteral("image_pattern");
    case MaterialStyle::Solid:
    default:
        return QStringLiteral("solid");
    }
}

TimelineClip::TitleKeyframe::MaterialStyle titleMaterialStyleFromJson(const QString& value)
{
    using MaterialStyle = TimelineClip::TitleKeyframe::MaterialStyle;
    const QString normalized = value.trimmed().toLower();
    if (normalized == QStringLiteral("neon") ||
        normalized == QStringLiteral("glow")) {
        return MaterialStyle::Neon;
    }
    if (normalized == QStringLiteral("diagonal_stripes") ||
        normalized == QStringLiteral("stripes") ||
        normalized == QStringLiteral("stripe")) {
        return MaterialStyle::DiagonalStripes;
    }
    if (normalized == QStringLiteral("grid") ||
        normalized == QStringLiteral("checker") ||
        normalized == QStringLiteral("pattern_grid")) {
        return MaterialStyle::Grid;
    }
    if (normalized == QStringLiteral("image_pattern") ||
        normalized == QStringLiteral("image") ||
        normalized == QStringLiteral("texture")) {
        return MaterialStyle::ImagePattern;
    }
    return MaterialStyle::Solid;
}

QString textExtrudeModeToJson(TimelineClip::TitleKeyframe::TextExtrudeMode mode)
{
    using Mode = TimelineClip::TitleKeyframe::TextExtrudeMode;
    switch (mode) {
    case Mode::StackedCopies: return QStringLiteral("stacked_copies");
    case Mode::ErodedSolid: return QStringLiteral("eroded_solid");
    case Mode::None: return QStringLiteral("none");
    }
    return QStringLiteral("none");
}

TimelineClip::TitleKeyframe::TextExtrudeMode textExtrudeModeFromJson(
    const QString& value,
    bool legacyEnabled)
{
    using Mode = TimelineClip::TitleKeyframe::TextExtrudeMode;
    const QString normalized = value.trimmed().toLower();
    if (normalized == QStringLiteral("eroded_solid")) return Mode::ErodedSolid;
    if (normalized == QStringLiteral("stacked_copies")) return Mode::StackedCopies;
    return legacyEnabled ? Mode::StackedCopies : Mode::None;
}

QString clipRoleToJson(ClipRole role)
{
    switch (role) {
    case ClipRole::MaskMatte:
        return QStringLiteral("mask_matte");
    case ClipRole::EffectSynth:
        return QStringLiteral("effect_synth");
    case ClipRole::SpeakerTitle:
        return QStringLiteral("speaker_title");
    case ClipRole::TranscriptSubtitle:
        return QStringLiteral("transcript_subtitle");
    case ClipRole::Beat:
        return QStringLiteral("beat");
    case ClipRole::Media:
    default:
        return QStringLiteral("media");
    }
}

ClipRole clipRoleFromJson(const QString& value)
{
    const QString normalized = value.trimmed().toLower();
    if (normalized == QStringLiteral("mask_matte") ||
        normalized == QStringLiteral("mask") ||
        normalized == QStringLiteral("matte")) {
        return ClipRole::MaskMatte;
    }
    if (normalized == QStringLiteral("effect_synth") ||
        normalized == QStringLiteral("effect") ||
        normalized == QStringLiteral("synth")) {
        return ClipRole::EffectSynth;
    }
    if (normalized == QStringLiteral("speaker_title") ||
        normalized == QStringLiteral("lower_third") ||
        normalized == QStringLiteral("speaker_lower_third")) {
        return ClipRole::SpeakerTitle;
    }
    if (normalized == QStringLiteral("transcript_subtitle") ||
        normalized == QStringLiteral("subtitle") ||
        normalized == QStringLiteral("transcript_overlay")) {
        return ClipRole::TranscriptSubtitle;
    }
    if (normalized == QStringLiteral("beat") ||
        normalized == QStringLiteral("generated_beat") ||
        normalized == QStringLiteral("rhythm")) {
        return ClipRole::Beat;
    }
    return ClipRole::Media;
}

int64_t timelineFramesFromSourceFrames(int64_t sourceFrames, qreal sourceFps)
{
    const qreal resolvedSourceFps =
        sourceFps > 0.001 ? sourceFps : static_cast<qreal>(kTimelineFps);
    return qMax<int64_t>(
        1,
        qRound64((static_cast<qreal>(qMax<int64_t>(1, sourceFrames)) / resolvedSourceFps) *
                 static_cast<qreal>(kTimelineFps)));
}

bool clipLooksLikeFullSourceDuration(const TimelineClip& clip)
{
    if (clip.sourceInFrame != 0 || clip.sourceDurationFrames <= 0 || clip.durationFrames <= 0) {
        return false;
    }
    const int64_t expectedDuration =
        timelineFramesFromSourceFrames(clip.sourceDurationFrames, clip.sourceFps);
    return qAbs(clip.durationFrames - expectedDuration) <= 1;
}

QJsonArray curvePointsToJson(const QVector<QPointF>& points)
{
    QJsonArray array;
    for (const QPointF& point : points) {
        QJsonObject pointObj;
        pointObj[QStringLiteral("x")] = point.x();
        pointObj[QStringLiteral("y")] = point.y();
        array.push_back(pointObj);
    }
    return array;
}

QVector<QPointF> curvePointsFromJson(const QJsonValue& value)
{
    QVector<QPointF> points;
    const QJsonArray array = value.toArray();
    points.reserve(array.size());
    for (const QJsonValue& pointValue : array) {
        const QJsonObject pointObj = pointValue.toObject();
        points.push_back(QPointF(pointObj.value(QStringLiteral("x")).toDouble(),
                                 pointObj.value(QStringLiteral("y")).toDouble()));
    }
    return points;
}

QJsonObject audioDynamicsToJson(
    const jcut::audio::DynamicsSettingsCore& requested)
{
    const auto settings =
        jcut::audio::normalizedDynamicsSettingsCore(requested);
    QJsonObject object;
    object[QStringLiteral("amplifyEnabled")] = settings.amplifyEnabled;
    object[QStringLiteral("amplifyDb")] = settings.amplifyDb;
    object[QStringLiteral("normalizeEnabled")] = settings.normalizeEnabled;
    object[QStringLiteral("normalizeTargetDb")] = settings.normalizeTargetDb;
    object[QStringLiteral("selectiveNormalizeEnabled")] =
        settings.selectiveNormalizeEnabled;
    object[QStringLiteral("selectiveNormalizeMinSegmentSeconds")] =
        settings.selectiveNormalizeMinSegmentSeconds;
    object[QStringLiteral("selectiveNormalizePeakDb")] =
        settings.selectiveNormalizePeakDb;
    object[QStringLiteral("selectiveNormalizePasses")] =
        settings.selectiveNormalizePasses;
    object[QStringLiteral("selectiveNormalizeOverlayVisible")] =
        settings.selectiveNormalizeOverlayVisible;
    object[QStringLiteral("transcriptNormalizeEnabled")] =
        settings.transcriptNormalizeEnabled;
    object[QStringLiteral("peakReductionEnabled")] =
        settings.peakReductionEnabled;
    object[QStringLiteral("peakThresholdDb")] = settings.peakThresholdDb;
    object[QStringLiteral("limiterEnabled")] = settings.limiterEnabled;
    object[QStringLiteral("limiterThresholdDb")] =
        settings.limiterThresholdDb;
    object[QStringLiteral("compressorEnabled")] =
        settings.compressorEnabled;
    object[QStringLiteral("compressorThresholdDb")] =
        settings.compressorThresholdDb;
    object[QStringLiteral("compressorRatio")] = settings.compressorRatio;
    object[QStringLiteral("softClipEnabled")] = settings.softClipEnabled;
    object[QStringLiteral("stereoToMonoEnabled")] =
        settings.stereoToMonoEnabled;
    object[QStringLiteral("waveformPreviewPostProcessing")] =
        settings.waveformPreviewPostProcessing;
    return object;
}

jcut::audio::DynamicsSettingsCore audioDynamicsFromJson(
    const QJsonObject& object)
{
    jcut::audio::DynamicsSettingsCore settings;
    settings.amplifyEnabled =
        object.value(QStringLiteral("amplifyEnabled")).toBool(false);
    settings.amplifyDb =
        object.value(QStringLiteral("amplifyDb")).toDouble(0.0);
    settings.normalizeEnabled =
        object.value(QStringLiteral("normalizeEnabled")).toBool(false);
    settings.normalizeTargetDb =
        object.value(QStringLiteral("normalizeTargetDb")).toDouble(-1.0);
    settings.selectiveNormalizeEnabled =
        object.value(QStringLiteral("selectiveNormalizeEnabled")).toBool(false);
    settings.selectiveNormalizeMinSegmentSeconds =
        object.value(QStringLiteral("selectiveNormalizeMinSegmentSeconds"))
            .toDouble(0.5);
    settings.selectiveNormalizePeakDb =
        object.value(QStringLiteral("selectiveNormalizePeakDb"))
            .toDouble(-12.0);
    settings.selectiveNormalizePasses =
        object.value(QStringLiteral("selectiveNormalizePasses")).toInt(1);
    settings.selectiveNormalizeOverlayVisible =
        object.value(QStringLiteral("selectiveNormalizeOverlayVisible"))
            .toBool(true);
    settings.transcriptNormalizeEnabled =
        object.value(QStringLiteral("transcriptNormalizeEnabled")).toBool(false);
    settings.peakReductionEnabled =
        object.value(QStringLiteral("peakReductionEnabled")).toBool(false);
    settings.peakThresholdDb =
        object.value(QStringLiteral("peakThresholdDb")).toDouble(-6.0);
    settings.limiterEnabled =
        object.value(QStringLiteral("limiterEnabled")).toBool(false);
    settings.limiterThresholdDb =
        object.value(QStringLiteral("limiterThresholdDb")).toDouble(-1.0);
    settings.compressorEnabled =
        object.value(QStringLiteral("compressorEnabled")).toBool(false);
    settings.compressorThresholdDb =
        object.value(QStringLiteral("compressorThresholdDb")).toDouble(-18.0);
    settings.compressorRatio =
        object.value(QStringLiteral("compressorRatio")).toDouble(3.0);
    settings.softClipEnabled =
        object.value(QStringLiteral("softClipEnabled")).toBool(false);
    settings.stereoToMonoEnabled =
        object.value(QStringLiteral("stereoToMonoEnabled")).toBool(false);
    settings.waveformPreviewPostProcessing =
        object.value(QStringLiteral("waveformPreviewPostProcessing"))
            .toBool(true);
    return jcut::audio::normalizedDynamicsSettingsCore(settings);
}

}

QJsonObject clipToJson(const TimelineClip &clip)
    {
        QJsonObject obj;
        obj[QStringLiteral("id")] = clip.id;
        obj[QStringLiteral("clipRole")] = clipRoleToJson(clip.clipRole);
        obj[QStringLiteral("linkedSourceClipId")] = clip.linkedSourceClipId;
        obj[QStringLiteral("generatedFromMaskId")] = clip.generatedFromMaskId;
        obj[QStringLiteral("syncLockedToSource")] = clip.syncLockedToSource;
        obj[QStringLiteral("sourceTransformLocked")] = clip.sourceTransformLocked;
        obj[QStringLiteral("filePath")] = clip.filePath;
        obj[QStringLiteral("proxyPath")] = clip.proxyPath;
        obj[QStringLiteral("useProxy")] = clip.mediaType == ClipMediaType::Video && clip.useProxy;
        obj[QStringLiteral("label")] = clip.label;
        obj[QStringLiteral("mediaType")] = clipMediaTypeToString(clip.mediaType);
        obj[QStringLiteral("sourceKind")] = mediaSourceKindToString(clip.sourceKind);
        obj[QStringLiteral("hasAudio")] = clip.hasAudio;
        obj[QStringLiteral("audioSourceMode")] = clip.audioSourceMode;
        obj[QStringLiteral("audioSourcePath")] = clip.audioSourcePath;
        obj[QStringLiteral("audioSourceOriginalPath")] = clip.audioSourceOriginalPath;
        obj[QStringLiteral("audioSourceStatus")] = clip.audioSourceStatus;
        obj[QStringLiteral("audioStreamIndex")] = clip.audioStreamIndex;
        obj[QStringLiteral("transcriptActiveCutPath")] = clip.transcriptActiveCutPath;
        obj[QStringLiteral("audioBusId")] = clip.audioBusId;
        obj[QStringLiteral("audioGain")] = clip.audioGain;
        obj[QStringLiteral("audioPan")] = clip.audioPan;
        obj[QStringLiteral("audioSolo")] = clip.audioSolo;
        obj[QStringLiteral("audioSpeechFilterAware")] = clip.audioSpeechFilterAware;
        if (clip.clipRole == ClipRole::Beat || !clip.beatRhythmId.trimmed().isEmpty()) {
            obj[QStringLiteral("beatRhythmId")] = clip.beatRhythmId;
            obj[QStringLiteral("beatVolume")] = clip.beatVolume;
            obj[QStringLiteral("beatBars")] = clip.beatBars;
            obj[QStringLiteral("beatSwing")] = clip.beatSwing;
        }
        obj[QStringLiteral("audioDynamicsSet")] = clip.audioDynamicsSet;
        if (clip.audioDynamicsSet) {
            obj[QStringLiteral("audioDynamics")] =
                audioDynamicsToJson(clip.audioDynamics);
        }
        obj[QStringLiteral("audioLinkedToVideo")] = clip.audioLinkedToVideo;
        obj[QStringLiteral("audioSourceLastVerifiedMs")] = static_cast<qint64>(clip.audioSourceLastVerifiedMs);
        obj[QStringLiteral("sourceFps")] = clip.sourceFps;
        obj[QStringLiteral("sourceDurationFrames")] = static_cast<qint64>(clip.sourceDurationFrames);
        if (!clip.sourceFrameSize.isEmpty()) {
            obj[QStringLiteral("sourceFrameWidth")] = clip.sourceFrameSize.width();
            obj[QStringLiteral("sourceFrameHeight")] = clip.sourceFrameSize.height();
        }
        obj[QStringLiteral("sourceInFrame")] = static_cast<qint64>(clip.sourceInFrame);
        obj[QStringLiteral("sourceInSubframeSamples")] = static_cast<qint64>(clip.sourceInSubframeSamples);
        obj[QStringLiteral("startFrame")] = static_cast<qint64>(clip.startFrame);
        obj[QStringLiteral("startSubframeSamples")] = static_cast<qint64>(clip.startSubframeSamples);
        obj[QStringLiteral("durationFrames")] = static_cast<qint64>(clip.durationFrames);
        obj[QStringLiteral("durationSubframeSamples")] = static_cast<qint64>(clip.durationSubframeSamples);
        obj[QStringLiteral("trackIndex")] = clip.trackIndex;
        obj[QStringLiteral("zLevel")] = effectiveClipZLevel(clip);
        obj[QStringLiteral("zLevelUserSet")] = clip.zLevelUserSet;
        obj[QStringLiteral("playbackRate")] = clip.playbackRate;
        obj[QStringLiteral("videoEnabled")] = clip.videoEnabled;
        obj[QStringLiteral("audioEnabled")] = clip.audioEnabled;
        obj[QStringLiteral("color")] = clip.color.name(QColor::HexArgb);
        obj[QStringLiteral("brightness")] = clip.brightness;
        obj[QStringLiteral("contrast")] = clip.contrast;
        obj[QStringLiteral("saturation")] = clip.saturation;
        obj[QStringLiteral("opacity")] = clip.opacity;
        obj[QStringLiteral("baseTranslationX")] = clip.baseTranslationX;
        obj[QStringLiteral("baseTranslationY")] = clip.baseTranslationY;
        obj[QStringLiteral("baseRotation")] = clip.baseRotation;
        obj[QStringLiteral("baseScaleX")] = clip.baseScaleX;
        obj[QStringLiteral("baseScaleY")] = clip.baseScaleY;
        obj[QStringLiteral("speakerFramingEnabled")] = clip.speakerFramingEnabled;
        obj[QStringLiteral("speakerFramingBakedTargetXNorm")] = clip.speakerFramingBakedTargetXNorm;
        obj[QStringLiteral("speakerFramingBakedTargetYNorm")] = clip.speakerFramingBakedTargetYNorm;
        obj[QStringLiteral("speakerFramingBakedTargetBoxNorm")] = clip.speakerFramingBakedTargetBoxNorm;
        obj[QStringLiteral("speakerFramingMinConfidence")] = clip.speakerFramingMinConfidence;
        obj[QStringLiteral("speakerFramingManualTrackId")] = clip.speakerFramingManualTrackId;
        obj[QStringLiteral("speakerFramingManualStreamId")] = clip.speakerFramingManualStreamId;
        obj[QStringLiteral("speakerFramingCenterSmoothingFrames")] = clip.speakerFramingCenterSmoothingFrames;
        obj[QStringLiteral("speakerFramingZoomSmoothingFrames")] = clip.speakerFramingZoomSmoothingFrames;
        obj[QStringLiteral("speakerFramingSmoothingMode")] = clip.speakerFramingSmoothingMode;
        obj[QStringLiteral("speakerFramingCenterSmoothingStrength")] = clip.speakerFramingCenterSmoothingStrength;
        obj[QStringLiteral("speakerFramingZoomSmoothingStrength")] = clip.speakerFramingZoomSmoothingStrength;
        obj[QStringLiteral("speakerFramingGapHoldFrames")] = clip.speakerFramingGapHoldFrames;
        obj[QStringLiteral("speakerSectionMinimumWords")] = clip.speakerSectionMinimumWords;
        QJsonArray selectedFaceTrackIds;
        for (const int trackId : clip.selectedFaceTrackIds)
        {
            selectedFaceTrackIds.push_back(trackId);
        }
        obj[QStringLiteral("selectedFaceTrackIds")] = selectedFaceTrackIds;
        obj[QStringLiteral("transformSkipAwareTiming")] = clip.transformSkipAwareTiming;
        obj[QStringLiteral("effectSkipAwareTiming")] = clip.effectSkipAwareTiming;
        obj[QStringLiteral("surfaceBackground360")] = clip.surfaceBackground360;
        QJsonArray keyframes;
        for (const TimelineClip::TransformKeyframe &keyframe : clip.transformKeyframes)
        {
            QJsonObject keyframeObj;
            keyframeObj[QStringLiteral("frame")] = static_cast<qint64>(keyframe.frame);
            if (!keyframe.title.trimmed().isEmpty()) {
                keyframeObj[QStringLiteral("title")] = keyframe.title.trimmed();
            }
            keyframeObj[QStringLiteral("translationX")] = keyframe.translationX;
            keyframeObj[QStringLiteral("translationY")] = keyframe.translationY;
            keyframeObj[QStringLiteral("rotation")] = keyframe.rotation;
            keyframeObj[QStringLiteral("scaleX")] = keyframe.scaleX;
            keyframeObj[QStringLiteral("scaleY")] = keyframe.scaleY;
            keyframeObj[QStringLiteral("rotationX")] = keyframe.rotationX;
            keyframeObj[QStringLiteral("rotationY")] = keyframe.rotationY;
            keyframeObj[QStringLiteral("rotationZ")] = keyframe.rotationZ;
            keyframeObj[QStringLiteral("depth")] = keyframe.depth;
            keyframeObj[QStringLiteral("scale3D")] = keyframe.scale3D;
            keyframeObj[QStringLiteral("warpX")] = keyframe.warpX;
            keyframeObj[QStringLiteral("warpY")] = keyframe.warpY;
            keyframeObj[QStringLiteral("warpPerspective")] = keyframe.warpPerspective;
            keyframeObj[QStringLiteral("surfaceMode")] = keyframe.surfaceMode;
            keyframeObj[QStringLiteral("surfaceAmount")] = keyframe.surfaceAmount;
            keyframeObj[QStringLiteral("surfaceRadius")] = keyframe.surfaceRadius;
            keyframeObj[QStringLiteral("surfacePhase")] = keyframe.surfacePhase;
            keyframeObj[QStringLiteral("surfaceSegments")] = keyframe.surfaceSegments;
            keyframeObj[QStringLiteral("maskRepeatDeltaX")] = keyframe.maskRepeatDeltaX;
            keyframeObj[QStringLiteral("maskRepeatDeltaY")] = keyframe.maskRepeatDeltaY;
            keyframeObj[QStringLiteral("linearInterpolation")] = keyframe.linearInterpolation;
            keyframeObj[QStringLiteral("interpolationMode")] =
                keyframe.interpolationMode.trimmed().isEmpty()
                    ? (keyframe.linearInterpolation ? QStringLiteral("linear") : QStringLiteral("step"))
                    : keyframe.interpolationMode.trimmed();
            keyframes.push_back(keyframeObj);
        }
        obj[QStringLiteral("transformKeyframes")] = keyframes;
        QJsonArray warpKeyframes;
        for (const TimelineClip::WarpKeyframe& keyframe : clip.warpKeyframes)
        {
            QJsonObject keyframeObj;
            keyframeObj[QStringLiteral("frame")] = static_cast<qint64>(keyframe.frame);
            if (!keyframe.title.trimmed().isEmpty()) {
                keyframeObj[QStringLiteral("title")] = keyframe.title.trimmed();
            }
            keyframeObj[QStringLiteral("warpX")] = keyframe.warpX;
            keyframeObj[QStringLiteral("warpY")] = keyframe.warpY;
            keyframeObj[QStringLiteral("warpPerspective")] = keyframe.warpPerspective;
            keyframeObj[QStringLiteral("surfaceMode")] = keyframe.surfaceMode;
            keyframeObj[QStringLiteral("surfaceAmount")] = keyframe.surfaceAmount;
            keyframeObj[QStringLiteral("surfaceRadius")] = keyframe.surfaceRadius;
            keyframeObj[QStringLiteral("surfacePhase")] = keyframe.surfacePhase;
            keyframeObj[QStringLiteral("surfaceSegments")] = keyframe.surfaceSegments;
            keyframeObj[QStringLiteral("linearInterpolation")] = keyframe.linearInterpolation;
            keyframeObj[QStringLiteral("interpolationMode")] =
                keyframe.interpolationMode.trimmed().isEmpty()
                    ? (keyframe.linearInterpolation ? QStringLiteral("linear") : QStringLiteral("step"))
                    : keyframe.interpolationMode.trimmed();
            warpKeyframes.push_back(keyframeObj);
        }
        obj[QStringLiteral("warpKeyframes")] = warpKeyframes;
        QJsonArray speakerFramingEnabledKeyframes;
        for (const TimelineClip::BoolKeyframe& keyframe : clip.speakerFramingEnabledKeyframes)
        {
            QJsonObject keyframeObj;
            keyframeObj[QStringLiteral("frame")] = static_cast<qint64>(keyframe.frame);
            keyframeObj[QStringLiteral("enabled")] = keyframe.enabled;
            speakerFramingEnabledKeyframes.push_back(keyframeObj);
        }
        obj[QStringLiteral("speakerFramingEnabledKeyframes")] = speakerFramingEnabledKeyframes;
        QJsonArray speakerFramingKeyframes;
        for (const TimelineClip::TransformKeyframe &keyframe : clip.speakerFramingKeyframes)
        {
            QJsonObject keyframeObj;
            keyframeObj[QStringLiteral("frame")] = static_cast<qint64>(keyframe.frame);
            if (!keyframe.title.trimmed().isEmpty()) {
                keyframeObj[QStringLiteral("title")] = keyframe.title.trimmed();
            }
            keyframeObj[QStringLiteral("translationX")] = keyframe.translationX;
            keyframeObj[QStringLiteral("translationY")] = keyframe.translationY;
            keyframeObj[QStringLiteral("rotation")] = keyframe.rotation;
            keyframeObj[QStringLiteral("scaleX")] = keyframe.scaleX;
            keyframeObj[QStringLiteral("scaleY")] = keyframe.scaleY;
            keyframeObj[QStringLiteral("linearInterpolation")] = keyframe.linearInterpolation;
            speakerFramingKeyframes.push_back(keyframeObj);
        }
        obj[QStringLiteral("speakerFramingKeyframes")] = speakerFramingKeyframes;
        QJsonArray speakerFramingTargetKeyframes;
        for (const TimelineClip::TransformKeyframe &keyframe : clip.speakerFramingTargetKeyframes)
        {
            QJsonObject keyframeObj;
            keyframeObj[QStringLiteral("frame")] = static_cast<qint64>(keyframe.frame);
            if (!keyframe.title.trimmed().isEmpty()) {
                keyframeObj[QStringLiteral("title")] = keyframe.title.trimmed();
            }
            keyframeObj[QStringLiteral("translationX")] = keyframe.translationX;
            keyframeObj[QStringLiteral("translationY")] = keyframe.translationY;
            keyframeObj[QStringLiteral("rotation")] = keyframe.rotation;
            keyframeObj[QStringLiteral("scaleX")] = keyframe.scaleX;
            keyframeObj[QStringLiteral("scaleY")] = keyframe.scaleY;
            keyframeObj[QStringLiteral("linearInterpolation")] = keyframe.linearInterpolation;
            speakerFramingTargetKeyframes.push_back(keyframeObj);
        }
        obj[QStringLiteral("speakerFramingTargetKeyframes")] = speakerFramingTargetKeyframes;
        obj[QStringLiteral("gradingPreviewEnabled")] = clip.gradingPreviewEnabled;
        QJsonArray gradingKeyframes;
        for (const TimelineClip::GradingKeyframe &keyframe : clip.gradingKeyframes)
        {
            QJsonObject keyframeObj;
            keyframeObj[QStringLiteral("frame")] = static_cast<qint64>(keyframe.frame);
            keyframeObj[QStringLiteral("brightness")] = keyframe.brightness;
            keyframeObj[QStringLiteral("contrast")] = keyframe.contrast;
            keyframeObj[QStringLiteral("saturation")] = keyframe.saturation;
            keyframeObj[QStringLiteral("shadowsR")] = keyframe.shadowsR;
            keyframeObj[QStringLiteral("shadowsG")] = keyframe.shadowsG;
            keyframeObj[QStringLiteral("shadowsB")] = keyframe.shadowsB;
            keyframeObj[QStringLiteral("midtonesR")] = keyframe.midtonesR;
            keyframeObj[QStringLiteral("midtonesG")] = keyframe.midtonesG;
            keyframeObj[QStringLiteral("midtonesB")] = keyframe.midtonesB;
            keyframeObj[QStringLiteral("highlightsR")] = keyframe.highlightsR;
            keyframeObj[QStringLiteral("highlightsG")] = keyframe.highlightsG;
            keyframeObj[QStringLiteral("highlightsB")] = keyframe.highlightsB;
            auto pointsToJson = [](const QVector<QPointF>& points) {
                QJsonArray array;
                for (const QPointF& point : points) {
                    QJsonObject pointObj;
                    pointObj[QStringLiteral("x")] = point.x();
                    pointObj[QStringLiteral("y")] = point.y();
                    array.push_back(pointObj);
                }
                return array;
            };
            keyframeObj[QStringLiteral("curvePointsR")] = pointsToJson(keyframe.curvePointsR);
            keyframeObj[QStringLiteral("curvePointsG")] = pointsToJson(keyframe.curvePointsG);
            keyframeObj[QStringLiteral("curvePointsB")] = pointsToJson(keyframe.curvePointsB);
            keyframeObj[QStringLiteral("curvePointsLuma")] = pointsToJson(keyframe.curvePointsLuma);
            keyframeObj[QStringLiteral("curveThreePointLock")] = keyframe.curveThreePointLock;
            keyframeObj[QStringLiteral("curveSmoothingEnabled")] = keyframe.curveSmoothingEnabled;
            keyframeObj[QStringLiteral("linearInterpolation")] = keyframe.linearInterpolation;
            gradingKeyframes.push_back(keyframeObj);
        }
        obj[QStringLiteral("gradingKeyframes")] = gradingKeyframes;
        QJsonArray opacityKeyframes;
        for (const TimelineClip::OpacityKeyframe &keyframe : clip.opacityKeyframes)
        {
            QJsonObject keyframeObj;
            keyframeObj[QStringLiteral("frame")] = static_cast<qint64>(keyframe.frame);
            keyframeObj[QStringLiteral("opacity")] = keyframe.opacity;
            keyframeObj[QStringLiteral("linearInterpolation")] = keyframe.linearInterpolation;
            opacityKeyframes.push_back(keyframeObj);
        }
        obj[QStringLiteral("opacityKeyframes")] = opacityKeyframes;
        QJsonArray titleKeyframes;
        for (const TimelineClip::TitleKeyframe &keyframe : clip.titleKeyframes)
        {
            QJsonObject keyframeObj;
            keyframeObj[QStringLiteral("frame")] = static_cast<qint64>(keyframe.frame);
            keyframeObj[QStringLiteral("text")] = keyframe.text;
            keyframeObj[QStringLiteral("translationX")] = keyframe.translationX;
            keyframeObj[QStringLiteral("translationY")] = keyframe.translationY;
            keyframeObj[QStringLiteral("fontSize")] = keyframe.fontSize;
            keyframeObj[QStringLiteral("autoFitToOutput")] = keyframe.autoFitToOutput;
            keyframeObj[QStringLiteral("opacity")] = keyframe.opacity;
            keyframeObj[QStringLiteral("fontFamily")] = keyframe.fontFamily;
            keyframeObj[QStringLiteral("bold")] = keyframe.bold;
            keyframeObj[QStringLiteral("italic")] = keyframe.italic;
            keyframeObj[QStringLiteral("color")] = keyframe.color.name(QColor::HexArgb);
            keyframeObj[QStringLiteral("logoPath")] = keyframe.logoPath;
            keyframeObj[QStringLiteral("logoAfterTextArcFit")] = keyframe.logoAfterTextArcFit;
            keyframeObj[QStringLiteral("logoArcPaddingDegrees")] = keyframe.logoArcPaddingDegrees;
            keyframeObj[QStringLiteral("logoScale")] = keyframe.logoScale;
            keyframeObj[QStringLiteral("hideReverseFacing")] = keyframe.hideReverseFacing;
            keyframeObj[QStringLiteral("textMaterialStyle")] =
                titleMaterialStyleToJson(keyframe.textMaterialStyle);
            keyframeObj[QStringLiteral("textPatternImagePath")] = keyframe.textPatternImagePath;
            keyframeObj[QStringLiteral("textPatternScale")] = keyframe.textPatternScale;
            keyframeObj[QStringLiteral("dropShadowEnabled")] = keyframe.dropShadowEnabled;
            keyframeObj[QStringLiteral("dropShadowColor")] =
                keyframe.dropShadowColor.name(QColor::HexArgb);
            keyframeObj[QStringLiteral("dropShadowOpacity")] = keyframe.dropShadowOpacity;
            keyframeObj[QStringLiteral("dropShadowOffsetX")] = keyframe.dropShadowOffsetX;
            keyframeObj[QStringLiteral("dropShadowOffsetY")] = keyframe.dropShadowOffsetY;
            keyframeObj[QStringLiteral("windowEnabled")] = keyframe.windowEnabled;
            keyframeObj[QStringLiteral("windowColor")] =
                keyframe.windowColor.name(QColor::HexArgb);
            keyframeObj[QStringLiteral("windowOpacity")] = keyframe.windowOpacity;
            keyframeObj[QStringLiteral("windowPadding")] = keyframe.windowPadding;
            keyframeObj[QStringLiteral("windowWidth")] = keyframe.windowWidth;
            keyframeObj[QStringLiteral("windowFrameEnabled")] = keyframe.windowFrameEnabled;
            keyframeObj[QStringLiteral("windowFrameColor")] =
                keyframe.windowFrameColor.name(QColor::HexArgb);
            keyframeObj[QStringLiteral("windowFrameOpacity")] = keyframe.windowFrameOpacity;
            keyframeObj[QStringLiteral("windowFrameWidth")] = keyframe.windowFrameWidth;
            keyframeObj[QStringLiteral("windowFrameGap")] = keyframe.windowFrameGap;
            keyframeObj[QStringLiteral("windowFrameMaterialStyle")] =
                titleMaterialStyleToJson(keyframe.windowFrameMaterialStyle);
            keyframeObj[QStringLiteral("windowFramePatternImagePath")] = keyframe.windowFramePatternImagePath;
            keyframeObj[QStringLiteral("windowFramePatternScale")] = keyframe.windowFramePatternScale;
            keyframeObj[QStringLiteral("vulkan3DEnabled")] = keyframe.vulkan3DEnabled;
            keyframeObj[QStringLiteral("vulkan3DExtrudeEnabled")] = keyframe.vulkan3DExtrudeEnabled;
            keyframeObj[QStringLiteral("textExtrudeMode")] =
                textExtrudeModeToJson(keyframe.textExtrudeMode);
            keyframeObj[QStringLiteral("vulkan3DExtrudeDepth")] = keyframe.vulkan3DExtrudeDepth;
            keyframeObj[QStringLiteral("vulkan3DBevelScale")] = keyframe.vulkan3DBevelScale;
            keyframeObj[QStringLiteral("vulkan3DMeshQuality")] = keyframe.vulkan3DMeshQuality;
            keyframeObj[QStringLiteral("vulkan3DYawDegrees")] = keyframe.vulkan3DYawDegrees;
            keyframeObj[QStringLiteral("vulkan3DPitchDegrees")] = keyframe.vulkan3DPitchDegrees;
            keyframeObj[QStringLiteral("vulkan3DRollDegrees")] = keyframe.vulkan3DRollDegrees;
            keyframeObj[QStringLiteral("vulkan3DDepth")] = keyframe.vulkan3DDepth;
            keyframeObj[QStringLiteral("vulkan3DScale")] = keyframe.vulkan3DScale;
            keyframeObj[QStringLiteral("surfaceBrightness")] = keyframe.surfaceBrightness;
            keyframeObj[QStringLiteral("warpX")] = keyframe.warpX;
            keyframeObj[QStringLiteral("warpY")] = keyframe.warpY;
            keyframeObj[QStringLiteral("warpPerspective")] = keyframe.warpPerspective;
            keyframeObj[QStringLiteral("linearInterpolation")] = keyframe.linearInterpolation;
            titleKeyframes.push_back(keyframeObj);
        }
        obj[QStringLiteral("titleKeyframes")] = titleKeyframes;
        obj[QStringLiteral("titleLifetimeEffect")] =
            titleLifetimeEffectToJson(clip.titleLifetimeEffect);
        obj[QStringLiteral("titleLifetimeEffectFlySeconds")] =
            qBound<qreal>(0.05, clip.titleLifetimeEffectFlySeconds, 10.0);
        obj[QStringLiteral("speakerTitleEngineActive")] = clip.speakerTitleEngineActive;
        QJsonObject transcriptOverlayObj;
        transcriptOverlayObj[QStringLiteral("enabled")] = clip.transcriptOverlay.enabled;
        transcriptOverlayObj[QStringLiteral("showBackground")] = clip.transcriptOverlay.showBackground;
        transcriptOverlayObj[QStringLiteral("backgroundOpacity")] = clip.transcriptOverlay.backgroundOpacity;
        transcriptOverlayObj[QStringLiteral("backgroundCornerRadius")] = clip.transcriptOverlay.backgroundCornerRadius;
        transcriptOverlayObj[QStringLiteral("backgroundPadding")] = clip.transcriptOverlay.backgroundPadding;
        transcriptOverlayObj[QStringLiteral("backgroundFrameEnabled")] = clip.transcriptOverlay.backgroundFrameEnabled;
        transcriptOverlayObj[QStringLiteral("backgroundFrameColor")] = clip.transcriptOverlay.backgroundFrameColor.name(QColor::HexArgb);
        transcriptOverlayObj[QStringLiteral("backgroundFrameOpacity")] = clip.transcriptOverlay.backgroundFrameOpacity;
        transcriptOverlayObj[QStringLiteral("backgroundFrameWidth")] = clip.transcriptOverlay.backgroundFrameWidth;
        transcriptOverlayObj[QStringLiteral("backgroundFrameGap")] = clip.transcriptOverlay.backgroundFrameGap;
        transcriptOverlayObj[QStringLiteral("showShadow")] = clip.transcriptOverlay.showShadow;
        transcriptOverlayObj[QStringLiteral("shadowColor")] =
            clip.transcriptOverlay.shadowColor.name(QColor::HexArgb);
        transcriptOverlayObj[QStringLiteral("shadowOpacity")] = clip.transcriptOverlay.shadowOpacity;
        transcriptOverlayObj[QStringLiteral("shadowOffsetX")] = clip.transcriptOverlay.shadowOffsetX;
        transcriptOverlayObj[QStringLiteral("shadowOffsetY")] = clip.transcriptOverlay.shadowOffsetY;
        transcriptOverlayObj[QStringLiteral("textOutlineEnabled")] = clip.transcriptOverlay.textOutlineEnabled;
        transcriptOverlayObj[QStringLiteral("textOutlineWidth")] = clip.transcriptOverlay.textOutlineWidth;
        transcriptOverlayObj[QStringLiteral("textOutlineColor")] =
            clip.transcriptOverlay.textOutlineColor.name(QColor::HexArgb);
        transcriptOverlayObj[QStringLiteral("textOutlineOpacity")] = clip.transcriptOverlay.textOutlineOpacity;
        transcriptOverlayObj[QStringLiteral("textExtrudeMode")] =
            textExtrudeModeToJson(clip.transcriptOverlay.textExtrudeMode);
        transcriptOverlayObj[QStringLiteral("textExtrudeDepth")] = clip.transcriptOverlay.textExtrudeDepth;
        transcriptOverlayObj[QStringLiteral("textExtrudeBevelScale")] =
            clip.transcriptOverlay.textExtrudeBevelScale;
        transcriptOverlayObj[QStringLiteral("subtitleEffectPreset")] =
            effectPresetToJson(clip.transcriptOverlay.subtitleEffectPreset);
        transcriptOverlayObj[QStringLiteral("subtitleEffectRows")] =
            clip.transcriptOverlay.subtitleEffectRows;
        transcriptOverlayObj[QStringLiteral("subtitleEffectSpeed")] =
            clip.transcriptOverlay.subtitleEffectSpeed;
        transcriptOverlayObj[QStringLiteral("subtitleEffectScale")] =
            clip.transcriptOverlay.subtitleEffectScale;
        transcriptOverlayObj[QStringLiteral("showSpeakerTitle")] = clip.transcriptOverlay.showSpeakerTitle;
        transcriptOverlayObj[QStringLiteral("highlightCurrentWord")] = clip.transcriptOverlay.highlightCurrentWord;
        transcriptOverlayObj[QStringLiteral("autoScroll")] = clip.transcriptOverlay.autoScroll;
        transcriptOverlayObj[QStringLiteral("useManualPlacement")] = clip.transcriptOverlay.useManualPlacement;
        transcriptOverlayObj[QStringLiteral("translationX")] = clip.transcriptOverlay.placement.translationX;
        transcriptOverlayObj[QStringLiteral("translationY")] = clip.transcriptOverlay.placement.translationY;
        transcriptOverlayObj[QStringLiteral("boxWidth")] = clip.transcriptOverlay.boxWidth;
        transcriptOverlayObj[QStringLiteral("boxHeight")] = clip.transcriptOverlay.boxHeight;
        transcriptOverlayObj[QStringLiteral("maxLines")] = clip.transcriptOverlay.maxLines;
        transcriptOverlayObj[QStringLiteral("maxCharsPerLine")] = clip.transcriptOverlay.maxCharsPerLine;
        transcriptOverlayObj[QStringLiteral("fontFamily")] = clip.transcriptOverlay.fontFamily;
        transcriptOverlayObj[QStringLiteral("fontPointSize")] = clip.transcriptOverlay.fontPointSize;
        transcriptOverlayObj[QStringLiteral("bold")] = clip.transcriptOverlay.bold;
        transcriptOverlayObj[QStringLiteral("italic")] = clip.transcriptOverlay.italic;
        transcriptOverlayObj[QStringLiteral("textColor")] =
            clip.transcriptOverlay.textColor.name(QColor::HexArgb);
        transcriptOverlayObj[QStringLiteral("textOpacity")] = clip.transcriptOverlay.textOpacity;
        transcriptOverlayObj[QStringLiteral("backgroundColor")] =
            clip.transcriptOverlay.backgroundColor.name(QColor::HexArgb);
        transcriptOverlayObj[QStringLiteral("highlightColor")] =
            clip.transcriptOverlay.highlightColor.name(QColor::HexArgb);
        transcriptOverlayObj[QStringLiteral("highlightTextColor")] =
            clip.transcriptOverlay.highlightTextColor.name(QColor::HexArgb);
        obj[QStringLiteral("transcriptOverlay")] = transcriptOverlayObj;
        obj[QStringLiteral("fadeSamples")] = clip.fadeSamples;
        obj[QStringLiteral("locked")] = clip.locked;
        obj[QStringLiteral("maskEnabled")] = clip.maskEnabled;
        obj[QStringLiteral("maskFramesDir")] = clip.maskFramesDir;
        obj[QStringLiteral("maskOriginalFramesDir")] = clip.maskOriginalFramesDir;
        QJsonArray fuzzyRemoveEdits;
        for (const TimelineClip::MaskFuzzyRemoveEdit& edit : clip.maskFuzzyRemoveEdits) {
            fuzzyRemoveEdits.push_back(QJsonObject{
                {QStringLiteral("recipeHash"), edit.recipeHash},
                {QStringLiteral("algorithm"), edit.algorithm},
                {QStringLiteral("sourceSidecarDirectory"), edit.sourceSidecarDirectory},
                {QStringLiteral("materializedSidecarDirectory"), edit.materializedSidecarDirectory},
                {QStringLiteral("sourceFrame"), static_cast<qint64>(edit.sourceFrame)},
                {QStringLiteral("sourcePresentationTimestamp"),
                 static_cast<qint64>(edit.sourcePresentationTimestamp)},
                {QStringLiteral("seedMaskOrdinal"), static_cast<qint64>(edit.seedMaskOrdinal)},
                {QStringLiteral("firstMaskOrdinal"), static_cast<qint64>(edit.firstMaskOrdinal)},
                {QStringLiteral("lastMaskOrdinal"), static_cast<qint64>(edit.lastMaskOrdinal)},
                {QStringLiteral("xNorm"), edit.xNorm},
                {QStringLiteral("yNorm"), edit.yNorm},
                {QStringLiteral("spatialReachPixels"), edit.spatialReachPixels},
                {QStringLiteral("temporalReachFrames"), edit.temporalReachFrames},
                {QStringLiteral("foregroundThreshold"), edit.foregroundThreshold},
                {QStringLiteral("maximumAreaGrowth"), edit.maximumAreaGrowth},
                {QStringLiteral("minimumAreaRatio"), edit.minimumAreaRatio},
                {QStringLiteral("maximumFrameFraction"), edit.maximumFrameFraction},
                {QStringLiteral("ambiguityRatio"), edit.ambiguityRatio},
                {QStringLiteral("changedFrames"), edit.changedFrames},
                {QStringLiteral("removedPixels"), edit.removedPixels}});
        }
        obj[QStringLiteral("maskFuzzyRemoveEdits")] = fuzzyRemoveEdits;
        obj[QStringLiteral("maskFeather")] = clip.maskFeather;
        obj[QStringLiteral("maskFeatherGamma")] = clip.maskFeatherGamma;
        obj[QStringLiteral("maskFeatherFalloff")] = clip.maskFeatherFalloff;
        obj[QStringLiteral("maskEdgeGrayAmount")] = clip.maskEdgeGrayAmount;
        obj[QStringLiteral("maskEdgeGrayWidth")] = clip.maskEdgeGrayWidth;
        obj[QStringLiteral("maskEdgeGrayGamma")] = clip.maskEdgeGrayGamma;
        obj[QStringLiteral("maskDilate")] = clip.maskDilate;
        obj[QStringLiteral("maskErode")] = clip.maskErode;
        obj[QStringLiteral("maskBlur")] = clip.maskBlur;
        obj[QStringLiteral("maskTemporalStabilizeEnabled")] =
            clip.maskTemporalStabilizeEnabled;
        obj[QStringLiteral("maskTemporalStabilizeStrength")] =
            clip.maskTemporalStabilizeStrength;
        obj[QStringLiteral("maskTemporalStabilizeMotionRadius")] =
            clip.maskTemporalStabilizeMotionRadius;
        obj[QStringLiteral("maskInvert")] = clip.maskInvert;
        obj[QStringLiteral("maskShowOnly")] = clip.maskShowOnly;
        obj[QStringLiteral("maskOpacity")] = clip.maskOpacity;
        obj[QStringLiteral("maskDropShadowEnabled")] = clip.maskDropShadowEnabled;
        obj[QStringLiteral("maskDropShadowRadius")] = clip.maskDropShadowRadius;
        obj[QStringLiteral("maskDropShadowOffsetX")] = clip.maskDropShadowOffsetX;
        obj[QStringLiteral("maskDropShadowOffsetY")] = clip.maskDropShadowOffsetY;
        obj[QStringLiteral("maskDropShadowOpacity")] = clip.maskDropShadowOpacity;
        obj[QStringLiteral("maskForegroundLayerEnabled")] = clip.maskForegroundLayerEnabled;
        obj[QStringLiteral("maskRepeatEnabled")] = clip.maskRepeatEnabled;
        obj[QStringLiteral("maskRepeatDeltaX")] = clip.maskRepeatDeltaX;
        obj[QStringLiteral("maskRepeatDeltaY")] = clip.maskRepeatDeltaY;
        obj[QStringLiteral("edgeFillEffect")] =
            backgroundFillEffectToString(clip.edgeFillEffect);
        obj[QStringLiteral("edgeFillPixels")] = clip.edgeFillPixels;
        obj[QStringLiteral("edgeFillPower")] = clip.edgeFillPower;
        obj[QStringLiteral("edgeFillOpacity")] = clip.edgeFillOpacity;
        obj[QStringLiteral("edgeFillBrightness")] = clip.edgeFillBrightness;
        obj[QStringLiteral("edgeFillSaturation")] = clip.edgeFillSaturation;
        obj[QStringLiteral("effectPreset")] = effectPresetToJson(clip.effectPreset);
        obj[QStringLiteral("effectEnabled")] = clip.effectEnabled;
        QJsonArray effectEnabledKeyframes;
        for (const TimelineClip::BoolKeyframe& keyframe : clip.effectEnabledKeyframes) {
            effectEnabledKeyframes.push_back(QJsonObject{
                {QStringLiteral("frame"), static_cast<qint64>(keyframe.frame)},
                {QStringLiteral("enabled"), keyframe.enabled}});
        }
        obj[QStringLiteral("effectEnabledKeyframes")] = effectEnabledKeyframes;
        QJsonArray effectParameterKeyframes;
        for (const TimelineClip::EffectParameterKeyframe& keyframe : clip.effectParameterKeyframes) {
            effectParameterKeyframes.push_back(QJsonObject{
                {QStringLiteral("frame"), static_cast<qint64>(keyframe.frame)},
                {QStringLiteral("effectPreset"), effectPresetToJson(keyframe.effectPreset)},
                {QStringLiteral("effectPresetKeyframed"), keyframe.effectPresetKeyframed},
                {QStringLiteral("effectRows"), keyframe.effectRows},
                {QStringLiteral("effectSpeed"), keyframe.effectSpeed},
                {QStringLiteral("effectScale"), keyframe.effectScale},
                {QStringLiteral("effectAlternateDirection"), keyframe.effectAlternateDirection},
                {QStringLiteral("differenceReferenceFrames"), keyframe.differenceReferenceFrames},
                {QStringLiteral("differenceThreshold"), keyframe.differenceThreshold},
                {QStringLiteral("differenceSoftness"), keyframe.differenceSoftness},
                {QStringLiteral("temporalEchoCount"), keyframe.temporalEchoCount},
                {QStringLiteral("temporalEchoSpacingFrames"), keyframe.temporalEchoSpacingFrames},
                {QStringLiteral("temporalEchoDecay"), keyframe.temporalEchoDecay},
                {QStringLiteral("tilingPattern"), tilingPatternToJson(keyframe.tilingPattern)},
                {QStringLiteral("tilingSpacing"), keyframe.tilingSpacing},
                {QStringLiteral("tilingWrap"), keyframe.tilingWrap},
                {QStringLiteral("tilingUseMaskBounds"), keyframe.tilingUseMaskBounds},
                {QStringLiteral("tilingMaskIslandSigma"), keyframe.tilingMaskIslandSigma},
                {QStringLiteral("smoothEdgeCurvePoints"), curvePointsToJson(keyframe.smoothEdgeCurvePoints)},
                {QStringLiteral("effectModulationMode"), keyframe.effectModulationMode},
                {QStringLiteral("effectModulationTarget"), keyframe.effectModulationTarget},
                {QStringLiteral("effectModulationAmount"), keyframe.effectModulationAmount},
                {QStringLiteral("effectModulationRate"), keyframe.effectModulationRate},
                {QStringLiteral("effectModulationPhaseDegrees"), keyframe.effectModulationPhaseDegrees},
                {QStringLiteral("effectSkipAwareTiming"), keyframe.effectSkipAwareTiming},
                {QStringLiteral("linearInterpolation"), keyframe.linearInterpolation}});
        }
        obj[QStringLiteral("effectParameterKeyframes")] = effectParameterKeyframes;
        obj[QStringLiteral("effectModulationMode")] = clip.effectModulationMode;
        obj[QStringLiteral("effectModulationTarget")] = clip.effectModulationTarget;
        obj[QStringLiteral("effectModulationAmount")] = clip.effectModulationAmount;
        obj[QStringLiteral("effectModulationRate")] = clip.effectModulationRate;
        obj[QStringLiteral("effectModulationPhaseDegrees")] =
            clip.effectModulationPhaseDegrees;
        obj[QStringLiteral("effectRows")] = clip.effectRows;
        obj[QStringLiteral("effectSpeed")] = clip.effectSpeed;
        obj[QStringLiteral("effectScale")] = clip.effectScale;
        obj[QStringLiteral("effectAlternateDirection")] = clip.effectAlternateDirection;
        obj[QStringLiteral("differenceReferenceFrames")] = clip.differenceReferenceFrames;
        obj[QStringLiteral("differenceThreshold")] = clip.differenceThreshold;
        obj[QStringLiteral("differenceSoftness")] = clip.differenceSoftness;
        obj[QStringLiteral("temporalEchoCount")] = clip.temporalEchoCount;
        obj[QStringLiteral("temporalEchoSpacingFrames")] = clip.temporalEchoSpacingFrames;
        obj[QStringLiteral("temporalEchoDecay")] = clip.temporalEchoDecay;
        obj[QStringLiteral("tilingPattern")] = tilingPatternToJson(clip.tilingPattern);
        obj[QStringLiteral("tilingSpacing")] = clip.tilingSpacing;
        obj[QStringLiteral("tilingWrap")] = clip.tilingWrap;
        obj[QStringLiteral("tilingUseMaskBounds")] = clip.tilingUseMaskBounds;
        obj[QStringLiteral("tilingMaskIslandSigma")] = clip.tilingMaskIslandSigma;
        obj[QStringLiteral("maskBoundingBoxPreview")] = clip.maskBoundingBoxPreview;
        obj[QStringLiteral("smoothEdgeCurvePoints")] =
            curvePointsToJson(clip.smoothEdgeCurvePoints);
        obj[QStringLiteral("effectParameterSets")] = clip.effectParameterSets;
        QJsonArray correctionPolygons;
        for (const TimelineClip::CorrectionPolygon& polygon : clip.correctionPolygons) {
            if (polygon.pointsNormalized.size() < 3) {
                continue;
            }
            QJsonObject polygonObj;
            polygonObj[QStringLiteral("enabled")] = polygon.enabled;
            polygonObj[QStringLiteral("startFrame")] = static_cast<qint64>(qMax<int64_t>(0, polygon.startFrame));
            polygonObj[QStringLiteral("endFrame")] = static_cast<qint64>(polygon.endFrame);
            QJsonArray points;
            for (const QPointF& point : polygon.pointsNormalized) {
                QJsonObject pointObj;
                pointObj[QStringLiteral("x")] = point.x();
                pointObj[QStringLiteral("y")] = point.y();
                points.push_back(pointObj);
            }
            polygonObj[QStringLiteral("points")] = points;
            correctionPolygons.push_back(polygonObj);
        }
        obj[QStringLiteral("correctionPolygons")] = correctionPolygons;
        return obj;
    }

TimelineClip clipFromJson(const QJsonObject &obj)
    {
        TimelineClip clip;
        const bool hasSourceFps = obj.contains(QStringLiteral("sourceFps"));
        clip.id = obj.value(QStringLiteral("id")).toString();
        clip.clipRole = clipRoleFromJson(obj.value(QStringLiteral("clipRole")).toString(QStringLiteral("media")));
        clip.linkedSourceClipId = obj.value(QStringLiteral("linkedSourceClipId")).toString().trimmed();
        clip.generatedFromMaskId = obj.value(QStringLiteral("generatedFromMaskId")).toString().trimmed();
        clip.syncLockedToSource = obj.value(QStringLiteral("syncLockedToSource")).toBool(false);
        clip.sourceTransformLocked = obj.value(QStringLiteral("sourceTransformLocked")).toBool(false);
        clip.filePath = obj.value(QStringLiteral("filePath")).toString();
        clip.proxyPath = obj.value(QStringLiteral("proxyPath")).toString();
        clip.useProxy = obj.value(QStringLiteral("useProxy")).toBool(true);
        clip.label = obj.value(QStringLiteral("label")).toString(QFileInfo(clip.filePath).fileName());
        clip.mediaType = clipMediaTypeFromString(obj.value(QStringLiteral("mediaType")).toString());
        clip.sourceKind = mediaSourceKindFromString(obj.value(QStringLiteral("sourceKind")).toString());
        clip.hasAudio = obj.value(QStringLiteral("hasAudio")).toBool(false);
        clip.audioSourceMode = obj.value(QStringLiteral("audioSourceMode")).toString(QStringLiteral("embedded"));
        clip.audioSourcePath = obj.value(QStringLiteral("audioSourcePath")).toString();
        clip.audioSourceOriginalPath = obj.value(QStringLiteral("audioSourceOriginalPath")).toString();
        clip.audioSourceStatus = obj.value(QStringLiteral("audioSourceStatus")).toString(QStringLiteral("unknown"));
        clip.audioStreamIndex = obj.value(QStringLiteral("audioStreamIndex")).toInt(-1);
        clip.transcriptActiveCutPath =
            obj.value(QStringLiteral("transcriptActiveCutPath")).toString();
        clip.audioBusId = obj.value(QStringLiteral("audioBusId")).toString();
        clip.audioGain = qBound<qreal>(0.0, obj.value(QStringLiteral("audioGain")).toDouble(1.0), 4.0);
        clip.audioPan = qBound<qreal>(-1.0, obj.value(QStringLiteral("audioPan")).toDouble(0.0), 1.0);
        clip.audioSolo = obj.value(QStringLiteral("audioSolo")).toBool(false);
        clip.audioSpeechFilterAware =
            obj.value(QStringLiteral("audioSpeechFilterAware")).toBool(false);
        clip.beatRhythmId = obj.value(QStringLiteral("beatRhythmId")).toString().trimmed();
        clip.beatVolume = qBound<qreal>(
            0.0,
            obj.value(QStringLiteral("beatVolume")).toDouble(clip.audioGain),
            4.0);
        clip.beatBars = qBound(1, obj.value(QStringLiteral("beatBars")).toInt(8), 64);
        clip.beatSwing = qBound<qreal>(
            -0.95,
            obj.value(QStringLiteral("beatSwing")).toDouble(0.0),
            0.95);
        clip.audioDynamicsSet =
            obj.value(QStringLiteral("audioDynamicsSet"))
                .toBool(obj.contains(QStringLiteral("audioDynamics")));
        if (obj.value(QStringLiteral("audioDynamics")).isObject()) {
            clip.audioDynamics = audioDynamicsFromJson(
                obj.value(QStringLiteral("audioDynamics")).toObject());
        }
        clip.audioLinkedToVideo = obj.value(QStringLiteral("audioLinkedToVideo")).toBool(true);
        clip.audioSourceLastVerifiedMs =
            obj.value(QStringLiteral("audioSourceLastVerifiedMs")).toVariant().toLongLong();
        clip.sourceFps = obj.value(QStringLiteral("sourceFps"))
                             .toDouble(static_cast<double>(kTimelineFps));
        clip.sourceDurationFrames = obj.value(QStringLiteral("sourceDurationFrames")).toVariant().toLongLong();
        const QSize storedSourceFrameSize(obj.value(QStringLiteral("sourceFrameWidth")).toInt(),
                                          obj.value(QStringLiteral("sourceFrameHeight")).toInt());
        clip.sourceFrameSize = storedSourceFrameSize.isEmpty() ? QSize() : storedSourceFrameSize;
        clip.sourceInFrame = obj.value(QStringLiteral("sourceInFrame")).toVariant().toLongLong();
        clip.sourceInSubframeSamples = obj.value(QStringLiteral("sourceInSubframeSamples")).toVariant().toLongLong();
        clip.startFrame = obj.value(QStringLiteral("startFrame")).toVariant().toLongLong();
        clip.startSubframeSamples = obj.value(QStringLiteral("startSubframeSamples")).toVariant().toLongLong();
        clip.durationFrames = obj.value(QStringLiteral("durationFrames")).toVariant().toLongLong();
        clip.durationSubframeSamples = obj.value(QStringLiteral("durationSubframeSamples")).toVariant().toLongLong();
        clip.trackIndex = obj.value(QStringLiteral("trackIndex")).toInt(-1);
        clip.zLevel = obj.contains(QStringLiteral("zLevel"))
            ? obj.value(QStringLiteral("zLevel")).toInt()
            : TimelineClip::kAutomaticZLevel;
        clip.zLevelUserSet = obj.value(QStringLiteral("zLevelUserSet")).toBool(false);
        clip.playbackRate = obj.value(QStringLiteral("playbackRate")).toDouble(1.0);
        clip.videoEnabled = obj.value(QStringLiteral("videoEnabled")).toBool(true);
        clip.audioEnabled = obj.value(QStringLiteral("audioEnabled")).toBool(true);
        if (clip.durationFrames == 0)
            clip.durationFrames = 120;
        if (clip.mediaType == ClipMediaType::Unknown && !clip.filePath.isEmpty())
        {
            const MediaProbeResult probe = probeMediaFile(clip.filePath, clip.durationFrames / kTimelineFps);
            clip.mediaType = probe.mediaType;
            clip.sourceKind = probe.sourceKind;
            clip.hasAudio = probe.hasAudio;
            clip.sourceFps = probe.fps;
            clip.sourceFrameSize = probe.frameSize;
            const qreal sourceFps = probe.fps > 0.001 ? probe.fps : static_cast<qreal>(kTimelineFps);
            clip.durationFrames = qMax<int64_t>(
                1,
                qRound64((static_cast<qreal>(qMax<int64_t>(1, probe.durationFrames)) / sourceFps) *
                         static_cast<qreal>(kTimelineFps)));
            clip.sourceDurationFrames = probe.durationFrames;
        }
        if (!hasSourceFps && !clip.filePath.isEmpty()) {
            const MediaProbeResult probe = probeMediaFile(clip.filePath, clip.durationFrames / kTimelineFps);
            if (probe.fps > 0.001) {
                clip.sourceFps = probe.fps;
            }
            if (probe.frameSize.isValid()) {
                clip.sourceFrameSize = probe.frameSize;
            }
        }
        if (clip.mediaType != ClipMediaType::Video) {
            clip.useProxy = false;
        }
        if (!clip.filePath.isEmpty() &&
            clip.mediaType != ClipMediaType::Image &&
            clip.mediaType != ClipMediaType::Title) {
            const bool lookedLikeFullSourceDuration = clipLooksLikeFullSourceDuration(clip);
            const MediaProbeResult probe = probeMediaFile(clip.filePath, clip.durationFrames / kTimelineFps);
            if (probe.fps > 0.001) {
                const bool suspiciousLegacySourceFps =
                    qAbs(clip.sourceFps - static_cast<qreal>(kTimelineFps)) <= 0.001 &&
                    qAbs(probe.fps - clip.sourceFps) > 0.01;
                if (suspiciousLegacySourceFps) {
                    clip.sourceFps = probe.fps;
                }
            }
            if (probe.durationFrames > 0 &&
                (clip.sourceDurationFrames <= 0 ||
                 qAbs(probe.durationFrames - clip.sourceDurationFrames) > 1)) {
                clip.sourceDurationFrames = probe.durationFrames;
            }
            if (probe.frameSize.isValid()) {
                clip.sourceFrameSize = probe.frameSize;
            }
            if (lookedLikeFullSourceDuration && clip.sourceDurationFrames > 0) {
                clip.durationFrames =
                    timelineFramesFromSourceFrames(clip.sourceDurationFrames, clip.sourceFps);
            }
            const bool looksLikeLegacyDuration =
                clip.sourceDurationFrames > 0 &&
                qAbs(clip.durationFrames - clip.sourceDurationFrames) <= 1;
            if (looksLikeLegacyDuration &&
                clip.sourceFps > 0.001 &&
                qAbs(clip.sourceFps - static_cast<qreal>(kTimelineFps)) > 0.001) {
                clip.durationFrames = qMax<int64_t>(
                    1,
                    qRound64((static_cast<qreal>(clip.sourceDurationFrames) / clip.sourceFps) *
                             static_cast<qreal>(kTimelineFps)));
            }
        }
        if (!clip.sourceFrameSize.isValid() &&
            !clip.filePath.isEmpty() &&
            clip.mediaType != ClipMediaType::Audio &&
            clip.mediaType != ClipMediaType::Title) {
            if (clip.mediaType == ClipMediaType::Image) {
                QImageReader reader(clip.filePath);
                const QSize imageSize = reader.size();
                if (imageSize.isValid()) {
                    clip.sourceFrameSize = imageSize;
                }
            }
            if (!clip.sourceFrameSize.isValid()) {
                const MediaProbeResult probe = probeMediaFile(clip.filePath, clip.durationFrames / kTimelineFps);
                if (probe.frameSize.isValid()) {
                    clip.sourceFrameSize = probe.frameSize;
                }
            }
        }
        if (clip.sourceDurationFrames <= 0)
        {
            clip.sourceDurationFrames = clip.sourceInFrame + clip.durationFrames;
        }
        normalizeClipTiming(clip);
        clip.color = QColor(obj.value(QStringLiteral("color")).toString());
        if (!clip.color.isValid())
        {
            clip.color = QColor::fromHsv(static_cast<int>(qHash(clip.filePath) % 360), 160, 220, 220);
        }
        if (clip.mediaType == ClipMediaType::Audio)
        {
            clip.color = QColor(QStringLiteral("#2f7f93"));
        }
        clip.brightness = obj.value(QStringLiteral("brightness")).toDouble(0.0);
        clip.contrast = obj.value(QStringLiteral("contrast")).toDouble(1.0);
        clip.saturation = obj.value(QStringLiteral("saturation")).toDouble(1.0);
        clip.opacity = obj.value(QStringLiteral("opacity")).toDouble(1.0);
        clip.baseTranslationX = obj.value(QStringLiteral("baseTranslationX")).toDouble(0.0);
        clip.baseTranslationY = obj.value(QStringLiteral("baseTranslationY")).toDouble(0.0);
        clip.baseRotation = obj.value(QStringLiteral("baseRotation")).toDouble(0.0);
        clip.baseScaleX = obj.value(QStringLiteral("baseScaleX")).toDouble(1.0);
        clip.baseScaleY = obj.value(QStringLiteral("baseScaleY")).toDouble(1.0);
        clip.speakerFramingEnabled = obj.value(QStringLiteral("speakerFramingEnabled")).toBool(false);
        clip.speakerFramingBakedTargetXNorm = obj.value(QStringLiteral("speakerFramingBakedTargetXNorm"))
            .toDouble(0.5);
        clip.speakerFramingBakedTargetYNorm = obj.value(QStringLiteral("speakerFramingBakedTargetYNorm"))
            .toDouble(0.35);
        clip.speakerFramingBakedTargetBoxNorm = obj.value(QStringLiteral("speakerFramingBakedTargetBoxNorm"))
            .toDouble(-1.0);
        clip.speakerFramingMinConfidence = obj.value(QStringLiteral("speakerFramingMinConfidence")).toDouble(0.08);
        clip.speakerFramingManualTrackId =
            obj.value(QStringLiteral("speakerFramingManualTrackId")).toInt(-1);
        clip.speakerFramingManualStreamId =
            obj.value(QStringLiteral("speakerFramingManualStreamId")).toString().trimmed();
        clip.speakerFramingCenterSmoothingFrames =
            qBound(0,
                   obj.value(QStringLiteral("speakerFramingCenterSmoothingFrames")).toInt(0),
                   TimelineClip::kSpeakerFramingSmoothingMaxFrames);
        clip.speakerFramingZoomSmoothingFrames =
            qBound(0,
                   obj.value(QStringLiteral("speakerFramingZoomSmoothingFrames")).toInt(0),
                   TimelineClip::kSpeakerFramingSmoothingMaxFrames);
        clip.speakerFramingSmoothingMode =
            obj.value(QStringLiteral("speakerFramingSmoothingMode")).toInt(0);
        const qreal legacySmoothingStrength =
            obj.value(QStringLiteral("speakerFramingSmoothingStrength")).toDouble(1.0);
        clip.speakerFramingCenterSmoothingStrength =
            qBound<qreal>(
                0.0,
                obj.value(QStringLiteral("speakerFramingCenterSmoothingStrength"))
                    .toDouble(legacySmoothingStrength),
                TimelineClip::kSpeakerFramingSmoothingStrengthMax);
        clip.speakerFramingZoomSmoothingStrength =
            qBound<qreal>(
                0.0,
                obj.value(QStringLiteral("speakerFramingZoomSmoothingStrength"))
                    .toDouble(legacySmoothingStrength),
                TimelineClip::kSpeakerFramingSmoothingStrengthMax);
        clip.speakerFramingGapHoldFrames =
            obj.value(QStringLiteral("speakerFramingGapHoldFrames")).toInt(0);
        clip.speakerSectionMinimumWords =
            qBound(0, obj.value(QStringLiteral("speakerSectionMinimumWords")).toInt(10), 1000);
        clip.surfaceBackground360 =
            obj.value(QStringLiteral("surfaceBackground360")).toBool(false);
        const QJsonArray selectedFaceTrackIds =
            obj.value(QStringLiteral("selectedFaceTrackIds")).toArray();
        for (const QJsonValue& value : selectedFaceTrackIds)
        {
            clip.selectedFaceTrackIds.push_back(value.toInt(-1));
        }
        clip.transformSkipAwareTiming = obj.value(QStringLiteral("transformSkipAwareTiming")).toBool(false);
        clip.effectSkipAwareTiming = obj.contains(QStringLiteral("effectSkipAwareTiming"))
                                         ? obj.value(QStringLiteral("effectSkipAwareTiming")).toBool(false)
                                         : clip.transformSkipAwareTiming;
        const QJsonArray keyframes = obj.value(QStringLiteral("transformKeyframes")).toArray();
        for (const QJsonValue &value : keyframes)
        {
            if (!value.isObject())
            {
                continue;
            }
            const QJsonObject keyframeObj = value.toObject();
            TimelineClip::TransformKeyframe keyframe;
            keyframe.frame = keyframeObj.value(QStringLiteral("frame")).toVariant().toLongLong();
            keyframe.title = keyframeObj.value(QStringLiteral("title")).toString().trimmed();
            keyframe.translationX = keyframeObj.value(QStringLiteral("translationX")).toDouble(0.0);
            keyframe.translationY = keyframeObj.value(QStringLiteral("translationY")).toDouble(0.0);
            keyframe.rotation = keyframeObj.value(QStringLiteral("rotation")).toDouble(0.0);
            keyframe.scaleX = keyframeObj.value(QStringLiteral("scaleX")).toDouble(1.0);
            keyframe.scaleY = keyframeObj.value(QStringLiteral("scaleY")).toDouble(1.0);
            keyframe.rotationX = keyframeObj.value(QStringLiteral("rotationX")).toDouble(0.0);
            keyframe.rotationY = keyframeObj.value(QStringLiteral("rotationY")).toDouble(0.0);
            keyframe.rotationZ = keyframeObj.value(QStringLiteral("rotationZ")).toDouble(0.0);
            keyframe.depth = keyframeObj.value(QStringLiteral("depth")).toDouble(0.0);
            keyframe.scale3D = qBound<qreal>(
                0.05, keyframeObj.value(QStringLiteral("scale3D")).toDouble(1.0), 8.0);
            keyframe.warpX = qBound<qreal>(
                -2.0, keyframeObj.value(QStringLiteral("warpX")).toDouble(0.0), 2.0);
            keyframe.warpY = qBound<qreal>(
                -2.0, keyframeObj.value(QStringLiteral("warpY")).toDouble(0.0), 2.0);
            keyframe.warpPerspective = qBound<qreal>(
                -2.0, keyframeObj.value(QStringLiteral("warpPerspective")).toDouble(0.0), 2.0);
            keyframe.surfaceMode = keyframeObj.value(QStringLiteral("surfaceMode"))
                                       .toString(QStringLiteral("flat"))
                                       .trimmed()
                                       .toLower();
            if (keyframe.surfaceMode != QStringLiteral("cylinder_x") &&
                keyframe.surfaceMode != QStringLiteral("cylinder_y") &&
                keyframe.surfaceMode != QStringLiteral("twist") &&
                keyframe.surfaceMode != QStringLiteral("bend")) {
                keyframe.surfaceMode = QStringLiteral("flat");
            }
            keyframe.surfaceAmount = qBound<qreal>(
                -12.0, keyframeObj.value(QStringLiteral("surfaceAmount")).toDouble(0.0), 12.0);
            keyframe.surfaceRadius = qBound<qreal>(
                0.05, keyframeObj.value(QStringLiteral("surfaceRadius")).toDouble(1.0), 100.0);
            keyframe.surfacePhase = qBound<qreal>(
                -36000.0, keyframeObj.value(QStringLiteral("surfacePhase")).toDouble(0.0), 36000.0);
            keyframe.surfaceSegments = qBound<qreal>(
                1.0, keyframeObj.value(QStringLiteral("surfaceSegments")).toDouble(32.0), 256.0);
            keyframe.maskRepeatDeltaX = keyframeObj.value(QStringLiteral("maskRepeatDeltaX")).toDouble(0.0);
            keyframe.maskRepeatDeltaY = keyframeObj.value(QStringLiteral("maskRepeatDeltaY")).toDouble(0.0);
            if (keyframeObj.contains(QStringLiteral("linearInterpolation"))) {
                keyframe.linearInterpolation =
                    keyframeObj.value(QStringLiteral("linearInterpolation")).toBool(true);
            } else {
                // Backward compatibility with older saved projects.
                keyframe.linearInterpolation =
                    keyframeObj.value(QStringLiteral("interpolated")).toBool(true);
            }
            keyframe.interpolationMode =
                keyframeObj.value(QStringLiteral("interpolationMode"))
                    .toString(keyframe.linearInterpolation
                                  ? QStringLiteral("linear")
                                  : QStringLiteral("step"))
                    .trimmed();
            clip.transformKeyframes.push_back(keyframe);
        }
        const QJsonArray warpKeyframes = obj.value(QStringLiteral("warpKeyframes")).toArray();
        for (const QJsonValue& value : warpKeyframes)
        {
            if (!value.isObject())
            {
                continue;
            }
            const QJsonObject keyframeObj = value.toObject();
            TimelineClip::WarpKeyframe keyframe;
            keyframe.frame = keyframeObj.value(QStringLiteral("frame")).toVariant().toLongLong();
            keyframe.title = keyframeObj.value(QStringLiteral("title")).toString().trimmed();
            keyframe.warpX = qBound<qreal>(
                -2.0, keyframeObj.value(QStringLiteral("warpX")).toDouble(0.0), 2.0);
            keyframe.warpY = qBound<qreal>(
                -2.0, keyframeObj.value(QStringLiteral("warpY")).toDouble(0.0), 2.0);
            keyframe.warpPerspective = qBound<qreal>(
                -2.0, keyframeObj.value(QStringLiteral("warpPerspective")).toDouble(0.0), 2.0);
            keyframe.surfaceMode = keyframeObj.value(QStringLiteral("surfaceMode"))
                                       .toString(QStringLiteral("flat"))
                                       .trimmed()
                                       .toLower();
            if (keyframe.surfaceMode != QStringLiteral("cylinder_x") &&
                keyframe.surfaceMode != QStringLiteral("cylinder_y") &&
                keyframe.surfaceMode != QStringLiteral("twist") &&
                keyframe.surfaceMode != QStringLiteral("bend")) {
                keyframe.surfaceMode = QStringLiteral("flat");
            }
            keyframe.surfaceAmount = qBound<qreal>(
                -12.0, keyframeObj.value(QStringLiteral("surfaceAmount")).toDouble(0.0), 12.0);
            keyframe.surfaceRadius = qBound<qreal>(
                0.05, keyframeObj.value(QStringLiteral("surfaceRadius")).toDouble(1.0), 100.0);
            keyframe.surfacePhase = qBound<qreal>(
                -36000.0, keyframeObj.value(QStringLiteral("surfacePhase")).toDouble(0.0), 36000.0);
            keyframe.surfaceSegments = qBound<qreal>(
                1.0, keyframeObj.value(QStringLiteral("surfaceSegments")).toDouble(32.0), 256.0);
            keyframe.linearInterpolation = keyframeObj.value(QStringLiteral("linearInterpolation")).toBool(true);
            keyframe.interpolationMode =
                keyframeObj.value(QStringLiteral("interpolationMode"))
                    .toString(keyframe.linearInterpolation
                                  ? QStringLiteral("linear")
                                  : QStringLiteral("step"))
                    .trimmed();
            clip.warpKeyframes.push_back(keyframe);
        }
        if (clip.warpKeyframes.isEmpty()) {
            for (const TimelineClip::TransformKeyframe& transformKeyframe : clip.transformKeyframes) {
                const bool hasLegacyWarp =
                    std::abs(transformKeyframe.warpX) > 0.001 ||
                    std::abs(transformKeyframe.warpY) > 0.001 ||
                    std::abs(transformKeyframe.warpPerspective) > 0.001 ||
                    (transformKeyframe.surfaceMode.trimmed().toLower() != QStringLiteral("flat") &&
                     std::abs(transformKeyframe.surfaceAmount) > 0.001);
                if (!hasLegacyWarp) {
                    continue;
                }
                TimelineClip::WarpKeyframe keyframe;
                keyframe.frame = transformKeyframe.frame;
                keyframe.title = transformKeyframe.title;
                keyframe.warpX = transformKeyframe.warpX;
                keyframe.warpY = transformKeyframe.warpY;
                keyframe.warpPerspective = transformKeyframe.warpPerspective;
                keyframe.surfaceMode = transformKeyframe.surfaceMode;
                keyframe.surfaceAmount = transformKeyframe.surfaceAmount;
                keyframe.surfaceRadius = transformKeyframe.surfaceRadius;
                keyframe.surfacePhase = transformKeyframe.surfacePhase;
                keyframe.surfaceSegments = transformKeyframe.surfaceSegments;
                keyframe.linearInterpolation = transformKeyframe.linearInterpolation;
                keyframe.interpolationMode = transformKeyframe.interpolationMode;
                clip.warpKeyframes.push_back(keyframe);
            }
        }
        const QJsonArray speakerFramingKeyframes = obj.value(QStringLiteral("speakerFramingKeyframes")).toArray();
        const QJsonArray speakerFramingEnabledKeyframes =
            obj.value(QStringLiteral("speakerFramingEnabledKeyframes")).toArray();
        for (const QJsonValue& value : speakerFramingEnabledKeyframes)
        {
            if (!value.isObject())
            {
                continue;
            }
            const QJsonObject keyframeObj = value.toObject();
            TimelineClip::BoolKeyframe keyframe;
            keyframe.frame = keyframeObj.value(QStringLiteral("frame")).toVariant().toLongLong();
            keyframe.enabled = keyframeObj.value(QStringLiteral("enabled")).toBool(false);
            clip.speakerFramingEnabledKeyframes.push_back(keyframe);
        }
        for (const QJsonValue &value : speakerFramingKeyframes)
        {
            if (!value.isObject())
            {
                continue;
            }
            const QJsonObject keyframeObj = value.toObject();
            TimelineClip::TransformKeyframe keyframe;
            keyframe.frame = keyframeObj.value(QStringLiteral("frame")).toVariant().toLongLong();
            keyframe.title = keyframeObj.value(QStringLiteral("title")).toString().trimmed();
            keyframe.translationX = keyframeObj.value(QStringLiteral("translationX")).toDouble(0.0);
            keyframe.translationY = keyframeObj.value(QStringLiteral("translationY")).toDouble(0.0);
            keyframe.rotation = keyframeObj.value(QStringLiteral("rotation")).toDouble(0.0);
            keyframe.scaleX = keyframeObj.value(QStringLiteral("scaleX")).toDouble(1.0);
            keyframe.scaleY = keyframeObj.value(QStringLiteral("scaleY")).toDouble(1.0);
            keyframe.linearInterpolation =
                keyframeObj.value(QStringLiteral("linearInterpolation")).toBool(true);
            clip.speakerFramingKeyframes.push_back(keyframe);
        }
        const QJsonArray speakerFramingTargetKeyframes =
            obj.value(QStringLiteral("speakerFramingTargetKeyframes")).toArray();
        for (const QJsonValue &value : speakerFramingTargetKeyframes)
        {
            if (!value.isObject())
            {
                continue;
            }
            const QJsonObject keyframeObj = value.toObject();
            TimelineClip::TransformKeyframe keyframe;
            keyframe.frame = keyframeObj.value(QStringLiteral("frame")).toVariant().toLongLong();
            keyframe.title = keyframeObj.value(QStringLiteral("title")).toString().trimmed();
            keyframe.translationX = keyframeObj.value(QStringLiteral("translationX")).toDouble(0.5);
            keyframe.translationY = keyframeObj.value(QStringLiteral("translationY")).toDouble(0.35);
            keyframe.rotation = 0.0;
            keyframe.scaleX = keyframeObj.value(QStringLiteral("scaleX")).toDouble(-1.0);
            keyframe.scaleY = keyframeObj.value(QStringLiteral("scaleY")).toDouble(keyframe.scaleX);
            keyframe.linearInterpolation =
                keyframeObj.value(QStringLiteral("linearInterpolation")).toBool(true);
            clip.speakerFramingTargetKeyframes.push_back(keyframe);
        }
        clip.gradingPreviewEnabled = obj.value(QStringLiteral("gradingPreviewEnabled")).toBool(true);
        const QJsonArray gradingKeyframes = obj.value(QStringLiteral("gradingKeyframes")).toArray();
        QVector<TimelineClip::OpacityKeyframe> migratedOpacityKeyframes;
        for (const QJsonValue &value : gradingKeyframes)
        {
            if (!value.isObject())
            {
                continue;
            }
            const QJsonObject keyframeObj = value.toObject();
            TimelineClip::GradingKeyframe keyframe;
            keyframe.frame = keyframeObj.value(QStringLiteral("frame")).toVariant().toLongLong();
            keyframe.brightness = keyframeObj.value(QStringLiteral("brightness")).toDouble(0.0);
            keyframe.contrast = keyframeObj.value(QStringLiteral("contrast")).toDouble(1.0);
            keyframe.saturation = keyframeObj.value(QStringLiteral("saturation")).toDouble(1.0);
            keyframe.shadowsR = keyframeObj.value(QStringLiteral("shadowsR")).toDouble(0.0);
            keyframe.shadowsG = keyframeObj.value(QStringLiteral("shadowsG")).toDouble(0.0);
            keyframe.shadowsB = keyframeObj.value(QStringLiteral("shadowsB")).toDouble(0.0);
            keyframe.midtonesR = keyframeObj.value(QStringLiteral("midtonesR")).toDouble(0.0);
            keyframe.midtonesG = keyframeObj.value(QStringLiteral("midtonesG")).toDouble(0.0);
            keyframe.midtonesB = keyframeObj.value(QStringLiteral("midtonesB")).toDouble(0.0);
            keyframe.highlightsR = keyframeObj.value(QStringLiteral("highlightsR")).toDouble(0.0);
            keyframe.highlightsG = keyframeObj.value(QStringLiteral("highlightsG")).toDouble(0.0);
            keyframe.highlightsB = keyframeObj.value(QStringLiteral("highlightsB")).toDouble(0.0);
            auto pointsFromJson = [](const QJsonValue& value) {
                QVector<QPointF> points;
                const QJsonArray pointsArray = value.toArray();
                points.reserve(pointsArray.size());
                for (const QJsonValue& pointValue : pointsArray) {
                    if (!pointValue.isObject()) {
                        continue;
                    }
                    const QJsonObject pointObj = pointValue.toObject();
                    points.push_back(QPointF(pointObj.value(QStringLiteral("x")).toDouble(0.0),
                                             pointObj.value(QStringLiteral("y")).toDouble(0.0)));
                }
                return points;
            };
            keyframe.curvePointsR = pointsFromJson(keyframeObj.value(QStringLiteral("curvePointsR")));
            keyframe.curvePointsG = pointsFromJson(keyframeObj.value(QStringLiteral("curvePointsG")));
            keyframe.curvePointsB = pointsFromJson(keyframeObj.value(QStringLiteral("curvePointsB")));
            keyframe.curvePointsLuma = pointsFromJson(keyframeObj.value(QStringLiteral("curvePointsLuma")));
            keyframe.curveThreePointLock =
                keyframeObj.value(QStringLiteral("curveThreePointLock")).toBool(false);
            keyframe.curveSmoothingEnabled =
                keyframeObj.value(QStringLiteral("curveSmoothingEnabled")).toBool(true);
            if (keyframeObj.contains(QStringLiteral("linearInterpolation"))) {
                keyframe.linearInterpolation =
                    keyframeObj.value(QStringLiteral("linearInterpolation")).toBool(true);
            } else {
                keyframe.linearInterpolation = true;
            }
            clip.gradingKeyframes.push_back(keyframe);
            if (keyframeObj.contains(QStringLiteral("opacity"))) {
                TimelineClip::OpacityKeyframe opacityKeyframe;
                opacityKeyframe.frame = keyframe.frame;
                opacityKeyframe.opacity = keyframeObj.value(QStringLiteral("opacity")).toDouble(clip.opacity);
                opacityKeyframe.linearInterpolation = keyframe.linearInterpolation;
                migratedOpacityKeyframes.push_back(opacityKeyframe);
            }
        }
        const QJsonArray opacityKeyframes = obj.value(QStringLiteral("opacityKeyframes")).toArray();
        for (const QJsonValue &value : opacityKeyframes)
        {
            if (!value.isObject())
            {
                continue;
            }
            const QJsonObject keyframeObj = value.toObject();
            TimelineClip::OpacityKeyframe keyframe;
            keyframe.frame = keyframeObj.value(QStringLiteral("frame")).toVariant().toLongLong();
            keyframe.opacity = keyframeObj.value(QStringLiteral("opacity")).toDouble(clip.opacity);
            keyframe.linearInterpolation = keyframeObj.value(QStringLiteral("linearInterpolation")).toBool(true);
            clip.opacityKeyframes.push_back(keyframe);
        }
        if (clip.opacityKeyframes.isEmpty() && !migratedOpacityKeyframes.isEmpty()) {
            clip.opacityKeyframes = migratedOpacityKeyframes;
        }
        const QJsonObject transcriptOverlayObj = obj.value(QStringLiteral("transcriptOverlay")).toObject();
        clip.transcriptOverlay.enabled = transcriptOverlayObj.value(QStringLiteral("enabled")).toBool(false);
        clip.transcriptOverlay.showBackground = transcriptOverlayObj.value(QStringLiteral("showBackground")).toBool(true);
        clip.transcriptOverlay.backgroundOpacity =
            transcriptOverlayObj.value(QStringLiteral("backgroundOpacity")).toDouble(120.0 / 255.0);
        clip.transcriptOverlay.backgroundCornerRadius =
            transcriptOverlayObj.value(QStringLiteral("backgroundCornerRadius")).toDouble(14.0);
        clip.transcriptOverlay.backgroundPadding = transcriptOverlayObj.value(QStringLiteral("backgroundPadding")).toDouble(16.0);
        clip.transcriptOverlay.backgroundFrameEnabled = transcriptOverlayObj.value(QStringLiteral("backgroundFrameEnabled")).toBool(false);
        clip.transcriptOverlay.backgroundFrameColor = QColor(transcriptOverlayObj.value(QStringLiteral("backgroundFrameColor")).toString(QStringLiteral("#ffffffff")));
        clip.transcriptOverlay.backgroundFrameOpacity = transcriptOverlayObj.value(QStringLiteral("backgroundFrameOpacity")).toDouble(1.0);
        clip.transcriptOverlay.backgroundFrameWidth = transcriptOverlayObj.value(QStringLiteral("backgroundFrameWidth")).toDouble(2.0);
        clip.transcriptOverlay.backgroundFrameGap = transcriptOverlayObj.value(QStringLiteral("backgroundFrameGap")).toDouble(4.0);
        clip.transcriptOverlay.showShadow = transcriptOverlayObj.value(QStringLiteral("showShadow")).toBool(true);
        clip.transcriptOverlay.shadowColor =
            QColor(transcriptOverlayObj.value(QStringLiteral("shadowColor")).toString(QStringLiteral("#ff000000")));
        clip.transcriptOverlay.shadowOpacity =
            transcriptOverlayObj.value(QStringLiteral("shadowOpacity")).toDouble(0.78);
        clip.transcriptOverlay.shadowOffsetX =
            transcriptOverlayObj.value(QStringLiteral("shadowOffsetX")).toDouble(5.0);
        clip.transcriptOverlay.shadowOffsetY =
            transcriptOverlayObj.value(QStringLiteral("shadowOffsetY")).toDouble(5.0);
        clip.transcriptOverlay.textOutlineEnabled =
            transcriptOverlayObj.value(QStringLiteral("textOutlineEnabled")).toBool(false);
        clip.transcriptOverlay.textOutlineWidth =
            transcriptOverlayObj.value(QStringLiteral("textOutlineWidth")).toDouble(0.0);
        clip.transcriptOverlay.textOutlineColor =
            QColor(transcriptOverlayObj.value(QStringLiteral("textOutlineColor")).toString(QStringLiteral("#ff000000")));
        clip.transcriptOverlay.textOutlineOpacity =
            transcriptOverlayObj.value(QStringLiteral("textOutlineOpacity")).toDouble(0.80);
        clip.transcriptOverlay.textExtrudeMode = textExtrudeModeFromJson(
            transcriptOverlayObj.value(QStringLiteral("textExtrudeMode")).toString(), false);
        clip.transcriptOverlay.textExtrudeDepth = qBound<qreal>(
            0.0, transcriptOverlayObj.value(QStringLiteral("textExtrudeDepth")).toDouble(0.16), 2.0);
        clip.transcriptOverlay.textExtrudeBevelScale = qBound<qreal>(
            0.0, transcriptOverlayObj.value(QStringLiteral("textExtrudeBevelScale")).toDouble(0.7), 2.0);
        clip.transcriptOverlay.subtitleEffectPreset = effectPresetFromJson(
            transcriptOverlayObj.value(QStringLiteral("subtitleEffectPreset")).toString(QStringLiteral("none")));
        clip.transcriptOverlay.subtitleEffectRows =
            qBound(1, transcriptOverlayObj.value(QStringLiteral("subtitleEffectRows")).toInt(6), 128);
        clip.transcriptOverlay.subtitleEffectSpeed = qBound<qreal>(
            -32.0, transcriptOverlayObj.value(QStringLiteral("subtitleEffectSpeed")).toDouble(1.0), 32.0);
        clip.transcriptOverlay.subtitleEffectScale = qBound<qreal>(
            0.0, transcriptOverlayObj.value(QStringLiteral("subtitleEffectScale")).toDouble(1.0), 16.0);
        clip.transcriptOverlay.showSpeakerTitle =
            transcriptOverlayObj.value(QStringLiteral("showSpeakerTitle")).toBool(false);
        clip.transcriptOverlay.highlightCurrentWord =
            transcriptOverlayObj.value(QStringLiteral("highlightCurrentWord")).toBool(true);
        clip.transcriptOverlay.autoScroll = transcriptOverlayObj.value(QStringLiteral("autoScroll")).toBool(false);
        clip.transcriptOverlay.useManualPlacement =
            transcriptOverlayObj.value(QStringLiteral("useManualPlacement")).toBool(false);
        clip.transcriptOverlay.placement.translationX = transcriptOverlayObj.value(QStringLiteral("translationX")).toDouble(0.0);
        clip.transcriptOverlay.placement.translationY = transcriptOverlayObj.value(QStringLiteral("translationY")).toDouble(0.0);
        clip.transcriptOverlay.boxWidth = transcriptOverlayObj.value(QStringLiteral("boxWidth")).toDouble(900.0);
        clip.transcriptOverlay.boxHeight = transcriptOverlayObj.value(QStringLiteral("boxHeight")).toDouble(220.0);
        clip.transcriptOverlay.maxLines = qMax(1, transcriptOverlayObj.value(QStringLiteral("maxLines")).toInt(2));
        clip.transcriptOverlay.maxCharsPerLine =
            qMax(1, transcriptOverlayObj.value(QStringLiteral("maxCharsPerLine")).toInt(28));
        clip.transcriptOverlay.fontFamily =
            transcriptOverlayObj.value(QStringLiteral("fontFamily")).toString(kDefaultFontFamily);
        clip.transcriptOverlay.fontPointSize =
            qMax(8, transcriptOverlayObj.value(QStringLiteral("fontPointSize")).toInt(42));
        clip.transcriptOverlay.bold = transcriptOverlayObj.value(QStringLiteral("bold")).toBool(true);
        clip.transcriptOverlay.italic = transcriptOverlayObj.value(QStringLiteral("italic")).toBool(false);
        clip.transcriptOverlay.textColor =
            QColor(transcriptOverlayObj.value(QStringLiteral("textColor")).toString(QStringLiteral("#ffffffff")));
        clip.transcriptOverlay.textOpacity = transcriptOverlayObj.value(QStringLiteral("textOpacity")).toDouble(1.0);
        clip.transcriptOverlay.backgroundColor =
            QColor(transcriptOverlayObj.value(QStringLiteral("backgroundColor")).toString(QStringLiteral("#ff000000")));
        clip.transcriptOverlay.highlightColor =
            QColor(transcriptOverlayObj.value(QStringLiteral("highlightColor")).toString(QStringLiteral("#fffff2a8")));
        clip.transcriptOverlay.highlightTextColor =
            QColor(transcriptOverlayObj.value(QStringLiteral("highlightTextColor")).toString(QStringLiteral("#ff181818")));
        applyOverlayTextStyle(overlayTextStyleFromTranscript(clip.transcriptOverlay),
                              &clip.transcriptOverlay);
        clip.fadeSamples = qMax(0, obj.value(QStringLiteral("fadeSamples")).toInt(250));
        clip.locked = obj.value(QStringLiteral("locked")).toBool(false);
        clip.maskEnabled = obj.value(QStringLiteral("maskEnabled")).toBool(false);
        clip.maskFramesDir = obj.value(QStringLiteral("maskFramesDir")).toString().trimmed();
        clip.maskOriginalFramesDir =
            obj.value(QStringLiteral("maskOriginalFramesDir")).toString().trimmed();
        const QJsonArray fuzzyRemoveEdits =
            obj.value(QStringLiteral("maskFuzzyRemoveEdits")).toArray();
        for (const QJsonValue& value : fuzzyRemoveEdits) {
            if (!value.isObject()) continue;
            const QJsonObject editObj = value.toObject();
            TimelineClip::MaskFuzzyRemoveEdit edit;
            edit.recipeHash = editObj.value(QStringLiteral("recipeHash")).toString();
            edit.algorithm = editObj.value(QStringLiteral("algorithm"))
                                 .toString(QStringLiteral("guarded_component_v2"));
            edit.sourceSidecarDirectory =
                editObj.value(QStringLiteral("sourceSidecarDirectory")).toString();
            edit.materializedSidecarDirectory =
                editObj.value(QStringLiteral("materializedSidecarDirectory")).toString();
            edit.sourceFrame = editObj.value(QStringLiteral("sourceFrame")).toInteger(-1);
            edit.sourcePresentationTimestamp =
                editObj.value(QStringLiteral("sourcePresentationTimestamp")).toInteger(-1);
            edit.seedMaskOrdinal =
                editObj.value(QStringLiteral("seedMaskOrdinal")).toInteger(-1);
            edit.firstMaskOrdinal =
                editObj.value(QStringLiteral("firstMaskOrdinal")).toInteger(-1);
            edit.lastMaskOrdinal =
                editObj.value(QStringLiteral("lastMaskOrdinal")).toInteger(-1);
            edit.xNorm = qBound<qreal>(
                0.0, editObj.value(QStringLiteral("xNorm")).toDouble(), 1.0);
            edit.yNorm = qBound<qreal>(
                0.0, editObj.value(QStringLiteral("yNorm")).toDouble(), 1.0);
            edit.spatialReachPixels = qBound(
                0, editObj.value(QStringLiteral("spatialReachPixels")).toInt(12), 128);
            edit.temporalReachFrames = qBound(
                0, editObj.value(QStringLiteral("temporalReachFrames")).toInt(120), 10000);
            edit.foregroundThreshold = qBound(
                1, editObj.value(QStringLiteral("foregroundThreshold")).toInt(128), 255);
            edit.maximumAreaGrowth = qBound<qreal>(
                1.0, editObj.value(QStringLiteral("maximumAreaGrowth")).toDouble(2.5), 10.0);
            edit.minimumAreaRatio = qBound<qreal>(
                0.01, editObj.value(QStringLiteral("minimumAreaRatio")).toDouble(0.20), 1.0);
            edit.maximumFrameFraction = qBound<qreal>(
                0.001, editObj.value(QStringLiteral("maximumFrameFraction")).toDouble(0.25), 1.0);
            edit.ambiguityRatio = qBound<qreal>(
                0.0, editObj.value(QStringLiteral("ambiguityRatio")).toDouble(0.80), 1.0);
            edit.changedFrames = qMax(
                0, editObj.value(QStringLiteral("changedFrames")).toInt());
            edit.removedPixels = qMax<qint64>(
                0, editObj.value(QStringLiteral("removedPixels")).toInteger());
            if (!edit.recipeHash.isEmpty() &&
                !edit.materializedSidecarDirectory.trimmed().isEmpty()) {
                clip.maskFuzzyRemoveEdits.push_back(std::move(edit));
            }
        }
        clip.maskFeather = qMax(0.0, obj.value(QStringLiteral("maskFeather")).toDouble(0.0));
        clip.maskFeatherGamma = qBound(0.1, obj.value(QStringLiteral("maskFeatherGamma")).toDouble(2.0), 5.0);
        clip.maskFeatherFalloff = qBound(0, obj.value(QStringLiteral("maskFeatherFalloff")).toInt(0), 5);
        clip.maskEdgeGrayAmount =
            qBound<qreal>(0.0, obj.value(QStringLiteral("maskEdgeGrayAmount")).toDouble(0.0), 1.0);
        clip.maskEdgeGrayWidth =
            qBound<qreal>(0.001, obj.value(QStringLiteral("maskEdgeGrayWidth")).toDouble(0.25), 2.0);
        clip.maskEdgeGrayGamma =
            qBound<qreal>(0.1, obj.value(QStringLiteral("maskEdgeGrayGamma")).toDouble(1.0), 8.0);
        clip.maskDilate = qBound<qreal>(0.0, obj.value(QStringLiteral("maskDilate")).toDouble(0.0), 200.0);
        clip.maskErode = qBound<qreal>(0.0, obj.value(QStringLiteral("maskErode")).toDouble(0.0), 200.0);
        clip.maskBlur = qBound<qreal>(0.0, obj.value(QStringLiteral("maskBlur")).toDouble(0.0), 200.0);
        clip.maskTemporalStabilizeEnabled =
            obj.value(QStringLiteral("maskTemporalStabilizeEnabled")).toBool(false);
        clip.maskTemporalStabilizeStrength = qBound<qreal>(
            0.0,
            obj.value(QStringLiteral("maskTemporalStabilizeStrength")).toDouble(0.75),
            1.0);
        clip.maskTemporalStabilizeMotionRadius = qBound(
            0,
            obj.value(QStringLiteral("maskTemporalStabilizeMotionRadius")).toInt(4),
            32);
        clip.maskInvert = obj.value(QStringLiteral("maskInvert")).toBool(false);
        clip.maskShowOnly = obj.value(QStringLiteral("maskShowOnly")).toBool(false);
        clip.maskOpacity = qBound<qreal>(0.0, obj.value(QStringLiteral("maskOpacity")).toDouble(1.0), 1.0);
        clip.maskGradeEnabled = obj.value(QStringLiteral("maskGradeEnabled")).toBool(false);
        clip.maskGradeBrightness = qBound<qreal>(-1.0, obj.value(QStringLiteral("maskGradeBrightness")).toDouble(0.0), 1.0);
        clip.maskGradeContrast = qBound<qreal>(0.0, obj.value(QStringLiteral("maskGradeContrast")).toDouble(1.0), 4.0);
        clip.maskGradeSaturation = qBound<qreal>(0.0, obj.value(QStringLiteral("maskGradeSaturation")).toDouble(1.0), 4.0);
        clip.maskGradeCurvePointsR = curvePointsFromJson(obj.value(QStringLiteral("maskGradeCurvePointsR")));
        clip.maskGradeCurvePointsG = curvePointsFromJson(obj.value(QStringLiteral("maskGradeCurvePointsG")));
        clip.maskGradeCurvePointsB = curvePointsFromJson(obj.value(QStringLiteral("maskGradeCurvePointsB")));
        clip.maskGradeCurvePointsLuma = curvePointsFromJson(obj.value(QStringLiteral("maskGradeCurvePointsLuma")));
        clip.maskGradeCurveSmoothingEnabled = obj.value(QStringLiteral("maskGradeCurveSmoothingEnabled")).toBool(true);
        clip.maskDropShadowEnabled = obj.value(QStringLiteral("maskDropShadowEnabled")).toBool(false);
        clip.maskDropShadowRadius = qBound<qreal>(0.0, obj.value(QStringLiteral("maskDropShadowRadius")).toDouble(12.0), 200.0);
        clip.maskDropShadowOffsetX = qBound<qreal>(-500.0, obj.value(QStringLiteral("maskDropShadowOffsetX")).toDouble(0.0), 500.0);
        clip.maskDropShadowOffsetY = qBound<qreal>(-500.0, obj.value(QStringLiteral("maskDropShadowOffsetY")).toDouble(4.0), 500.0);
        clip.maskDropShadowOpacity = qBound<qreal>(0.0, obj.value(QStringLiteral("maskDropShadowOpacity")).toDouble(0.45), 1.0);
        clip.maskForegroundLayerEnabled =
            obj.value(QStringLiteral("maskForegroundLayerEnabled")).toBool(false);
        clip.maskRepeatEnabled = obj.value(QStringLiteral("maskRepeatEnabled")).toBool(false);
        clip.maskRepeatDeltaX =
            qBound<qreal>(-100000.0, obj.value(QStringLiteral("maskRepeatDeltaX")).toDouble(160.0), 100000.0);
        clip.maskRepeatDeltaY =
            qBound<qreal>(-100000.0, obj.value(QStringLiteral("maskRepeatDeltaY")).toDouble(0.0), 100000.0);
        clip.edgeFillEffect = backgroundFillEffectFromString(
            obj.value(QStringLiteral("edgeFillEffect")).toString(QStringLiteral("none")));
        clip.edgeFillPixels = qBound(1, obj.value(QStringLiteral("edgeFillPixels")).toInt(1), 512);
        clip.edgeFillPower = qBound<qreal>(0.25, obj.value(QStringLiteral("edgeFillPower")).toDouble(2.0), 8.0);
        clip.edgeFillOpacity = qBound<qreal>(0.0, obj.value(QStringLiteral("edgeFillOpacity")).toDouble(1.0), 1.0);
        clip.edgeFillBrightness = qBound<qreal>(-1.0, obj.value(QStringLiteral("edgeFillBrightness")).toDouble(0.0), 1.0);
        clip.edgeFillSaturation = qBound<qreal>(0.0, obj.value(QStringLiteral("edgeFillSaturation")).toDouble(1.0), 3.0);
        clip.effectPreset =
            effectPresetFromJson(obj.value(QStringLiteral("effectPreset")).toString(QStringLiteral("none")));
        clip.effectEnabled = obj.value(QStringLiteral("effectEnabled")).toBool(true);
        const QJsonArray effectEnabledKeyframes =
            obj.value(QStringLiteral("effectEnabledKeyframes")).toArray();
        for (const QJsonValue& value : effectEnabledKeyframes) {
            const QJsonObject keyframeObj = value.toObject();
            clip.effectEnabledKeyframes.push_back(TimelineClip::BoolKeyframe{
                qBound<int64_t>(
                    int64_t{0},
                    static_cast<int64_t>(
                        keyframeObj.value(QStringLiteral("frame"))
                            .toVariant().toLongLong()),
                    qMax<int64_t>(0, clip.durationFrames - 1)),
                keyframeObj.value(QStringLiteral("enabled")).toBool(true)});
        }
        std::sort(
            clip.effectEnabledKeyframes.begin(),
            clip.effectEnabledKeyframes.end(),
            [](const auto& left, const auto& right) {
                return left.frame < right.frame;
            });
        const QVector<QPointF> smoothEdgeCurvePoints =
            curvePointsFromJson(obj.value(QStringLiteral("smoothEdgeCurvePoints")));
        if (smoothEdgeCurvePoints.size() >= 4) {
            clip.smoothEdgeCurvePoints = smoothEdgeCurvePoints.mid(0, 4);
        }
        const QJsonArray effectParameterKeyframes =
            obj.value(QStringLiteral("effectParameterKeyframes")).toArray();
        for (const QJsonValue& value : effectParameterKeyframes) {
            if (!value.isObject()) continue;
            const QJsonObject keyframeObj = value.toObject();
            TimelineClip::EffectParameterKeyframe keyframe;
            keyframe.frame = qBound<int64_t>(
                int64_t{0},
                static_cast<int64_t>(
                    keyframeObj.value(QStringLiteral("frame"))
                        .toVariant().toLongLong()),
                qMax<int64_t>(0, clip.durationFrames - 1));
            keyframe.effectPreset =
                effectPresetFromJson(keyframeObj.value(QStringLiteral("effectPreset")).toString(QStringLiteral("none")));
            keyframe.effectPresetKeyframed =
                keyframeObj.value(QStringLiteral("effectPresetKeyframed")).toBool(
                    keyframeObj.contains(QStringLiteral("effectPreset")));
            keyframe.effectRows =
                qBound(1, keyframeObj.value(QStringLiteral("effectRows")).toInt(32), 512);
            keyframe.effectSpeed = qBound<qreal>(
                -8.0, keyframeObj.value(QStringLiteral("effectSpeed")).toDouble(1.0), 8.0);
            keyframe.effectScale = qBound<qreal>(
                0.1, keyframeObj.value(QStringLiteral("effectScale")).toDouble(1.0), 8.0);
            keyframe.effectAlternateDirection =
                keyframeObj.value(QStringLiteral("effectAlternateDirection")).toBool(true);
            keyframe.differenceReferenceFrames =
                qBound(1, keyframeObj.value(QStringLiteral("differenceReferenceFrames")).toInt(1), 300);
            keyframe.differenceThreshold = qBound<qreal>(
                0.0, keyframeObj.value(QStringLiteral("differenceThreshold")).toDouble(0.10), 1.0);
            keyframe.differenceSoftness = qBound<qreal>(
                0.0, keyframeObj.value(QStringLiteral("differenceSoftness")).toDouble(0.05), 1.0);
            keyframe.temporalEchoCount =
                qBound(1, keyframeObj.value(QStringLiteral("temporalEchoCount")).toInt(4), 12);
            keyframe.temporalEchoSpacingFrames =
                qBound(1, keyframeObj.value(QStringLiteral("temporalEchoSpacingFrames")).toInt(2), 120);
            keyframe.temporalEchoDecay = qBound<qreal>(
                0.0, keyframeObj.value(QStringLiteral("temporalEchoDecay")).toDouble(0.65), 1.0);
            keyframe.tilingPattern = tilingPatternFromJson(
                keyframeObj.value(QStringLiteral("tilingPattern")).toString(QStringLiteral("grid")));
            keyframe.tilingSpacing = qBound<qreal>(
                0.1, keyframeObj.value(QStringLiteral("tilingSpacing")).toDouble(1.0), 8.0);
            keyframe.tilingWrap = keyframeObj.value(QStringLiteral("tilingWrap")).toBool(true);
            keyframe.tilingUseMaskBounds =
                keyframeObj.value(QStringLiteral("tilingUseMaskBounds")).toBool(false);
            keyframe.tilingMaskIslandSigma = qBound<qreal>(
                0.0, keyframeObj.value(QStringLiteral("tilingMaskIslandSigma")).toDouble(0.0), 100.0);
            const QVector<QPointF> keyedSmoothEdgeCurvePoints =
                curvePointsFromJson(keyframeObj.value(QStringLiteral("smoothEdgeCurvePoints")));
            keyframe.smoothEdgeCurvePoints = keyedSmoothEdgeCurvePoints.size() >= 4
                ? keyedSmoothEdgeCurvePoints.mid(0, 4)
                : clip.smoothEdgeCurvePoints;
            keyframe.effectModulationMode =
                keyframeObj.value(QStringLiteral("effectModulationMode")).toString(QStringLiteral("none"));
            keyframe.effectModulationTarget =
                keyframeObj.value(QStringLiteral("effectModulationTarget")).toString(QStringLiteral("scale"));
            keyframe.effectModulationAmount = qBound<qreal>(
                -512.0, keyframeObj.value(QStringLiteral("effectModulationAmount")).toDouble(0.0), 512.0);
            keyframe.effectModulationRate = qBound<qreal>(
                0.0, keyframeObj.value(QStringLiteral("effectModulationRate")).toDouble(1.0), 20.0);
            keyframe.effectModulationPhaseDegrees = qBound<qreal>(
                -360.0, keyframeObj.value(QStringLiteral("effectModulationPhaseDegrees")).toDouble(0.0), 360.0);
            keyframe.effectSkipAwareTiming =
                keyframeObj.value(QStringLiteral("effectSkipAwareTiming")).toBool(false);
            keyframe.linearInterpolation =
                keyframeObj.value(QStringLiteral("linearInterpolation")).toBool(true);
            clip.effectParameterKeyframes.push_back(keyframe);
        }
        std::sort(
            clip.effectParameterKeyframes.begin(),
            clip.effectParameterKeyframes.end(),
            [](const auto& left, const auto& right) {
                return left.frame < right.frame;
            });
        clip.effectModulationMode =
            obj.value(QStringLiteral("effectModulationMode"))
                .toString(QStringLiteral("none"));
        clip.effectModulationTarget =
            obj.value(QStringLiteral("effectModulationTarget"))
                .toString(QStringLiteral("scale"));
        clip.effectModulationAmount = qBound<qreal>(
            -512.0,
            obj.value(QStringLiteral("effectModulationAmount")).toDouble(0.0),
            512.0);
        clip.effectModulationRate = qBound<qreal>(
            0.0,
            obj.value(QStringLiteral("effectModulationRate")).toDouble(1.0),
            20.0);
        clip.effectModulationPhaseDegrees = qBound<qreal>(
            -360.0,
            obj.value(QStringLiteral("effectModulationPhaseDegrees")).toDouble(0.0),
            360.0);
        clip.effectRows = qBound(
            1, obj.value(QStringLiteral("effectRows")).toInt(32), 96);
        clip.effectSpeed =
            qBound<qreal>(-8.0, obj.value(QStringLiteral("effectSpeed")).toDouble(1.0), 8.0);
        clip.effectScale =
            qBound<qreal>(0.1, obj.value(QStringLiteral("effectScale")).toDouble(1.0), 8.0);
        clip.effectAlternateDirection =
            obj.value(QStringLiteral("effectAlternateDirection")).toBool(true);
        clip.differenceReferenceFrames = qBound(1, obj.value(QStringLiteral("differenceReferenceFrames")).toInt(1), 300);
        clip.differenceThreshold = qBound<qreal>(0.0, obj.value(QStringLiteral("differenceThreshold")).toDouble(0.10), 1.0);
        clip.differenceSoftness = qBound<qreal>(0.0, obj.value(QStringLiteral("differenceSoftness")).toDouble(0.05), 1.0);
        clip.temporalEchoCount = qBound(1, obj.value(QStringLiteral("temporalEchoCount")).toInt(4), 12);
        clip.temporalEchoSpacingFrames = qBound(1, obj.value(QStringLiteral("temporalEchoSpacingFrames")).toInt(2), 120);
        clip.temporalEchoDecay = qBound<qreal>(0.0, obj.value(QStringLiteral("temporalEchoDecay")).toDouble(0.65), 1.0);
        clip.tilingPattern =
            tilingPatternFromJson(obj.value(QStringLiteral("tilingPattern")).toString(QStringLiteral("grid")));
        clip.tilingSpacing =
            qBound<qreal>(0.1, obj.value(QStringLiteral("tilingSpacing")).toDouble(1.0), 8.0);
        clip.tilingWrap = obj.value(QStringLiteral("tilingWrap")).toBool(true);
        clip.tilingUseMaskBounds = obj.value(QStringLiteral("tilingUseMaskBounds")).toBool(false);
        clip.tilingMaskIslandSigma = qBound<qreal>(
            0.0, obj.value(QStringLiteral("tilingMaskIslandSigma")).toDouble(0.0), 100.0);
        clip.maskBoundingBoxPreview =
            obj.value(QStringLiteral("maskBoundingBoxPreview")).toBool(false);
        clip.effectParameterSets = obj.value(QStringLiteral("effectParameterSets")).toObject();
        if (clip.clipRole == ClipRole::MaskMatte) {
            clip.maskShowOnly = false;
        }
        const QJsonArray correctionPolygons = obj.value(QStringLiteral("correctionPolygons")).toArray();
        for (const QJsonValue& polygonValue : correctionPolygons) {
            if (!polygonValue.isObject()) {
                continue;
            }
            const QJsonObject polygonObj = polygonValue.toObject();
            TimelineClip::CorrectionPolygon polygon;
            polygon.enabled = polygonObj.value(QStringLiteral("enabled")).toBool(true);
            polygon.startFrame = qMax<int64_t>(
                0,
                polygonObj.value(QStringLiteral("startFrame")).toVariant().toLongLong());
            polygon.endFrame = polygonObj.contains(QStringLiteral("endFrame"))
                ? polygonObj.value(QStringLiteral("endFrame")).toVariant().toLongLong()
                : -1;
            const QJsonArray points = polygonObj.value(QStringLiteral("points")).toArray();
            polygon.pointsNormalized.reserve(points.size());
            for (const QJsonValue& pointValue : points) {
                if (!pointValue.isObject()) {
                    continue;
                }
                const QJsonObject pointObj = pointValue.toObject();
                const qreal x = qBound<qreal>(0.0, pointObj.value(QStringLiteral("x")).toDouble(0.0), 1.0);
                const qreal y = qBound<qreal>(0.0, pointObj.value(QStringLiteral("y")).toDouble(0.0), 1.0);
                polygon.pointsNormalized.push_back(QPointF(x, y));
            }
            if (polygon.pointsNormalized.size() >= 3) {
                if (polygon.endFrame >= 0 && polygon.endFrame < polygon.startFrame) {
                    polygon.endFrame = polygon.startFrame;
                }
                clip.correctionPolygons.push_back(polygon);
            }
        }
        const QJsonArray titleKeyframesArr = obj.value(QStringLiteral("titleKeyframes")).toArray();
        clip.titleLifetimeEffect = titleLifetimeEffectFromJson(
            obj.value(QStringLiteral("titleLifetimeEffect")).toString(QStringLiteral("none")));
        clip.titleLifetimeEffectFlySeconds = qBound<qreal>(
            0.05,
            obj.value(QStringLiteral("titleLifetimeEffectFlySeconds")).toDouble(0.35),
            10.0);
        clip.speakerTitleEngineActive = obj.contains(QStringLiteral("speakerTitleEngineActive"))
            ? obj.value(QStringLiteral("speakerTitleEngineActive")).toBool(false)
            : (!titleKeyframesArr.isEmpty() && clip.mediaType != ClipMediaType::Title);
        for (const QJsonValue &value : titleKeyframesArr)
        {
            if (!value.isObject()) continue;
            const QJsonObject keyframeObj = value.toObject();
            TimelineClip::TitleKeyframe keyframe;
            keyframe.frame = keyframeObj.value(QStringLiteral("frame")).toVariant().toLongLong();
            keyframe.text = keyframeObj.value(QStringLiteral("text")).toString();
            keyframe.translationX = keyframeObj.value(QStringLiteral("translationX")).toDouble(0.0);
            keyframe.translationY = keyframeObj.value(QStringLiteral("translationY")).toDouble(0.0);
            keyframe.fontSize = keyframeObj.value(QStringLiteral("fontSize")).toDouble(48.0);
            keyframe.autoFitToOutput = keyframeObj.value(QStringLiteral("autoFitToOutput")).toBool(false);
            keyframe.opacity = keyframeObj.value(QStringLiteral("opacity")).toDouble(1.0);
            keyframe.fontFamily = keyframeObj.value(QStringLiteral("fontFamily")).toString(kDefaultFontFamily);
            keyframe.bold = keyframeObj.value(QStringLiteral("bold")).toBool(true);
            keyframe.italic = keyframeObj.value(QStringLiteral("italic")).toBool(false);
            keyframe.color = QColor(keyframeObj.value(QStringLiteral("color")).toString(QStringLiteral("#ffffffff")));
            keyframe.logoPath = keyframeObj.value(QStringLiteral("logoPath")).toString();
            keyframe.logoAfterTextArcFit =
                keyframeObj.value(QStringLiteral("logoAfterTextArcFit")).toBool(false);
            keyframe.logoArcPaddingDegrees = qBound<qreal>(
                0.0,
                keyframeObj.value(QStringLiteral("logoArcPaddingDegrees")).toDouble(6.0),
                45.0);
            keyframe.logoScale = qBound<qreal>(
                0.1,
                keyframeObj.value(QStringLiteral("logoScale")).toDouble(1.0),
                3.0);
            keyframe.hideReverseFacing =
                keyframeObj.value(QStringLiteral("hideReverseFacing")).toBool(false);
            keyframe.textMaterialStyle = titleMaterialStyleFromJson(
                keyframeObj.value(QStringLiteral("textMaterialStyle")).toString(QStringLiteral("solid")));
            keyframe.textPatternImagePath =
                keyframeObj.value(QStringLiteral("textPatternImagePath")).toString();
            keyframe.textPatternScale =
                qMax<qreal>(0.05, keyframeObj.value(QStringLiteral("textPatternScale")).toDouble(1.0));
            keyframe.dropShadowEnabled =
                keyframeObj.value(QStringLiteral("dropShadowEnabled")).toBool(true);
            keyframe.dropShadowColor = QColor(
                keyframeObj.value(QStringLiteral("dropShadowColor"))
                    .toString(QStringLiteral("#ff000000")));
            keyframe.dropShadowOpacity =
                qBound<qreal>(0.0, keyframeObj.value(QStringLiteral("dropShadowOpacity")).toDouble(0.6), 1.0);
            keyframe.dropShadowOffsetX =
                keyframeObj.value(QStringLiteral("dropShadowOffsetX")).toDouble(2.0);
            keyframe.dropShadowOffsetY =
                keyframeObj.value(QStringLiteral("dropShadowOffsetY")).toDouble(2.0);
            keyframe.windowEnabled =
                keyframeObj.value(QStringLiteral("windowEnabled")).toBool(false);
            keyframe.windowColor = QColor(
                keyframeObj.value(QStringLiteral("windowColor"))
                    .toString(QStringLiteral("#ff000000")));
            keyframe.windowOpacity =
                qBound<qreal>(0.0, keyframeObj.value(QStringLiteral("windowOpacity")).toDouble(0.35), 1.0);
            keyframe.windowPadding =
                qMax<qreal>(0.0, keyframeObj.value(QStringLiteral("windowPadding")).toDouble(16.0));
            keyframe.windowWidth =
                qMax<qreal>(0.0, keyframeObj.value(QStringLiteral("windowWidth")).toDouble(0.0));
            keyframe.windowFrameEnabled =
                keyframeObj.value(QStringLiteral("windowFrameEnabled")).toBool(false);
            keyframe.windowFrameColor = QColor(
                keyframeObj.value(QStringLiteral("windowFrameColor"))
                    .toString(QStringLiteral("#ffffffff")));
            keyframe.windowFrameOpacity =
                qBound<qreal>(0.0, keyframeObj.value(QStringLiteral("windowFrameOpacity")).toDouble(1.0), 1.0);
            keyframe.windowFrameWidth =
                qMax<qreal>(0.0, keyframeObj.value(QStringLiteral("windowFrameWidth")).toDouble(2.0));
            keyframe.windowFrameGap =
                qMax<qreal>(0.0, keyframeObj.value(QStringLiteral("windowFrameGap")).toDouble(4.0));
            keyframe.windowFrameMaterialStyle = titleMaterialStyleFromJson(
                keyframeObj.value(QStringLiteral("windowFrameMaterialStyle")).toString(QStringLiteral("solid")));
            keyframe.windowFramePatternImagePath =
                keyframeObj.value(QStringLiteral("windowFramePatternImagePath")).toString();
            keyframe.windowFramePatternScale =
                qMax<qreal>(0.05, keyframeObj.value(QStringLiteral("windowFramePatternScale")).toDouble(1.0));
            keyframe.vulkan3DEnabled = keyframeObj.value(QStringLiteral("vulkan3DEnabled")).toBool(false);
            keyframe.vulkan3DExtrudeEnabled =
                keyframeObj.value(QStringLiteral("vulkan3DExtrudeEnabled")).toBool(false);
            keyframe.textExtrudeMode = textExtrudeModeFromJson(
                keyframeObj.value(QStringLiteral("textExtrudeMode")).toString(),
                keyframe.vulkan3DExtrudeEnabled);
            keyframe.vulkan3DExtrudeDepth =
                qMax<qreal>(0.0, keyframeObj.value(QStringLiteral("vulkan3DExtrudeDepth")).toDouble(0.0));
            keyframe.vulkan3DBevelScale =
                qMax<qreal>(0.0, keyframeObj.value(QStringLiteral("vulkan3DBevelScale")).toDouble(0.0));
            keyframe.vulkan3DMeshQuality =
                qBound<qreal>(0.5, keyframeObj.value(QStringLiteral("vulkan3DMeshQuality")).toDouble(2.0), 4.0);
            keyframe.vulkan3DYawDegrees =
                keyframeObj.value(QStringLiteral("vulkan3DYawDegrees")).toDouble(0.0);
            keyframe.vulkan3DPitchDegrees =
                keyframeObj.value(QStringLiteral("vulkan3DPitchDegrees")).toDouble(0.0);
            keyframe.vulkan3DRollDegrees =
                keyframeObj.value(QStringLiteral("vulkan3DRollDegrees")).toDouble(0.0);
            keyframe.vulkan3DDepth =
                keyframeObj.value(QStringLiteral("vulkan3DDepth")).toDouble(0.0);
            keyframe.vulkan3DScale =
                qMax<qreal>(0.05, keyframeObj.value(QStringLiteral("vulkan3DScale")).toDouble(1.0));
            keyframe.surfaceBrightness =
                qBound<qreal>(0.25, keyframeObj.value(QStringLiteral("surfaceBrightness")).toDouble(1.0), 2.0);
            keyframe.warpX =
                qBound<qreal>(-2.0, keyframeObj.value(QStringLiteral("warpX")).toDouble(0.0), 2.0);
            keyframe.warpY =
                qBound<qreal>(-2.0, keyframeObj.value(QStringLiteral("warpY")).toDouble(0.0), 2.0);
            keyframe.warpPerspective =
                qBound<qreal>(-2.0, keyframeObj.value(QStringLiteral("warpPerspective")).toDouble(0.0), 2.0);
            keyframe.linearInterpolation = keyframeObj.value(QStringLiteral("linearInterpolation")).toBool(true);
            applyOverlayTextStyle(overlayTextStyleFromTitle(keyframe), &keyframe);
            clip.titleKeyframes.push_back(keyframe);
        }
        normalizeClipTransformKeyframes(clip);
        normalizeClipWarpKeyframes(clip);
        normalizeClipGradingKeyframes(clip);
        normalizeClipOpacityKeyframes(clip);
        normalizeClipTitleKeyframes(clip);
        refreshClipAudioSource(clip);
        return clip;
    }

} // namespace editor
