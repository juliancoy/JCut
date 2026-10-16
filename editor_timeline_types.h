#pragma once

#include "audio_dynamics_core.h"
#include "background_fill_effect.h"
#include "keyframe_sequence.h"
#include "timeline_fps.h"

#include <QColor>
#include <QJsonObject>
#include <QPointF>
#include <QSize>
#include <QString>
#include <QVector>

#include <cstdint>
#include <limits>

enum class ClipMediaType {
    Unknown,
    Image,
    Video,
    Audio,
    Title,
};

enum class ProxyFormat {
    ImageSequence,
    H264,
    MJPEG,
};

enum class MediaSourceKind {
    File,
    ImageSequence,
};

enum class TrackVisualMode {
    Enabled,
    ForceOpaque,
    Hidden,
};

enum class ClipEffectPreset {
    None,
    NewsLogoTicker,
    PersonOrbit,
    AlternatingMotionBackground,
    FreezePattern,
    StepRepeat,
    StepRepeatFill,
    SourceMosaicGrid,
    SourceMosaicStagger,
    SourceMosaicHex,
    SourceMosaicRadial,
    SourceMosaicFlow,
    DirectionalTrimTicker,
    SourceTile,
    Vulkan3DSynth,
    DifferenceMatte,
    TemporalEcho,
    MirrorRing,
    Tessellation,
    Kaleidoscope,
    HexagonalPrism,
    Droste,
    RecursiveZoomTile,
    RecursiveZoomTunnel,
    RecursiveZoomMirrorBox,
    RecursiveZoomSpiral,
    RecursiveZoomKaleidoscope,
    RecursiveZoomRadialRepeat,
    RecursiveZoomPixelMosaic,
    PolarTunnel,
    TinyPlanet,
    InfiniteMirror,
    QuadMirror,
    SlitScan,
    DisplacementMap,
    TwirlVortex,
    RippleShockwave,
    PixelSorting,
    DatamoshGlitch,
    RgbSplit,
    HalftoneMosaic,
    GlassRefraction,
    SobelEdges,
    NeonGlow,
    SpeakerMaskDilation,
    SpeakerMaskDilationPulse,
    SpeakerMaskDilationRings,
    DirectionalFrameEcho,
    SmoothEdge,
};

enum class ClipTilingPattern {
    Grid,
    Encircle,
    SpiralXY,
    SpiralXZ,
    SpiralYZ,
    Diamond,
    Houndstooth,
    Kente,
};

enum class ClipRole {
    Media,
    MaskMatte,
    EffectSynth,
    SpeakerTitle,
    TranscriptSubtitle,
    Beat,
};

enum class TitleLifetimeEffect {
    None = 0,
    NewsFlyInLeft,
    NewsFlyInRight,
    SportsLowerThird,
    SportsScorebug,
    SportsStatCard,
    SportsMatchupBanner,
    SportsReplayTag,
};

inline bool isOwnedGeneratedClipRole(ClipRole role)
{
    return role == ClipRole::MaskMatte ||
        role == ClipRole::SpeakerTitle ||
        role == ClipRole::TranscriptSubtitle ||
        role == ClipRole::Beat;
}

struct TimelineClip {
    static constexpr int kAutomaticZLevel = std::numeric_limits<int>::min();
    static constexpr int kGradingCurveLutSize = 256;
    static constexpr int kSpeakerFramingSmoothingMaxFrames = 500;
    static constexpr int kSpeakerFramingGapHoldMaxFrames = 240;

    struct TransformValue {
        QString title;
        qreal translationX = 0.0;
        qreal translationY = 0.0;
        qreal rotation = 0.0;
        qreal scaleX = 1.0;
        qreal scaleY = 1.0;
        bool linearInterpolation = true;
        qreal maskRepeatDeltaX = 0.0;
        qreal maskRepeatDeltaY = 0.0;
        QString interpolationMode = QStringLiteral("linear");
        qreal rotationX = 0.0;
        qreal rotationY = 0.0;
        qreal rotationZ = 0.0;
        qreal depth = 0.0;
        qreal scale3D = 1.0;
        qreal warpX = 0.0;
        qreal warpY = 0.0;
        qreal warpPerspective = 0.0;
        QString surfaceMode = QStringLiteral("flat");
        qreal surfaceAmount = 0.0;
        qreal surfaceRadius = 1.0;
        qreal surfacePhase = 0.0;
        qreal surfaceSegments = 32.0;
    };

