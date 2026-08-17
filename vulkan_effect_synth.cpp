#include "vulkan_effect_synth.h"

#include <QMatrix4x4>
#include <QVector3D>
#include <QVector4D>
#include <QtGlobal>

#include <algorithm>
#include <cmath>

namespace render_detail {
namespace {

struct SynthNode {
    VulkanEffectPipelinePlan::DrawPass pass;
    float cameraDepth = 0.0f;
};

QPointF projectedPoint(const QVector3D& worldPoint,
                       const QMatrix4x4& viewProjection,
                       const QRectF& outputRect)
{
    const QVector4D clip = viewProjection * QVector4D(worldPoint, 1.0f);
    const float invW = std::abs(clip.w()) > 0.00001f ? 1.0f / clip.w() : 1.0f;
    const float ndcX = clip.x() * invW;
    const float ndcY = clip.y() * invW;
    return QPointF(outputRect.left() + (static_cast<qreal>(ndcX) + 1.0) * 0.5 * outputRect.width(),
                   outputRect.top() + (1.0 - (static_cast<qreal>(ndcY) + 1.0) * 0.5) * outputRect.height());
}

} // namespace

QVector<VulkanEffectPipelinePlan::DrawPass> vulkanSynth3DDrawPasses(
    const VulkanSynth3DParams& params)
{
    QVector<VulkanEffectPipelinePlan::DrawPass> draws;
    if (params.outputRect.isEmpty()) {
        return draws;
    }

    constexpr qreal kTwoPi = 6.28318530717958647692;
    const int count = qBound(1, params.copyCount, 96);
    const qreal aspect = std::max<qreal>(0.001, params.sourceAspect);
    const qreal scale = qBound<qreal>(0.1, params.scale, 8.0);
    const qreal speed = qBound<qreal>(-8.0, params.speed, 8.0);
    const qreal phase = params.timelineFrame * speed * 0.018;

    QMatrix4x4 view;
    view.lookAt(QVector3D(0.0f, 0.0f, 5.4f),
                QVector3D(0.0f, 0.0f, 0.0f),
                QVector3D(0.0f, 1.0f, 0.0f));

    QMatrix4x4 projection;
    const qreal outputAspect = params.outputRect.height() > 0.0
        ? params.outputRect.width() / params.outputRect.height()
        : 1.0;
    projection.perspective(44.0f,
                           static_cast<float>(std::max<qreal>(0.001, outputAspect)),
                           0.1f,
                           32.0f);
    const QMatrix4x4 viewProjection = projection * view;

    QVector<SynthNode> nodes;
    nodes.reserve(count);
    for (int i = 0; i < count; ++i) {
        const qreal t = count <= 1
            ? 0.0
            : static_cast<qreal>(i) / static_cast<qreal>(count - 1);
        const qreal angle = phase + (kTwoPi * 2.0 * t);
        const qreal lane = -0.88 + 1.76 * ((static_cast<qreal>(i) + 0.5) / static_cast<qreal>(count));
        const qreal radius = 1.28 * qBound<qreal>(0.35, scale, 3.5);
        const qreal x = std::sin(angle) * radius;
        const qreal y = lane + std::sin(angle * 1.7 + phase * 2.3) * 0.34;
        const qreal z = std::cos(angle) * 1.12;

        const QVector3D worldPoint(static_cast<float>(x),
                                   static_cast<float>(y),
                                   static_cast<float>(z));
        const QPointF center = projectedPoint(worldPoint, viewProjection, params.outputRect);
        const qreal cameraDepth = 5.4 - z;
        const qreal depthScale = qBound<qreal>(0.46, 5.4 / std::max<qreal>(0.001, cameraDepth), 1.58);
        const qreal pulse = 0.82 + 0.18 * std::sin(phase * 3.0 + static_cast<qreal>(i) * 0.9);
        const qreal baseTileH = std::min(params.outputRect.width(), params.outputRect.height()) * 0.13;
        const qreal tileH = std::max<qreal>(4.0, baseTileH * scale * depthScale * pulse);
        const qreal tileW = std::max<qreal>(4.0, tileH * aspect);

        SynthNode node;
        node.cameraDepth = static_cast<float>(cameraDepth);
        node.pass.outputRect = QRectF(center.x() - tileW * 0.5,
                                      center.y() - tileH * 0.5,
                                      tileW,
                                      tileH);
        node.pass.rotationDegrees =
            (params.alternateHandedness ? z : -z) * 32.0 +
            std::sin(angle + phase) * 9.0;
        node.pass.opacityMultiplier =
            static_cast<float>(qBound<qreal>(0.22, 0.56 + depthScale * 0.32 + z * 0.18, 1.0));
        node.pass.shaderMode = kVulkanEffectModeSynth3D;
        node.pass.depthSortKey = cameraDepth;
        nodes.push_back(node);
    }

    std::sort(nodes.begin(), nodes.end(), [](const SynthNode& a, const SynthNode& b) {
        return a.cameraDepth > b.cameraDepth;
    });

    draws.reserve(nodes.size());
    for (const SynthNode& node : nodes) {
        draws.push_back(node.pass);
    }
    return draws;
}

QVector<VulkanEffectPipelinePlan::DrawPass> vulkanLoomPatternDrawPasses(
    const VulkanLoomPatternParams& params)
{
    QVector<VulkanEffectPipelinePlan::DrawPass> draws;
    if (params.outputRect.isEmpty()) {
        return draws;
    }

    const int count = qBound(1, params.copyCount, 96);
    const qreal aspect = std::max<qreal>(0.001, params.sourceAspect);
    const qreal scale = qBound<qreal>(0.1, params.scale, 8.0);
    const qreal speed = qBound<qreal>(-8.0, params.speed, 8.0);
    const qreal spacing = qBound<qreal>(0.1, params.spacing, 8.0);
    const qreal baseTileW = params.outputRect.width() /
        static_cast<qreal>(qBound(1, count, 96));
    const qreal tileW = std::max<qreal>(2.0, baseTileW * scale);
    const qreal tileH = std::max<qreal>(2.0, tileW / aspect);
    const qreal stepX = std::max<qreal>(1.0, tileW * spacing);
    const qreal stepY = std::max<qreal>(1.0, tileH * spacing);

    auto addPass = [&](const QRectF& rect, qreal rotationDegrees, qreal opacity) {
        VulkanEffectPipelinePlan::DrawPass pass;
        pass.outputRect = rect;
        pass.rotationDegrees = rotationDegrees;
        pass.opacityMultiplier =
            static_cast<float>(qBound<qreal>(0.05, opacity, 1.0));
        pass.shaderMode = params.shaderMode;
        draws.push_back(pass);
    };

    if (params.pattern == ClipTilingPattern::Houndstooth) {
        const qreal phase = std::fmod(params.timelineFrame * speed * tileW * 0.012, stepX);
        const qreal normalizedPhase = phase < 0.0 ? phase + stepX : phase;
        const qreal startY = params.wrap
            ? params.outputRect.top() - stepY
            : params.outputRect.top();
        const qreal endY = params.wrap
            ? params.outputRect.bottom() + stepY
            : params.outputRect.bottom() - tileH + 1.0;
        int row = 0;
        for (qreal y = startY; y < endY; y += stepY, ++row) {
            const qreal rowOffset =
                params.alternateDirection && (row % 2) ? stepX * 0.5 : 0.0;
            const qreal startX = params.wrap
                ? params.outputRect.left() - stepX + normalizedPhase - rowOffset
                : params.outputRect.left() - rowOffset;
            const qreal endX = params.wrap
                ? params.outputRect.right() + stepX
                : params.outputRect.right();
            int column = 0;
            for (qreal x = startX; x < endX; x += stepX, ++column) {
                const bool flip = ((row + column) % 2) != 0;
                const qreal toothW = tileW * 0.5;
                const qreal toothH = tileH * 0.5;
                const qreal rotation = flip ? -45.0 : 45.0;
                addPass(QRectF(x, y, tileW, tileH), flip ? 180.0 : 0.0, 0.92);
                addPass(QRectF(x + toothW * 0.5, y + toothH * 0.12, toothW, toothH),
                        rotation,
                        0.82);
                addPass(QRectF(x + tileW - toothW * 1.05,
                               y + tileH - toothH * 0.86,
                               toothW,
                               toothH),
                        rotation,
                        0.78);
            }
        }
    } else if (params.pattern == ClipTilingPattern::Kente) {
        const int bands = qBound(2, count, 32);
        const qreal bandH = params.outputRect.height() / static_cast<qreal>(bands);
        const qreal phase = std::fmod(params.timelineFrame * speed * tileW * 0.01, stepX);
        const qreal normalizedPhase = phase < 0.0 ? phase + stepX : phase;
        for (int band = 0; band < bands; ++band) {
            const qreal y = params.outputRect.top() + static_cast<qreal>(band) * bandH;
            const qreal direction = params.alternateDirection && (band % 2) ? -1.0 : 1.0;
            const qreal bandPhase = normalizedPhase * direction +
                static_cast<qreal>((band * 7) % 5) * stepX * 0.17;
            const qreal stripeH = std::max<qreal>(2.0, bandH * 0.82);
            const qreal motifW = std::max<qreal>(2.0, tileW * (1.0 + 0.24 * (band % 3)));
            const qreal motifStep = std::max<qreal>(1.0, motifW * spacing);
            for (qreal x = params.outputRect.left() - motifStep + bandPhase;
                 x < params.outputRect.right() + motifStep;
                 x += motifStep) {
                const bool vertical = (band % 3) == 1;
                addPass(QRectF(x, y + (bandH - stripeH) * 0.5, motifW, stripeH),
                        vertical ? 90.0 : 0.0,
                        0.88);
                addPass(QRectF(x + motifW * 0.18,
                               y + bandH * 0.16,
                               motifW * 0.22,
                               bandH * 0.68),
                        vertical ? 0.0 : 90.0,
                        0.72);
                addPass(QRectF(x + motifW * 0.58,
                               y + bandH * 0.08,
                               motifW * 0.34,
                               bandH * 0.36),
                        band % 2 ? -35.0 : 35.0,
                        0.68);
            }
        }
    }

    return draws;
}

} // namespace render_detail
