#pragma once

#include "cpu_overlay_render_backend.h"
#include "editor_shared_transcript_types.h"
#include "vulkan_resources.h"
#include "title_mesh_extrusion.h"

#include <QHash>
#include <QColor>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QVector>

#include <cstddef>
#include <memory>
#include <vector>

#include <vulkan/vulkan.h>

class QVulkanDeviceFunctions;
struct EvaluatedTitle;

struct VulkanTextLayoutDebug {
    bool valid = false;
    QString atlasKey;
    QString layoutKey;
    QSize atlasSize;
    int glyphAtlasEntryCount = 0;
    int glyphDrawCount = 0;
    int cardCount = 0;
    int backgroundCount = 0;
    int highlightCount = 0;
    QVector<QRectF> glyphRects;
    QVector<QColor> glyphColors;
    QVector<QRectF> cards;
    QVector<QRectF> backgrounds;
    QVector<QRectF> surfaceBackgrounds;
    QVector<QRectF> highlights;
    QRectF textRect;
    QRectF titleMeshSurfaceBounds;
    QRectF surfaceRect;
    int surfaceTextTriangleCount = 0;
    int visibleSurfaceTextTriangleCount = 0;
};

struct VulkanTitleMeshCacheStats {
    qsizetype entryCount = 0;
    qsizetype retiredCount = 0;
    quint64 residentBytes = 0;
    quint64 retiredBytes = 0;
    quint64 hitCount = 0;
    quint64 rebuildCount = 0;
    quint64 evictionCount = 0;
};

class VulkanTextPipeline final {
public:
    struct Push {
        float mvp[16]{};
        float uvRect[4]{};
        float color[4]{};
        float material[4]{};
        float patternRect[4]{};
        float extra[4]{};
    };

    ~VulkanTextPipeline();

    bool initialize(VkDevice device,
                    QVulkanDeviceFunctions* funcs,
                    VkRenderPass renderPass,
                    VkDescriptorSetLayout descriptorSetLayout,
                    QString* errorMessage);
    void destroy();
    bool isReady() const { return m_ready; }

    void bindAndDraw(VkCommandBuffer commandBuffer,
                     const VkViewport& viewport,
                     const VkRect2D& scissor,
                     VkDescriptorSet descriptorSet,
                     uint32_t dynamicUniformOffset,
                     const Push& push) const;
    void bindAndDrawMesh(VkCommandBuffer commandBuffer,
                         const VkViewport& viewport,
                         const VkRect2D& scissor,
                         VkDescriptorSet descriptorSet,
                         uint32_t dynamicUniformOffset,
                         VkBuffer vertexBuffer,
                         uint32_t vertexCount,
                         const Push& push,
                         uint32_t firstVertex = 0) const;

private:
    VkShaderModule createShaderModule(const QString& path, QString* errorMessage);

    VkDevice m_device = VK_NULL_HANDLE;
    QVulkanDeviceFunctions* m_funcs = nullptr;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkPipeline m_meshPipeline = VK_NULL_HANDLE;
    VkShaderModule m_vertShader = VK_NULL_HANDLE;
    VkShaderModule m_fragShader = VK_NULL_HANDLE;
    VkShaderModule m_meshVertShader = VK_NULL_HANDLE;
    VkShaderModule m_meshFragShader = VK_NULL_HANDLE;
    bool m_ready = false;
};

class VulkanTextRenderer final {
public:
    enum class TitleDepthPass {
        All,
        BehindSubject,
        InFrontOfSubject,
    };

    VulkanTextRenderer() = default;
    ~VulkanTextRenderer();

    VulkanTextRenderer(const VulkanTextRenderer&) = delete;
    VulkanTextRenderer& operator=(const VulkanTextRenderer&) = delete;