    using TransformKeyframe =
        jcut::keyframes::Keyframe<TransformValue>;

    struct WarpValue {
        QString title;
        qreal warpX = 0.0;
        qreal warpY = 0.0;
        qreal warpPerspective = 0.0;
        QString surfaceMode = QStringLiteral("flat");
        qreal surfaceAmount = 0.0;
        qreal surfaceRadius = 1.0;
        qreal surfacePhase = 0.0;
        qreal surfaceSegments = 32.0;
        bool linearInterpolation = true;
        QString interpolationMode = QStringLiteral("linear");
    };

    using WarpKeyframe =
        jcut::keyframes::Keyframe<WarpValue>;

    struct GradingKeyframe {
        int64_t frame = 0;
        qreal brightness = 0.0;
        qreal contrast = 1.0;
        qreal saturation = 1.0;
        qreal opacity = 1.0;
        qreal shadowsR = 0.0, shadowsG = 0.0, shadowsB = 0.0;
        qreal midtonesR = 0.0, midtonesG = 0.0, midtonesB = 0.0;
        qreal highlightsR = 0.0, highlightsG = 0.0, highlightsB = 0.0;
        QVector<QPointF> curvePointsR;
        QVector<QPointF> curvePointsG;
        QVector<QPointF> curvePointsB;
        QVector<QPointF> curvePointsLuma;
        bool curveThreePointLock = false;
        bool curveSmoothingEnabled = true;
        bool linearInterpolation = true;
    };

    struct BoolKeyframe {
        int64_t frame = 0;
        bool enabled = false;
    };

    struct EffectParameterKeyframe {
        int64_t frame = 0;
        ClipEffectPreset effectPreset = ClipEffectPreset::None;
        bool effectPresetKeyframed = false;
        int effectRows = 32;
        qreal effectSpeed = 1.0;
        qreal effectScale = 1.0;
        bool effectAlternateDirection = true;
        int differenceReferenceFrames = 1;
        qreal differenceThreshold = 0.10;
        qreal differenceSoftness = 0.05;
        int temporalEchoCount = 4;
        int temporalEchoSpacingFrames = 2;
        qreal temporalEchoDecay = 0.65;
        ClipTilingPattern tilingPattern = ClipTilingPattern::Grid;
        qreal tilingSpacing = 1.0;
        bool tilingWrap = true;
        bool tilingUseMaskBounds = false;
        qreal tilingMaskIslandSigma = 0.0;
        QVector<QPointF> smoothEdgeCurvePoints = {
            QPointF(0.0, 1.0),
            QPointF(0.30, 0.85),
            QPointF(0.70, 0.20),
            QPointF(1.0, 0.0),
        };
        QString effectModulationMode = QStringLiteral("none");
        QString effectModulationTarget = QStringLiteral("scale");
        qreal effectModulationAmount = 0.0;
        qreal effectModulationRate = 1.0;
        qreal effectModulationPhaseDegrees = 0.0;
        bool effectSkipAwareTiming = false;
        bool linearInterpolation = true;
    };

    struct TitleKeyframe {
        enum class TextExtrudeMode {
            None = 0,
            StackedCopies = 1,
            ErodedSolid = 2,
        };
        enum class MaterialStyle {
            Solid = 0,
            Neon = 1,
            DiagonalStripes = 2,
            Grid = 3,
            ImagePattern = 4,
        };

