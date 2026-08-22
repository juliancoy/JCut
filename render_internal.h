#pragma once

#include "core/geometry.h"
#include "core/offscreen_vulkan_frame.h"
#include "render.h"

#include "async_decoder.h"
#include "debug_controls.h"
#include "media_pipeline_shared.h"
#include "cpu_overlay_render_backend.h"
#include "ffmpeg_compat.h"

#include <QDir>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QElapsedTimer>
#include <QMutex>
#include <QQueue>
#include <QWaitCondition>

#include <algorithm>
#include <memory>

#include <vulkan/vulkan.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/samplefmt.h>
#include <libavutil/hwcontext.h>
#ifdef EDITOR_HAS_CUDA
#include <libavutil/hwcontext_cuda.h>
#endif
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#ifdef EDITOR_HAS_CUDA
#include <cuda.h>
#endif

struct VulkanTitleMeshCacheStats;

namespace render_detail {

inline constexpr int kRenderAudioSampleRate = 48000;
inline constexpr int kRenderAudioChannels = 2;

struct VideoEncoderChoice {
    QString label;
    AVPixelFormat pixelFormat = AV_PIX_FMT_YUV420P;
};

struct RenderClipStageStats {
    QString id;
    QString label;
    int64_t frames = 0;
    qint64 decodeMs = 0;
    qint64 textureMs = 0;
    qint64 compositeMs = 0;
};

struct RenderFrameStageStats {
    int64_t timelineFrame = -1;
    int segmentIndex = 0;
    qint64 renderMs = 0;
    qint64 decodeMs = 0;
    qint64 textureMs = 0;
    qint64 layerPlanMs = 0;
    qint64 textPrepMs = 0;
    qint64 guideOverlayMs = 0;
    qint64 gpuCompositeMs = 0;
    qint64 readbackMs = 0;
    qint64 convertMs = 0;
};

struct RenderAsyncFrameKey {
    QString path;
    int64_t frameNumber = -1;

    bool operator==(const RenderAsyncFrameKey& other) const {
        return path == other.path && frameNumber == other.frameNumber;
    }
};

size_t qHash(const RenderAsyncFrameKey& key, size_t seed = 0);

class RenderPreparedFrameQueue {
public:
    static constexpr int kCapacity = 128;