    bool initialize(VkPhysicalDevice physicalDevice,
                    VkDevice device,
                    QVulkanDeviceFunctions* funcs,
                    VkRenderPass renderPass,
                    QString* errorMessage);
    void destroy();
    bool isReady() const;
    QString lastFailureReason() const { return m_lastFailureReason; }
    bool beginFrameUploads(size_t frameSlot, size_t frameSlotCount);
    VulkanTitleMeshCacheStats titleMeshCacheStats() const;

    bool drawSpeakerLabel(VkCommandBuffer commandBuffer,
                          const QSize& swapSize,
                          const QSize& outputSize,
                          const QRectF& outputTargetRect,
                          const render_detail::SpeakerLabelOverlaySpec& spec);
    bool prepareSpeakerLabelAtlas(VkCommandBuffer commandBuffer,
                                  const QSize& outputSize,
                                  const render_detail::SpeakerLabelOverlaySpec& spec);
    bool speakerLabelAtlasNeedsUpload(
        const QSize& outputSize,
        const render_detail::SpeakerLabelOverlaySpec& spec) const;
    bool drawTranscriptOverlay(VkCommandBuffer commandBuffer,
                               const QSize& swapSize,
                               const QSize& outputSize,
                               const QRectF& outputTargetRect,
                               const TimelineClip& clip,
                               const TranscriptOverlayLayout& layout,
                               const QRectF& outputRect,
                               const QString& speakerTitle,
                               qreal opacityMultiplier = 1.0);
    bool prepareTranscriptOverlayAtlas(VkCommandBuffer commandBuffer,
                                       const QSize& outputSize,
                                       const TimelineClip& clip,
                                       const TranscriptOverlayLayout& layout,
                                       const QRectF& outputRect,
                                       const QString& speakerTitle);
    bool transcriptOverlayAtlasNeedsUpload(const QSize& outputSize,
                                           const TimelineClip& clip,
                                           const TranscriptOverlayLayout& layout,
                                           const QRectF& outputRect,
                                           const QString& speakerTitle) const;
    bool drawTitleOverlay3D(VkCommandBuffer commandBuffer,
                            const QSize& swapSize,
                            const QSize& outputSize,
                            const QRectF& outputTargetRect,
                            const EvaluatedTitle& title,
                            TitleDepthPass depthPass = TitleDepthPass::All);
    bool prepareTitleOverlayAtlas(VkCommandBuffer commandBuffer,
                                  const QSize& outputSize,
                                  const EvaluatedTitle& title);
    bool titleOverlayAtlasNeedsUpload(const QSize& outputSize,
                                      const EvaluatedTitle& title) const;
    VulkanTextLayoutDebug buildSpeakerLabelLayoutForTesting(
        const QSize& outputSize,
        const render_detail::SpeakerLabelOverlaySpec& spec) const;
    VulkanTextLayoutDebug buildTranscriptOverlayLayoutForTesting(
        const QSize& outputSize,
        const TimelineClip& clip,
        const TranscriptOverlayLayout& layout,
        const QRectF& outputRect,
        const QString& speakerTitle) const;
    VulkanTextLayoutDebug buildTitleLayoutForTesting(
        const QSize& outputSize,
        const EvaluatedTitle& title) const;

private:
    struct Glyph {
        QRectF uv;
        QRectF erodedUv;
        QSize size;
        QPointF bearing;
        qreal advance = 0.0;
    };
    struct LaidOutGlyph {
        QRectF rect;
        QRectF uv;
        QColor color;
        int materialStyle = 0;
        qreal patternScale = 1.0;
        QRectF patternUv;
        QRectF erodedUv;
        bool extrudable = false;
    };
    struct TranscriptBackground {
        QRectF rect;
        QRectF uv;
        QColor color;
        qreal radius = 0.0;
        int materialStyle = 0;
        qreal patternScale = 1.0;
        QRectF patternUv;
    };
    struct TranscriptHighlight {
        QRectF rect;
        QColor color;
    };
    struct Atlas {
        QString key;
        render_detail::OverlayImage image;
        QHash<QString, Glyph> glyphs;
        QRectF solidUv;
        QRectF textPatternUv;
        QRectF framePatternUv;
        QRectF logoUv;
    };
    struct SpeakerLayoutCache {
        bool valid = false;
        QString layoutKey;
        Atlas atlas;
        QVector<LaidOutGlyph> glyphs;
        QVector<QRectF> cards;
    };
    struct TranscriptLayoutCache {
        bool valid = false;
        QString layoutKey;
        QString atlasKey;
        Atlas atlas;
        QVector<LaidOutGlyph> glyphs;
        QVector<TranscriptBackground> backgrounds;
        QVector<TranscriptHighlight> highlights;
    };
    struct TitleLayoutCache {
        bool valid = false;
        QString layoutKey;
        QString atlasKey;
        Atlas atlas;
        QVector<LaidOutGlyph> glyphs;
        QVector<TranscriptBackground> backgrounds;
        QPointF center;
        QRectF textRect;
        QRectF surfaceRect;
        QString meshKey;
        QVector<TitleMeshVertex> meshVertices;
    };
    struct TitleLayoutCacheEntry {
        TitleLayoutCache layout;
        quint64 lastUseSerial = 0;
    };

