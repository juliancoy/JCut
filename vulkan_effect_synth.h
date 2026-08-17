#pragma once

#include "render_vulkan_shared.h"

namespace render_detail {

struct VulkanSynth3DParams {
    QRectF outputRect;
    qreal sourceAspect = 1.0;
    int copyCount = 1;
    qreal scale = 1.0;
    qreal speed = 1.0;
    qreal timelineFrame = 0.0;
    bool alternateHandedness = true;
};

QVector<VulkanEffectPipelinePlan::DrawPass> vulkanSynth3DDrawPasses(
    const VulkanSynth3DParams& params);

struct VulkanLoomPatternParams {
    QRectF outputRect;
    ClipTilingPattern pattern = ClipTilingPattern::Grid;
    qreal sourceAspect = 1.0;
    int copyCount = 1;
    qreal scale = 1.0;
    qreal speed = 1.0;
    qreal spacing = 1.0;
    qreal timelineFrame = 0.0;
    bool alternateDirection = true;
    bool wrap = false;
    float shaderMode = kVulkanEffectModeNormal;
};

QVector<VulkanEffectPipelinePlan::DrawPass> vulkanLoomPatternDrawPasses(
    const VulkanLoomPatternParams& params);

} // namespace render_detail