    void clear();
    bool contains(const RenderAsyncFrameKey& key) const;
    editor::FrameHandle find(const RenderAsyncFrameKey& key) const;
    void insert(const editor::FrameHandle& frame);
    int size() const;

private:
    mutable QMutex m_mutex;
    QHash<RenderAsyncFrameKey, editor::FrameHandle> m_frames;
    QQueue<RenderAsyncFrameKey> m_insertionOrder;
};

bool isHardwareEncoderLabel(const QString& codecLabel);
void recordRenderSkip(QJsonArray* skippedClips,
                      QJsonObject* skippedReasonCounts,
                      const TimelineClip& clip,
                      const QString& reason,
                      qreal timelineFrame,
                      int64_t localFrame = -1);
void accumulateClipStageStats(QHash<QString, RenderClipStageStats>* clipStageStats,
                              const TimelineClip& clip,
                              qint64 decodeMs,
                              qint64 textureMs,
                              qint64 compositeMs);
QJsonObject buildRenderStageTable(const QHash<QString, RenderClipStageStats>& clipStageStats,
                                  qint64 totalRenderStageMs,
                                  int64_t completedFrames);
void recordWorstFrame(QVector<RenderFrameStageStats>* worstFrames,
                      const RenderFrameStageStats& stats,
                      int maxEntries = 8);
QJsonObject buildWorstFrameTable(const QVector<RenderFrameStageStats>& worstFrames);

void enqueueRenderDecodeLookahead(const RenderRequest& request,
                                  int64_t timelineFrame,
                                  const QVector<TimelineClip>& orderedClips,
                                  editor::AsyncDecoder* asyncDecoder,
                                  RenderPreparedFrameQueue& preparedFrames);
void enqueueRenderMaskLookahead(const RenderRequest& request,
                                int64_t timelineFrame,
                                const QVector<TimelineClip>& orderedClips);
void prewarmRenderDecodeSegment(const RenderRequest& request,
                                int64_t segmentStartFrame,
                                int64_t segmentEndFrame,
                                int lookaheadFrames,
                                const QVector<TimelineClip>& orderedClips,
                                editor::AsyncDecoder* asyncDecoder,
                                RenderPreparedFrameQueue& preparedFrames);
void prewarmRenderMaskSegment(const RenderRequest& request,
                              int64_t segmentStartFrame,
                              int64_t segmentEndFrame,
                              const QVector<TimelineClip>& orderedClips);
editor::FrameHandle decodeRenderFrame(const QString& path,
                                      int64_t frameNumber,
                                      QHash<QString, editor::DecoderContext*>& decoders,
                                      editor::AsyncDecoder* asyncDecoder,
                                      RenderPreparedFrameQueue* preparedFrames,
                                      bool forceSoftwareDecode = false,
                                      bool preferHardwareFrames = false);
QString avErrToString(int errnum);
QRect fitRect(const QSize& source, const QSize& bounds);
QRectF fitRectF(const QSize& source, const QSize& bounds);
QRect coverRect(const QSize& source, const QSize& bounds);
QImage buildBlurredFillBackground(const QImage& source, const QSize& outputSize);
TranscriptOverlayLayout transcriptOverlayLayoutForFrame(const TimelineClip& clip,
                                                        int64_t timelineFrame,
                                                        const QVector<RenderSyncMarker>& markers,
                                                        QHash<QString, QVector<TranscriptSection>>& transcriptCache,
                                                        const TranscriptOverlayTiming& timing = {});
OverlayImage renderTranscriptOverlay(const QSize& imageSize,
                                     const RenderRequest& request,
                                     int64_t timelineFrame,
                                     const QVector<TimelineClip>& orderedClips,
                                     QHash<QString, QVector<TranscriptSection>>& transcriptCache);

const AVCodec* codecForRequest(const QString& outputFormat, QString* codecLabel);
QVector<VideoEncoderChoice> videoEncoderChoicesForRequest(const QString& outputFormat);
const AVCodec* audioCodecForRequest(const QString& outputFormat, QString* codecLabel);
AVPixelFormat pixelFormatForCodec(const AVCodec* codec, const QString& outputFormat);
void configureCodecOptions(AVCodecContext* codecCtx, const QString& outputFormat, const QString& codecLabel = QString());
void configureAudioCodecOptions(AVCodecContext* codecCtx, const QString& outputFormat);
AVSampleFormat audioSampleFormatForCodec(const AVCodec* codec);
int audioSampleRateForCodec(const AVCodec* codec);

bool isImageSequenceFormat(const QString& outputFormat);
RenderResult renderTimelineToImageSequence(const RenderRequest& request,
                                          const std::function<bool(const RenderProgress&)>& progressCallback);

struct DecodedAudioClip {
    QVector<float> samples;
    int64_t sourceStartSample = 0;
    bool fullyDecoded = false;
    bool valid = false;
};

struct AudioExportState {
    QVector<TimelineClip> clips;
    QVector<TimelineTrack> tracks;
    QVector<RenderSyncMarker> renderSyncMarkers;
    QVector<editor::speech::SampleRange> speechSampleRanges;
    editor::speech::FadeMode speechFadeMode =
        editor::speech::FadeMode::JumpCut;
    int speechFadeSamples = 0;
    qreal speechCurveStrength = 1.0;
    QHash<QString, DecodedAudioClip> cache;
    AVStream* stream = nullptr;
    AVCodecContext* codecCtx = nullptr;
    bool enabled = false;
};

DecodedAudioClip decodeClipAudio(const QString& path,
                                 int64_t sourceStartSample = 0,
                                 int64_t maxOutputFrames = -1,
                                 int audioStreamIndex = -1);
void mixAudioChunk(const QVector<TimelineClip>& clips,
                   const QVector<TimelineTrack>& tracks,
                   const QVector<RenderSyncMarker>& renderSyncMarkers,
                   const QHash<QString, DecodedAudioClip>& audioCache,
                   float* output,
                   int frames,
                   int64_t chunkStartSample,
                   qreal timelineSampleStep = 1.0,
                   const QVector<editor::speech::SampleRange>&
                       speechSampleRanges = {},
                   int speechFadeSamples = 0,
                   editor::speech::FadeMode speechFadeMode =
                       editor::speech::FadeMode::JumpCut,
                   qreal speechCurveStrength = 1.0,
                   int64_t generatedChunkStartSample = -1);
bool encodeFrame(AVCodecContext* codecCtx,
                 AVStream* stream,
                 AVFormatContext* formatCtx,
                 AVFrame* frame,
                 QString* errorMessage);
bool initializeExportAudio(const RenderRequest& request,
                           AVFormatContext* formatCtx,
                           AudioExportState* state,
                           QString* errorMessage);
bool encodeExportAudio(const QVector<ExportRangeSegment>& exportRanges,
                       const AudioExportState& state,
                       AVFormatContext* formatCtx,
                       qreal playbackSpeed,
                       int masterOutputAudioDelayMs,
                       QString* errorMessage);

QVector<TimelineClip> sortedVisualClips(const QVector<TimelineClip>& clips,
                                        const QVector<TimelineTrack>& tracks);
QVector<TimelineClip> sortedTranscriptOverlayClips(const QVector<TimelineClip>& clips,
                                                   const QVector<TimelineTrack>& tracks);

class OffscreenVulkanRendererPrivate;

struct OffscreenRenderFrame {
    QImage cpuImage;
    OffscreenVulkanFrame vulkanFrame;
    QString failureReason;