    bool buildAtlasAndLayout(const QSize& outputSize,
                             const render_detail::SpeakerLabelOverlaySpec& spec,
                             Atlas* atlas,
                             QVector<LaidOutGlyph>* glyphs,
                             QVector<QRectF>* cards) const;
    bool buildTranscriptAtlasAndLayout(const QSize& outputSize,
                                       const TimelineClip& clip,
                                       const TranscriptOverlayLayout& layout,
                                       const QRectF& outputRect,
                                       const QString& speakerTitle,
                                       Atlas* atlas,
                                       QVector<LaidOutGlyph>* glyphs,
                                       QVector<TranscriptBackground>* backgrounds,
                                       QVector<TranscriptHighlight>* highlights) const;
    bool buildTranscriptAtlas(const TimelineClip& clip,
                              const TranscriptOverlayLayout& layout,
                              const QString& speakerTitle,
                              Atlas* atlas) const;
    bool buildTranscriptLayout(const QSize& outputSize,
                               const TimelineClip& clip,
                               const TranscriptOverlayLayout& layout,
                               const QRectF& outputRect,
                               const QString& speakerTitle,
                               const Atlas& atlas,
                               QVector<LaidOutGlyph>* glyphs,
                               QVector<TranscriptBackground>* backgrounds,
                               QVector<TranscriptHighlight>* highlights) const;
    bool buildTitleAtlasAndLayout(const QSize& outputSize,
                                  const EvaluatedTitle& title,
                                  Atlas* atlas,
                                  QVector<LaidOutGlyph>* glyphs,
                                  QVector<TranscriptBackground>* backgrounds,
                                  QPointF* center,
                                  QRectF* surfaceRect) const;
    const SpeakerLayoutCache* speakerLabelLayout(const QSize& outputSize,
                                                 const render_detail::SpeakerLabelOverlaySpec& spec) const;
    const TranscriptLayoutCache* transcriptOverlayLayout(const QSize& outputSize,
                                                        const TimelineClip& clip,
                                                        const TranscriptOverlayLayout& layout,
                                                        const QRectF& outputRect,
                                                        const QString& speakerTitle) const;
    const TitleLayoutCache* titleOverlayLayout(const QSize& outputSize,
                                               const EvaluatedTitle& title) const;
    bool ensureAtlasUploaded(VkCommandBuffer commandBuffer, const Atlas& atlas);
    bool atlasIsResident(const QString& atlasKey) const;
    VulkanResources* activeAtlasResources() const;
    bool fail(const QString& reason) const;
    void drawGlyph(VkCommandBuffer commandBuffer,
                   const QSize& swapSize,
                   const QRectF& rect,
                   const QRectF& uv,
                   const QColor& color);
    void drawSolidRoundedRect(VkCommandBuffer commandBuffer,
                              const QSize& swapSize,
                              const QRectF& rect,
                              qreal radius,
                              const QRectF& uv,
                              const QColor& color);
    void drawGlyphWithMvp(VkCommandBuffer commandBuffer,
                          const QSize& swapSize,
                          const float mvp[16],
                          const QRectF& uv,
                          const QColor& color,
                          int materialStyle = 0,
                          qreal patternScale = 1.0,
                          const QRectF& patternUv = QRectF());
    bool drawTitleMesh(VkCommandBuffer commandBuffer,
                       const QSize& swapSize,
                       const QSize& outputSize,
                       const QRectF& outputTargetRect,
                       const EvaluatedTitle& title,
                       const TitleLayoutCache& layout,
                       TitleDepthPass depthPass,
                       qreal opacityMultiplier,
                       const QColor& colorOverride = QColor(),
                       const QPointF& centerOffset = QPointF());
    bool drawTitleSurfaceBackground(VkCommandBuffer commandBuffer,
                                    const QSize& swapSize,
                                    const QSize& outputSize,
                                    const QRectF& outputTargetRect,
                                    const EvaluatedTitle& title,
                                    const TitleLayoutCache& layout,
                                    const TranscriptBackground& background,
                                    const QPointF& animationOffset,
                                    TitleDepthPass depthPass,
                                    qreal opacityMultiplier);
    struct TitleMeshBufferEntry {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize capacity = 0;
        uint32_t vertexCount = 0;
        uint32_t behindVertexCount = 0;
        uint32_t frontFirstVertex = 0;
        uint32_t frontVertexCount = 0;
        bool uploaded = false;
        quint64 lastUseSerial = 0;
        quint64 lastUseFrameGeneration = 0;
        size_t lastUseFrameSlot = 0;
    };
    bool ensureTitleMeshBuffer(const QString& key,
                               VkDeviceSize bytes,
                               TitleMeshBufferEntry** entry);
    uint32_t findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags properties) const;
    void destroyTitleMeshBuffer(TitleMeshBufferEntry* entry);
    void pruneTitleMeshBuffersForCurrentFrameSlot(VkDeviceSize incomingBytes = 0);

    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    QVulkanDeviceFunctions* m_funcs = nullptr;
    std::unique_ptr<VulkanResources> m_atlasResources;
    std::unique_ptr<VulkanTextPipeline> m_pipeline;
    struct GpuAtlasCacheEntry {
        QString key;
        std::unique_ptr<VulkanResources> resources;
        qsizetype bytes = 0;
        quint64 lastUseSerial = 0;
        size_t uploadFrameSlot = 0;
        bool stagingReleaseEligible = false;
    };
    std::vector<GpuAtlasCacheEntry> m_gpuAtlasCache;
    VulkanResources* m_activeAtlasResources = nullptr;
    size_t m_frameUploadSlot = 0;
    size_t m_frameUploadSlotCount = VulkanResources::kDescriptorSetCount;
    quint64 m_gpuAtlasUseSerial = 0;
    QString m_uploadedAtlasKey;
    mutable QString m_lastFailureReason;
    mutable SpeakerLayoutCache m_speakerLayoutCache;
    mutable TranscriptLayoutCache m_transcriptLayoutCache;
    mutable QHash<QString, TitleLayoutCacheEntry> m_titleLayoutCache;
    mutable quint64 m_titleLayoutCacheUseSerial = 0;
    struct RetiredTitleMeshBuffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize capacity = 0;
        size_t releaseFrameSlot = 0;
    };
    QHash<QString, TitleMeshBufferEntry> m_titleMeshBuffers;
    QVector<RetiredTitleMeshBuffer> m_retiredTitleMeshBuffers;
    quint64 m_titleMeshUseSerial = 0;
    quint64 m_titleMeshFrameGeneration = 0;
    quint64 m_titleMeshHitCount = 0;
    quint64 m_titleMeshRebuildCount = 0;
    quint64 m_titleMeshEvictionCount = 0;
};
