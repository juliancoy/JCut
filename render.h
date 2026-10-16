#pragma once

#include "background_fill_effect_fwd.h"
#include "core/offscreen_vulkan_frame.h"
#include "editor_playback_types.h"
#include "editor_timeline_types.h"
#include "playback_timing_context.h"
#include "timeline_fps.h"

#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QColor>
#include <QSize>
#include <QString>
#include <QVector>

#include "master_output_audio_delay.h"
#include "output_subtitle_timing.h"

#include <functional>
#include <atomic>
#include <memory>

struct RenderProgress {
    int64_t framesCompleted = 0;
    int64_t totalFrames = 0;
    int segmentIndex = 0;
    int segmentCount = 0;
    int64_t timelineFrame = 0;
    int64_t segmentStartFrame = 0;
    int64_t segmentEndFrame = 0;
    bool usingGpu = false;
    bool usingHardwareEncode = false;
    QString activity;
    QString encoderLabel;
    QString exportPipeline;
    QString gpuTransferLabel;
    QString encoderPixelFormat;
    QString encoderSoftwarePixelFormat;
    QString cudaExternalMemoryStatus;
    QString exportPathFallbackReason;
    bool cudaExternalTransfer = false;
    bool cudaExternalMemorySupported = false;
    bool encoderHardwareFrames = false;
    qint64 elapsedMs = 0;
    qint64 estimatedRemainingMs = -1;
    qint64 renderStageMs = 0;
    qint64 renderDecodeStageMs = 0;
    qint64 renderTextureStageMs = 0;
    qint64 renderCompositeStageMs = 0;
    qint64 renderNv12StageMs = 0;
    qint64 gpuReadbackMs = 0;
    qint64 overlayStageMs = 0;
    qint64 convertStageMs = 0;
    qint64 encodeStageMs = 0;
    qint64 audioStageMs = 0;
    qint64 audioSetupMs = 0;
    qint64 maxFrameRenderStageMs = 0;
    qint64 maxFrameDecodeStageMs = 0;
    qint64 maxFrameTextureStageMs = 0;
    qint64 maxFrameReadbackStageMs = 0;
    qint64 maxFrameConvertStageMs = 0;
    QImage previewFrame;
    render_detail::OffscreenVulkanFrame gpuPreviewFrame;
    bool releaseGpuPreview = false;
    QJsonArray skippedClips;
    QJsonObject skippedClipReasonCounts;
    QJsonObject renderStageTable;
    QJsonObject worstFrameTable;
    QJsonObject exportFaceTransformDiagnostics;
    int incrementalChunksCompleted = 0;
    int incrementalChunksTotal = 0;
    int64_t incrementalFramesReused = 0;
    QString incrementalCachePath;
};

struct RenderRequest {
    QString outputPath;
    QString outputFormat;
    QString imageSequenceFormat;  // "png", "jpeg", "webp", or empty for none
    QSize outputSize;
    double outputFps = static_cast<double>(kTimelineFps);
    double playbackSpeed = 1.0;
    bool useProxyMedia = false;
    bool bypassGrading = false;
    bool correctionsEnabled = true;
    bool createVideoFromImageSequence = false;
    bool disableParallelImageWrite = false;  // For debugging image write issues
    bool gpuExportPreviewEnabled = false;
    std::shared_ptr<std::atomic_bool> gpuExportPreviewReady;
    bool incrementalExport = false;
    int incrementalChunkFrames = 900;
    int masterOutputAudioDelayMs = jcut::audio::kDefaultMasterOutputAudioDelayMs;
    int masterOutputSubtitleOffsetMs =
        jcut::subtitle::kDefaultMasterOutputOffsetMs;
    bool instagramSafeAreaGuides = false;
    bool alignmentGridGuides = false;
    bool losslessIntermediateAudio = false;
    bool suppressCompletionDialog = false;
    bool showCurrentSpeakerName = false;
    bool showCurrentSpeakerOrganization = false;
    qreal currentSpeakerNameTextScale = 1.0;
    qreal currentSpeakerOrganizationTextScale = 1.0;
    qreal currentSpeakerNameVerticalPosition = 0.86;
    qreal currentSpeakerOrganizationVerticalPosition = 0.93;
    QColor currentSpeakerNameColor = QColor(QStringLiteral("#f4f8fc"));
    QColor currentSpeakerOrganizationColor = QColor(QStringLiteral("#b9d0e5"));
    QColor currentSpeakerBackgroundColor = QColor(8, 13, 20, 190);
    QColor currentSpeakerBorderColor = QColor(225, 236, 247, 120);
    qreal currentSpeakerBackgroundCornerRadius = 14.0;
    qreal currentSpeakerBorderWidth = 1.0;
    bool currentSpeakerShadowEnabled = true;
    QColor currentSpeakerShadowColor = QColor(0, 0, 0, 190);
    int transcriptPrependMs = 150;
    int transcriptPostpendMs = 70;
    int transcriptOffsetMs = 0;
    bool speechFilterApplied = false;
    QVector<TimelineClip> clips;
    QVector<TimelineTrack> tracks;
    QVector<RenderSyncMarker> renderSyncMarkers;
    QVector<ExportRangeSegment> exportRanges;
    PlaybackTimingContext playbackTiming;
    int64_t exportStartFrame = 0;
    int64_t exportEndFrame = 0;
};

struct RenderResult {
    bool success = false;
    bool cancelled = false;
    bool usedGpu = false;
    bool usedHardwareEncode = false;
    QString encoderLabel;
    QString exportPipeline;
    QString gpuTransferLabel;
    QString encoderPixelFormat;
    QString encoderSoftwarePixelFormat;
    QString cudaExternalMemoryStatus;
    QString exportPathFallbackReason;
    bool cudaExternalTransfer = false;
    bool cudaExternalMemorySupported = false;
    bool encoderHardwareFrames = false;
    QString namedOutputDir;  // Optional directory for image-sequence intermediate frames.
    int64_t framesRendered = 0;
    qint64 elapsedMs = 0;
    qint64 renderStageMs = 0;
    qint64 renderDecodeStageMs = 0;
    qint64 renderTextureStageMs = 0;
    qint64 renderCompositeStageMs = 0;
    qint64 renderNv12StageMs = 0;
    qint64 gpuReadbackMs = 0;
    qint64 overlayStageMs = 0;
    qint64 convertStageMs = 0;
    qint64 encodeStageMs = 0;
    qint64 audioStageMs = 0;
    qint64 audioSetupMs = 0;
    qint64 maxFrameRenderStageMs = 0;
    qint64 maxFrameDecodeStageMs = 0;
    qint64 maxFrameTextureStageMs = 0;
    qint64 maxFrameReadbackStageMs = 0;
    qint64 maxFrameConvertStageMs = 0;
    QString requestedRenderBackend;
    QString effectiveRenderBackend;
    QString message;
    QJsonArray skippedClips;
    QJsonObject skippedClipReasonCounts;
    QJsonObject renderStageTable;
    QJsonObject worstFrameTable;
    QJsonObject exportFaceTransformDiagnostics;
    int incrementalChunksCompleted = 0;
    int incrementalChunksTotal = 0;
    int64_t incrementalFramesReused = 0;
    QString incrementalCachePath;
};

RenderResult renderTimelineToFile(const RenderRequest& request,
                                  const std::function<bool(const RenderProgress&)>& progressCallback = {});

QString incrementalRenderCacheRootForOutputPath(const QString& outputPath);