    bool hasCpuImage() const { return !cpuImage.isNull(); }
    bool hasVulkanFrame() const { return vulkanFrame.valid; }
};

struct OffscreenRenderContext {
    const RenderRequest& request;
    // Visual timeline frame used for decode, transforms, and video sampling.
    qreal timelineFrame = 0.0;
    QHash<QString, editor::DecoderContext*>& decoders;
    editor::AsyncDecoder* asyncDecoder = nullptr;
    RenderPreparedFrameQueue* preparedFrames = nullptr;
    const QVector<TimelineClip>& orderedClips;
    QHash<QString, RenderClipStageStats>* clipStageStats = nullptr;
    qint64* decodeMs = nullptr;
    qint64* textureMs = nullptr;
    qint64* compositeMs = nullptr;
    qint64* readbackMs = nullptr;
    QJsonArray* skippedClips = nullptr;
    QJsonObject* skippedReasonCounts = nullptr;
    QJsonObject* exportFaceTransformDiagnostics = nullptr;
    // Optional raw transport clock for generated effect phase. This stays
    // separate from timelineFrame so frame speed-through can move video across
    // a speech-filter gap without freezing moving synthetic patterns.
    qreal generatedEffectClockTimelineFrame = -1.0;
    bool forceSoftwareDecode = false;
    bool preferHardwareFrames = false;
    bool externalVulkanOutput = false;
    qint64* layerPlanMs = nullptr;
    qint64* textPrepMs = nullptr;
    qint64* guideOverlayMs = nullptr;
    qint64* gpuCompositeMs = nullptr;
    QString* frameFailureReason = nullptr;
    OffscreenVulkanFrame* gpuPreviewFrame = nullptr;
    QString* gpuPreviewError = nullptr;
};

// Canonical headless timeline compositor. Export owns this renderer; visible
// preview surfaces may consume its neutral OffscreenVulkanFrame output but
// never participate in composition ownership or encoder progress.
class HeadlessVulkanCompositor {
public:
    virtual ~HeadlessVulkanCompositor() = default;

    virtual bool initialize(const QSize& outputSize, QString* errorMessage) = 0;
    virtual QImage renderFrame(const OffscreenRenderContext& context)
    {
        OffscreenRenderFrame output;
        if (!renderFrameToOutput(context, &output, true)) {
            return QImage();
        }
        return output.cpuImage;
    }
    virtual bool renderFrameToOutput(const OffscreenRenderContext& context,
                                     OffscreenRenderFrame* output,
                                     bool readbackToCpuImage = false) = 0;