        int64_t frame = 0;
        QString text;
        qreal translationX = 0.0;
        qreal translationY = 0.0;
        qreal fontSize = 48.0;
        bool autoFitToOutput = false;
        qreal opacity = 1.0;
#ifdef __APPLE__
        QString fontFamily = QStringLiteral("Helvetica Neue");
#else
        QString fontFamily = QStringLiteral("DejaVu Sans");
#endif
        bool bold = true;
        bool italic = false;
        QColor color = QColor(QStringLiteral("#ffffff"));
        QString logoPath;
        bool logoAfterTextArcFit = false;
        qreal logoArcPaddingDegrees = 6.0;
        qreal logoScale = 1.0;
        bool hideReverseFacing = false;
        MaterialStyle textMaterialStyle = MaterialStyle::Solid;
        QString textPatternImagePath;
        qreal textPatternScale = 1.0;
        bool dropShadowEnabled = true;
        QColor dropShadowColor = QColor(QStringLiteral("#000000"));
        qreal dropShadowOpacity = 0.6;
        qreal dropShadowOffsetX = 2.0;
        qreal dropShadowOffsetY = 2.0;
        bool windowEnabled = false;
        QColor windowColor = QColor(QStringLiteral("#000000"));
        qreal windowOpacity = 0.35;
        qreal windowPadding = 16.0;
        qreal windowWidth = 0.0;
        bool windowFrameEnabled = false;
        QColor windowFrameColor = QColor(QStringLiteral("#ffffffff"));
        qreal windowFrameOpacity = 1.0;
        qreal windowFrameWidth = 2.0;
        qreal windowFrameGap = 4.0;
        MaterialStyle windowFrameMaterialStyle = MaterialStyle::Solid;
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
        qreal vulkan3DScale = 1.0;
        qreal surfaceBrightness = 1.0;
        qreal warpX = 0.0;
        qreal warpY = 0.0;
        qreal warpPerspective = 0.0;
        bool linearInterpolation = true;
    };

    struct TranscriptOverlaySettings {
        static constexpr int kMinReadableCharsPerLine = 8;
        static constexpr qreal kMinReadableBoxWidth = 160.0;
        static constexpr qreal kMinReadableBoxHeight = 80.0;
        static constexpr int kMinReadableFontPointSize = 12;

        bool enabled = false;
        bool showBackground = true;
        qreal backgroundOpacity = 120.0 / 255.0;
        qreal backgroundCornerRadius = 14.0;
        qreal backgroundPadding = 16.0;
        bool backgroundFrameEnabled = false;
        QColor backgroundFrameColor = QColor(QStringLiteral("#ffffffff"));
        qreal backgroundFrameOpacity = 1.0;
        qreal backgroundFrameWidth = 2.0;
        qreal backgroundFrameGap = 4.0;
        bool showShadow = true;
        QColor shadowColor = QColor(QStringLiteral("#000000"));
        qreal shadowOpacity = 0.78;
        qreal shadowOffsetX = 5.0;
        qreal shadowOffsetY = 5.0;
        bool textOutlineEnabled = false;
        qreal textOutlineWidth = 0.0;
        QColor textOutlineColor = QColor(QStringLiteral("#000000"));
        qreal textOutlineOpacity = 0.80;
        TitleKeyframe::TextExtrudeMode textExtrudeMode =
            TitleKeyframe::TextExtrudeMode::None;
        qreal textExtrudeDepth = 0.16;
        qreal textExtrudeBevelScale = 0.7;
        ClipEffectPreset subtitleEffectPreset = ClipEffectPreset::None;
        int subtitleEffectRows = 6;
        qreal subtitleEffectSpeed = 1.0;
        qreal subtitleEffectScale = 1.0;
        bool showSpeakerTitle = false;
        bool highlightCurrentWord = true;
        bool autoScroll = false;
        bool useManualPlacement = false;
        TransformValue placement;
        qreal boxWidth = 900.0;
        qreal boxHeight = 220.0;
        int maxLines = 2;
        int maxCharsPerLine = 28;
#ifdef __APPLE__
        QString fontFamily = QStringLiteral("Helvetica Neue");
#else
        QString fontFamily = QStringLiteral("DejaVu Sans");
#endif
        int fontPointSize = 42;
        bool bold = true;
        bool italic = false;
        QColor textColor = QColor(QStringLiteral("#ffffff"));
        qreal textOpacity = 1.0;
        QColor backgroundColor = QColor(QStringLiteral("#000000"));
        QColor highlightColor = QColor(QStringLiteral("#fff2a8"));
        QColor highlightTextColor = QColor(QStringLiteral("#181818"));

