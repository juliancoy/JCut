#pragma once

#include "editor_shared_effects.h"

#include <QString>

enum class RenderCompositingPass {
    SourceMedia,
    SourceBoundEffects,
    SpeechFilterTransition,
    GeneratedSourceEffects,
    PostFilterOverlay,
    ExportGuides,
    Diagnostics,
};

enum class RenderEffectPolicy {
    SourceBound,
    AuthoredOverlayOnly,
    None,
};

enum class RenderBlendPolicy {
    OpaqueOrAlpha,
    PremultipliedAlpha,
    AdditiveDiagnostic,
};

struct RenderCompositingPolicy {
    RenderCompositingPass pass = RenderCompositingPass::SourceMedia;
    RenderLayerTimingPolicy timing = RenderLayerTimingPolicy::SourceVideo;
    RenderEffectPolicy effects = RenderEffectPolicy::SourceBound;
    RenderBlendPolicy blend = RenderBlendPolicy::OpaqueOrAlpha;
    bool participatesInSpeechFilterTransition = true;
};

struct RenderCompositionGraph {
    RenderCompositingPass sourceMedia = RenderCompositingPass::SourceMedia;
    RenderCompositingPass sourceBoundEffects =
        RenderCompositingPass::SourceBoundEffects;
    RenderCompositingPass speechFilterTransition =
        RenderCompositingPass::SpeechFilterTransition;
    RenderCompositingPass generatedSourceEffects =
        RenderCompositingPass::GeneratedSourceEffects;
    RenderCompositingPass postFilterOverlay =
        RenderCompositingPass::PostFilterOverlay;
    RenderCompositingPass exportGuides = RenderCompositingPass::ExportGuides;
    RenderCompositingPass diagnostics = RenderCompositingPass::Diagnostics;
};

constexpr int renderCompositingPassOrder(RenderCompositingPass pass)
{
    switch (pass) {
    case RenderCompositingPass::SourceMedia:
        return 0;
    case RenderCompositingPass::SourceBoundEffects:
        return 10;
    case RenderCompositingPass::SpeechFilterTransition:
        return 20;
    case RenderCompositingPass::GeneratedSourceEffects:
        return 30;
    case RenderCompositingPass::PostFilterOverlay:
        return 40;
    case RenderCompositingPass::ExportGuides:
        return 50;
    case RenderCompositingPass::Diagnostics:
        return 60;
    }
    return 0;
}

inline RenderCompositionGraph canonicalRenderCompositionGraph()
{
    return RenderCompositionGraph{};
}

inline RenderCompositingPolicy sourceVideoCompositingPolicy()
{
    return RenderCompositingPolicy{
        RenderCompositingPass::SourceMedia,
        RenderLayerTimingPolicy::SourceVideo,
        RenderEffectPolicy::SourceBound,
        RenderBlendPolicy::OpaqueOrAlpha,
        true};
}

inline RenderCompositingPolicy sourceBoundEffectCompositingPolicy()
{
    return RenderCompositingPolicy{
        RenderCompositingPass::SourceBoundEffects,
        RenderLayerTimingPolicy::SourceVideo,
        RenderEffectPolicy::SourceBound,
        RenderBlendPolicy::PremultipliedAlpha,
        true};
}

inline RenderCompositingPolicy speechFilterTransitionCompositingPolicy()
{
    return RenderCompositingPolicy{
        RenderCompositingPass::SpeechFilterTransition,
        RenderLayerTimingPolicy::SourceVideo,
        RenderEffectPolicy::SourceBound,
        RenderBlendPolicy::PremultipliedAlpha,
        true};
}

inline RenderCompositingPolicy generatedSourceEffectCompositingPolicy()
{
    return RenderCompositingPolicy{
        RenderCompositingPass::GeneratedSourceEffects,
        RenderLayerTimingPolicy::SourceVideo,
        RenderEffectPolicy::SourceBound,
        RenderBlendPolicy::PremultipliedAlpha,
        true};
}

inline RenderCompositingPolicy postFilterOverlayCompositingPolicy()
{
    return RenderCompositingPolicy{
        RenderCompositingPass::PostFilterOverlay,
        RenderLayerTimingPolicy::PostFilterOverlay,
        RenderEffectPolicy::AuthoredOverlayOnly,
        RenderBlendPolicy::PremultipliedAlpha,
        false};
}

inline RenderCompositingPolicy exportGuideCompositingPolicy()
{
    return RenderCompositingPolicy{
        RenderCompositingPass::ExportGuides,
        RenderLayerTimingPolicy::PostFilterOverlay,
        RenderEffectPolicy::None,
        RenderBlendPolicy::PremultipliedAlpha,
        false};
}

constexpr bool renderCompositingPassPrecedesPostFilterOverlay(
    RenderCompositingPass pass)
{
    return renderCompositingPassOrder(pass) <
           renderCompositingPassOrder(RenderCompositingPass::PostFilterOverlay);
}

constexpr bool renderCompositingPassIsPostFilterOverlay(
    RenderCompositingPass pass)
{
    return pass == RenderCompositingPass::PostFilterOverlay;
}

inline bool renderCompositingPolicyIsValidPostFilterOverlay(
    const RenderCompositingPolicy& policy)
{
    return renderCompositingPassIsPostFilterOverlay(policy.pass) &&
           policy.timing == RenderLayerTimingPolicy::PostFilterOverlay &&
           policy.blend == RenderBlendPolicy::PremultipliedAlpha &&
           !policy.participatesInSpeechFilterTransition;
}

inline QString renderCompositingPassName(RenderCompositingPass pass)
{
    switch (pass) {
    case RenderCompositingPass::SourceMedia:
        return QStringLiteral("source_media");
    case RenderCompositingPass::SourceBoundEffects:
        return QStringLiteral("source_bound_effects");
    case RenderCompositingPass::SpeechFilterTransition:
        return QStringLiteral("speech_filter_transition");
    case RenderCompositingPass::GeneratedSourceEffects:
        return QStringLiteral("generated_source_effects");
    case RenderCompositingPass::PostFilterOverlay:
        return QStringLiteral("post_filter_overlay");
    case RenderCompositingPass::ExportGuides:
        return QStringLiteral("export_guides");
    case RenderCompositingPass::Diagnostics:
        return QStringLiteral("diagnostics");
    }
    return QStringLiteral("source_media");
}