    QImage renderFrame(const RenderRequest& request,
                       qreal timelineFrame,
                       QHash<QString, editor::DecoderContext*>& decoders,
                       editor::AsyncDecoder* asyncDecoder,
                       RenderPreparedFrameQueue* preparedFrames,
                       const QVector<TimelineClip>& orderedClips,
                       QHash<QString, RenderClipStageStats>* clipStageStats = nullptr,
                       qint64* decodeMs = nullptr,
                       qint64* textureMs = nullptr,
                       qint64* compositeMs = nullptr,
                       qint64* readbackMs = nullptr,
                       QJsonArray* skippedClips = nullptr,
                       QJsonObject* skippedReasonCounts = nullptr)
    {
        return renderFrame(OffscreenRenderContext{request,
                                                  timelineFrame,
                                                  decoders,
                                                  asyncDecoder,
                                                  preparedFrames,
                                                  orderedClips,
                                                  clipStageStats,
                                                  decodeMs,
                                                  textureMs,
                                                  compositeMs,
                                                  readbackMs,
                                                  skippedClips,
                                                  skippedReasonCounts,
                                                  nullptr,
                                                  -1.0,
                                                  false,
                                                  false});
    }
    bool renderFrameToOutput(const RenderRequest& request,
                             qreal timelineFrame,
                             QHash<QString, editor::DecoderContext*>& decoders,
                             editor::AsyncDecoder* asyncDecoder,
                             RenderPreparedFrameQueue* preparedFrames,
                             const QVector<TimelineClip>& orderedClips,
                             OffscreenRenderFrame* output,
                             bool readbackToCpuImage = false,
                             QHash<QString, RenderClipStageStats>* clipStageStats = nullptr,
                             qint64* decodeMs = nullptr,
                             qint64* textureMs = nullptr,
                             qint64* compositeMs = nullptr,
                             qint64* readbackMs = nullptr,
                             QJsonArray* skippedClips = nullptr,
                             QJsonObject* skippedReasonCounts = nullptr,
                             QJsonObject* exportFaceTransformDiagnostics = nullptr,
                             qreal generatedEffectClockTimelineFrame = -1.0,
                             bool forceSoftwareDecode = false,
                             bool preferHardwareFrames = false,
                             bool externalVulkanOutput = true,
                             qint64* layerPlanMs = nullptr,
                             qint64* textPrepMs = nullptr,
                             qint64* guideOverlayMs = nullptr,
                             qint64* gpuCompositeMs = nullptr,
                             OffscreenVulkanFrame* gpuPreviewFrame = nullptr,
                             QString* gpuPreviewError = nullptr)
    {
        return renderFrameToOutput(OffscreenRenderContext{request,
                                                          timelineFrame,
                                                          decoders,
                                                          asyncDecoder,
                                                          preparedFrames,
                                                          orderedClips,
                                                          clipStageStats,
                                                          decodeMs,
                                                          textureMs,
                                                          compositeMs,
                                                          readbackMs,
                                                          skippedClips,
                                                          skippedReasonCounts,
                                                          exportFaceTransformDiagnostics,
                                                          generatedEffectClockTimelineFrame >= 0.0
                                                              ? generatedEffectClockTimelineFrame
                                                              : timelineFrame,
                                                          forceSoftwareDecode,
                                                          preferHardwareFrames,
                                                          externalVulkanOutput,
                                                          layerPlanMs,
                                                          textPrepMs,
                                                          guideOverlayMs,
                                                          gpuCompositeMs,
                                                          nullptr,
                                                          gpuPreviewFrame,
                                                          gpuPreviewError},
                                   output,
                                   readbackToCpuImage);
    }
    virtual bool convertLastFrameToNv12(AVFrame* frame,
                                        qint64* nv12ConvertMs = nullptr,
                                        qint64* readbackMs = nullptr) = 0;
    virtual bool beginLastFrameToNv12Readback(qint64* convertMs = nullptr,
                                              qint64* readbackMs = nullptr) {
        Q_UNUSED(convertMs)
        Q_UNUSED(readbackMs)
        return false;
    }
    virtual bool finishLastFrameToNv12Readback(AVFrame* frame,
                                               qint64* convertMs = nullptr,
                                               qint64* readbackMs = nullptr) {
        Q_UNUSED(frame)
        Q_UNUSED(convertMs)
        Q_UNUSED(readbackMs)
        return false;
    }
    virtual bool beginLastFrameToNv12CudaTransfer(qint64* convertMs = nullptr,
                                                  qint64* transferMs = nullptr) {
        Q_UNUSED(convertMs)
        Q_UNUSED(transferMs)
        return false;
    }
    virtual bool finishLastFrameToNv12CudaTransfer(AVFrame* cudaFrame,
                                                   qint64* convertMs = nullptr,
                                                   qint64* transferMs = nullptr) {
        Q_UNUSED(cudaFrame)
        Q_UNUSED(convertMs)
        Q_UNUSED(transferMs)
        return false;
    }
    virtual bool convertLastFrameToYuv420p(AVFrame* frame,
                                           qint64* convertMs = nullptr,
                                           qint64* readbackMs = nullptr) = 0;
    virtual bool beginLastFrameToYuv420pReadback(qint64* convertMs = nullptr,
                                                 qint64* readbackMs = nullptr) {
        Q_UNUSED(convertMs)
        Q_UNUSED(readbackMs)
        return false;
    }
    virtual bool finishLastFrameToYuv420pReadback(AVFrame* frame,
                                                  qint64* convertMs = nullptr,
                                                  qint64* readbackMs = nullptr) {
        Q_UNUSED(frame)
        Q_UNUSED(convertMs)
        Q_UNUSED(readbackMs)
        return false;
    }
    virtual bool copyLastFrameToBgra(AVFrame* frame,
                                     qint64* readbackMs = nullptr) = 0;
    virtual bool publishLastFrameForGpuPreview(
        OffscreenVulkanFrame* frame,
        QString* errorMessage = nullptr) {
        Q_UNUSED(frame)
        if (errorMessage) {
            *errorMessage = QStringLiteral("GPU preview handoff is unsupported.");
        }
        return false;
    }
    virtual void finishGpuPreviewPublication() {}
    virtual bool supportsCudaExternalMemoryInterop() const { return false; }
    virtual bool supportsNv12CudaTransfer() const { return false; }
    virtual QString cudaExternalMemoryStatus() const { return QStringLiteral("unsupported"); }
    virtual QString backendId() const = 0;
};

class OffscreenVulkanRenderer : public HeadlessVulkanCompositor {
public:
    using HeadlessVulkanCompositor::renderFrame;
    using HeadlessVulkanCompositor::renderFrameToOutput;