        void normalizeReadableBounds() {
            boxWidth = qMax<qreal>(kMinReadableBoxWidth, boxWidth);
            boxHeight = qMax<qreal>(kMinReadableBoxHeight, boxHeight);
            maxCharsPerLine = qMax(kMinReadableCharsPerLine, maxCharsPerLine);
            fontPointSize = qMax(kMinReadableFontPointSize, fontPointSize);
            backgroundOpacity = qBound<qreal>(0.0, backgroundOpacity, 1.0);
            backgroundCornerRadius = qBound<qreal>(0.0, backgroundCornerRadius, 128.0);
            backgroundPadding = qBound<qreal>(0.0, backgroundPadding, 400.0);
            backgroundFrameOpacity = qBound<qreal>(0.0, backgroundFrameOpacity, 1.0);
            backgroundFrameWidth = qBound<qreal>(0.0, backgroundFrameWidth, 120.0);
            backgroundFrameGap = qBound<qreal>(0.0, backgroundFrameGap, 200.0);
            textOpacity = qBound<qreal>(0.0, textOpacity, 1.0);
            shadowOpacity = qBound<qreal>(0.0, shadowOpacity, 1.0);
            shadowOffsetX = qBound<qreal>(-128.0, shadowOffsetX, 128.0);
            shadowOffsetY = qBound<qreal>(-128.0, shadowOffsetY, 128.0);
            textOutlineWidth = qBound<qreal>(0.0, textOutlineWidth, 24.0);
            textOutlineOpacity = qBound<qreal>(0.0, textOutlineOpacity, 1.0);
            textExtrudeDepth = qBound<qreal>(0.0, textExtrudeDepth, 2.0);
            textExtrudeBevelScale = qBound<qreal>(0.0, textExtrudeBevelScale, 2.0);
            subtitleEffectRows = qBound(1, subtitleEffectRows, 128);
            subtitleEffectSpeed = qBound<qreal>(-32.0, subtitleEffectSpeed, 32.0);
            subtitleEffectScale = qBound<qreal>(0.0, subtitleEffectScale, 16.0);
        }
    };

    struct OpacityKeyframe {
        int64_t frame = 0;
        qreal opacity = 1.0;
        bool linearInterpolation = true;
    };

    struct CorrectionPolygon {
        QVector<QPointF> pointsNormalized;
        bool enabled = true;
        int64_t startFrame = 0;
        int64_t endFrame = -1;
    };

    struct MaskFuzzyRemoveEdit {
        QString recipeHash;
        QString algorithm = QStringLiteral("guarded_component_v2");
        QString sourceSidecarDirectory;
        QString materializedSidecarDirectory;
        int64_t sourceFrame = -1;
        int64_t sourcePresentationTimestamp = -1;
        int64_t seedMaskOrdinal = -1;
        int64_t firstMaskOrdinal = -1;
        int64_t lastMaskOrdinal = -1;
        qreal xNorm = 0.0;
        qreal yNorm = 0.0;
        int spatialReachPixels = 12;
        int temporalReachFrames = 120;
        int foregroundThreshold = 128;
        qreal maximumAreaGrowth = 2.5;
        qreal minimumAreaRatio = 0.20;
        qreal maximumFrameFraction = 0.25;
        qreal ambiguityRatio = 0.80;
        int changedFrames = 0;
        qint64 removedPixels = 0;
    };

    QString id;
    ClipRole clipRole = ClipRole::Media;
    QString linkedSourceClipId;
    QString generatedFromMaskId;
    bool syncLockedToSource = false;
    bool sourceTransformLocked = false;
    QString filePath;
    QString proxyPath;
    bool useProxy = true;
    QString label;
    ClipMediaType mediaType = ClipMediaType::Unknown;
    MediaSourceKind sourceKind = MediaSourceKind::File;
    bool hasAudio = false;
    QString audioSourceMode = QStringLiteral("embedded");
    QString audioSourcePath;
    QString audioSourceOriginalPath;
    QString audioSourceStatus = QStringLiteral("unknown");
    int audioStreamIndex = -1;
    QString transcriptActiveCutPath;
    bool transcriptActiveCutPathFrozen = false;
    QString audioBusId;
    qreal audioGain = 1.0;
    qreal audioPan = 0.0;
    bool audioSolo = false;
    bool audioSpeechFilterAware = false;
    QString beatRhythmId;
    qreal beatVolume = 1.0;
    int beatBars = 8;
    qreal beatSwing = 0.0;
    jcut::audio::DynamicsSettingsCore audioDynamics;
    bool audioDynamicsSet = false;
    bool audioLinkedToVideo = true;
    qint64 audioSourceLastVerifiedMs = 0;
    qreal sourceFps = static_cast<qreal>(kTimelineFps);
    int64_t sourceDurationFrames = 0;
    QSize sourceFrameSize;
    int64_t sourceInFrame = 0;
    int64_t sourceInSubframeSamples = 0;
    int64_t startFrame = 0;
    int64_t startSubframeSamples = 0;
    int64_t durationFrames = 90;
    int64_t durationSubframeSamples = 0;
    int trackIndex = 0;
    // Compositing order is intentionally independent from timeline layout.
    // Automatic preserves legacy track-based stacking until a clip is assigned
    // an explicit level. Higher levels are drawn later (in front).
    int zLevel = kAutomaticZLevel;
    bool zLevelUserSet = false;
    qreal playbackRate = 1.0;
    bool videoEnabled = true;
    bool audioEnabled = true;
    QColor color;
    qreal brightness = 0.0;
    qreal contrast = 1.0;
    qreal saturation = 1.0;
    qreal opacity = 1.0;
    qreal baseTranslationX = 0.0;
    qreal baseTranslationY = 0.0;
    qreal baseRotation = 0.0;
    qreal baseScaleX = 1.0;
    qreal baseScaleY = 1.0;
    bool speakerFramingEnabled = false;
    qreal speakerFramingBakedTargetXNorm = 0.5;
    qreal speakerFramingBakedTargetYNorm = 0.35;
    qreal speakerFramingBakedTargetBoxNorm = -1.0;
    qreal speakerFramingMinConfidence = 0.08;
    int speakerFramingManualTrackId = -1;
    QString speakerFramingManualStreamId;
    int speakerFramingCenterSmoothingFrames = 0;
    int speakerFramingZoomSmoothingFrames = 0;
    int speakerFramingSmoothingMode = 0;
    qreal speakerFramingCenterSmoothingStrength = 1.0;
    qreal speakerFramingZoomSmoothingStrength = 1.0;
    int speakerFramingGapHoldFrames = 0;
    int speakerSectionMinimumWords = 10;
    QVector<int> selectedFaceTrackIds;
    static constexpr qreal kSpeakerFramingSmoothingStrengthMax = 5.0;
    bool transformSkipAwareTiming = true;
    bool effectSkipAwareTiming = true;
    bool surfaceBackground360 = false;
    QVector<TransformKeyframe> transformKeyframes;
    QVector<WarpKeyframe> warpKeyframes;
    QVector<BoolKeyframe> speakerFramingEnabledKeyframes;
    QVector<TransformKeyframe> speakerFramingKeyframes;
    QVector<TransformKeyframe> speakerFramingTargetKeyframes;
    bool gradingPreviewEnabled = true;
    QVector<GradingKeyframe> gradingKeyframes;
    QVector<OpacityKeyframe> opacityKeyframes;
    QVector<TitleKeyframe> titleKeyframes;
    TitleLifetimeEffect titleLifetimeEffect = TitleLifetimeEffect::None;
    qreal titleLifetimeEffectFlySeconds = 0.35;
    bool speakerTitleEngineActive = false;
    TranscriptOverlaySettings transcriptOverlay;
    int fadeSamples = 250;
    bool locked = false;
    bool maskEnabled = false;
    QString maskFramesDir;
    QString maskOriginalFramesDir;
    QVector<MaskFuzzyRemoveEdit> maskFuzzyRemoveEdits;
    // Runtime availability is deliberately not serialized. maskEnabled is the
    // user's durable intent; discovery/render validation may temporarily make
    // an ordinal sidecar unavailable without changing that intent.
    bool maskSidecarAvailable = true;
    QString maskSidecarAvailabilityIssue;
    qreal maskFeather = 0.0;
    qreal maskFeatherGamma = 1.0;
    int maskFeatherFalloff = 0; // 0 power, 1 linear, 2 smoothstep, 3 smootherstep, 4 cosine, 5 gaussian
    qreal maskEdgeGrayAmount = 0.0;
    qreal maskEdgeGrayWidth = 0.25;
    qreal maskEdgeGrayGamma = 1.0;
    qreal maskDilate = 0.0;
    qreal maskErode = 0.0;
    qreal maskBlur = 0.0;
    bool maskTemporalStabilizeEnabled = false;
    qreal maskTemporalStabilizeStrength = 0.75;
    int maskTemporalStabilizeMotionRadius = 4;
    bool maskInvert = false;
    bool maskShowOnly = false;
    qreal maskOpacity = 1.0;
    bool maskGradeEnabled = false;
    qreal maskGradeBrightness = 0.0;
    qreal maskGradeContrast = 1.0;
    qreal maskGradeSaturation = 1.0;
    QVector<QPointF> maskGradeCurvePointsR;
    QVector<QPointF> maskGradeCurvePointsG;
    QVector<QPointF> maskGradeCurvePointsB;
    QVector<QPointF> maskGradeCurvePointsLuma;
    bool maskGradeCurveSmoothingEnabled = true;
    bool maskDropShadowEnabled = false;
    qreal maskDropShadowRadius = 12.0;
    qreal maskDropShadowOffsetX = 0.0;
    qreal maskDropShadowOffsetY = 4.0;
    qreal maskDropShadowOpacity = 0.45;
    bool maskForegroundLayerEnabled = false;
    bool maskRepeatEnabled = false;
    qreal maskRepeatDeltaX = 160.0;
    qreal maskRepeatDeltaY = 0.0;
    // Edge fill is owned by the clip and is independent of the synthesis
    // preset so both effects can be composed.
    BackgroundFillEffect edgeFillEffect = BackgroundFillEffect::None;
    int edgeFillPixels = 1;
    qreal edgeFillPower = 2.0;
    qreal edgeFillOpacity = 1.0;
    qreal edgeFillBrightness = 0.0;
    qreal edgeFillSaturation = 1.0;
    ClipEffectPreset effectPreset = ClipEffectPreset::None;
    bool effectEnabled = true;
    QVector<BoolKeyframe> effectEnabledKeyframes;
    QVector<EffectParameterKeyframe> effectParameterKeyframes;
    QString effectModulationMode = QStringLiteral("none");
    QString effectModulationTarget = QStringLiteral("scale");
    qreal effectModulationAmount = 0.0;
    qreal effectModulationRate = 1.0;
    qreal effectModulationPhaseDegrees = 0.0;
    int effectRows = 32;
    qreal effectSpeed = 1.0;
    qreal effectScale = 1.0;
    bool effectAlternateDirection = true;
    int differenceReferenceFrames = 1;
    qreal differenceThreshold = 0.10;
    qreal differenceSoftness = 0.05;
    int temporalEchoCount = 4;
    int temporalEchoSpacingFrames = 2;
    qreal temporalEchoDecay = 0.65;
    ClipTilingPattern tilingPattern = ClipTilingPattern::Grid;
    qreal tilingSpacing = 1.0;
    bool tilingWrap = true;
    bool tilingUseMaskBounds = false;
    qreal tilingMaskIslandSigma = 0.0;
    bool maskBoundingBoxPreview = false;
    QVector<QPointF> smoothEdgeCurvePoints = {
        QPointF(0.0, 1.0),
        QPointF(0.30, 0.85),
        QPointF(0.70, 0.20),
        QPointF(1.0, 0.0),
    };
    QJsonObject effectParameterSets;
    QVector<CorrectionPolygon> correctionPolygons;
};