    OffscreenVulkanRenderer();
    ~OffscreenVulkanRenderer() override;

    bool initialize(const QSize& outputSize, QString* errorMessage) override;
    QImage renderFrame(const OffscreenRenderContext& context) override;
    bool renderFrameToOutput(const OffscreenRenderContext& context,
                             OffscreenRenderFrame* output,
                             bool readbackToCpuImage = false) override;
    bool convertLastFrameToNv12(AVFrame* frame,
                                qint64* nv12ConvertMs = nullptr,
                                qint64* readbackMs = nullptr) override;
    bool beginLastFrameToNv12Readback(qint64* convertMs = nullptr,
                                      qint64* readbackMs = nullptr) override;
    bool finishLastFrameToNv12Readback(AVFrame* frame,
                                       qint64* convertMs = nullptr,
                                       qint64* readbackMs = nullptr) override;
    bool beginLastFrameToNv12CudaTransfer(qint64* convertMs = nullptr,
                                          qint64* transferMs = nullptr) override;
    bool finishLastFrameToNv12CudaTransfer(AVFrame* cudaFrame,
                                           qint64* convertMs = nullptr,
                                           qint64* transferMs = nullptr) override;
    bool convertLastFrameToYuv420p(AVFrame* frame,
                                   qint64* convertMs = nullptr,
                                   qint64* readbackMs = nullptr) override;
    bool beginLastFrameToYuv420pReadback(qint64* convertMs = nullptr,
                                         qint64* readbackMs = nullptr) override;
    bool finishLastFrameToYuv420pReadback(AVFrame* frame,
                                          qint64* convertMs = nullptr,
                                          qint64* readbackMs = nullptr) override;
    bool copyLastFrameToBgra(AVFrame* frame,
                             qint64* readbackMs = nullptr) override;
    bool publishLastFrameForGpuPreview(
        OffscreenVulkanFrame* frame,
        QString* errorMessage = nullptr) override;
    void finishGpuPreviewPublication() override;
    bool lastRenderedVulkanFrame(OffscreenVulkanFrame* frame,
                                 QString* errorMessage = nullptr) const;
    VulkanTitleMeshCacheStats titleMeshCacheStats() const;
    bool supportsCudaExternalMemoryInterop() const override;
    bool supportsNv12CudaTransfer() const override;
    QString cudaExternalMemoryStatus() const override;
    QString backendId() const override;

private:
    std::unique_ptr<OffscreenVulkanRendererPrivate> d;
};

RenderResult renderTimelineToImageSequenceAndVideo(const RenderRequest& request,
                                                  const std::function<bool(const RenderProgress&)>& progressCallback);

} // namespace render_detail