struct TimelineTrack {
    QString name;
    // A generated child track is a derived presentation binding. Visibility
    // and grading-preview state remain independently controllable, while its
    // identity, position, lifecycle, and effects belong to its generated
    // clips. Mask Matte tracks contain one child; transcript title tracks can
    // contain several children owned by the same parent.
    bool generatedChildTrack = false;
    QString parentClipId;
    QString childClipId;
    int height = 72;
    TrackVisualMode visualMode = TrackVisualMode::Enabled;
    bool gradingPreviewEnabled = true;
    bool audioEnabled = true;
    QString audioBusId;
    qreal audioGain = 1.0;
    bool audioMuted = false;
    bool audioSolo = false;
    bool audioWaveformVisible = true;
    ClipEffectPreset effectPreset = ClipEffectPreset::None;
    int effectRows = 32;
    qreal effectSpeed = 1.0;
    qreal effectScale = 1.0;
    bool effectAlternateDirection = true;
    int differenceReferenceFrames = 1;
    qreal differenceThreshold = 0.10;
    qreal differenceSoftness = 0.05;
    int temporalEchoCount = 4;
    int temporalEchoSpacingFrames = 2;
    qreal temporalEchoDecay = 0.65;
    ClipTilingPattern tilingPattern = ClipTilingPattern::Grid;
    qreal tilingSpacing = 1.0;
    bool tilingWrap = true;
    bool tilingUseMaskBounds = false;
    qreal tilingMaskIslandSigma = 0.0;
    QJsonObject effectParameterSets;
};
