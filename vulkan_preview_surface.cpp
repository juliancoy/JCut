#include "vulkan_preview_surface.h"
#include "background_fill_effect.h"
#include "editor_shared_render_sync.h"
#include "facedetections_artifact_utils.h"
#include "facedetections_runtime.h"
#include "facedetections_time_mapping.h"

#include "async_decoder.h"
#include "audio_preview_support.h"
#include "debug_controls.h"
#include "direct_vulkan_preview_interaction.h"
#include "direct_vulkan_preview_presenter.h"
#include "frame_handle.h"
#include "media_pipeline_shared.h"
#include "editor_shared.h"
#include "editor_shared_effects.h"
#include "editor_shared_timing.h"
#include "offscreen_vulkan_renderer_helpers.h"
#include "playback_frame_pipeline.h"
#include "preview_frame_selection.h"
#include "preview_view_transform.h"
#include "render_vulkan_shared.h"
#include "timeline_cache.h"
#include "titles.h"
#include "transcript_engine.h"

#include <QFileInfo>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>
#include <utility>
#include <QDateTime>

using editor::FrameHandle;

namespace {
constexpr size_t kVulkanPreviewCpuCacheBytes = 192ull * 1024ull * 1024ull;
constexpr size_t kVulkanPreviewGpuCacheBytes = 512ull * 1024ull * 1024ull;
constexpr int kDefaultVulkanPreviewSourceLookaheadFrames = 2;
constexpr int kDefaultVulkanPreviewProxyLookaheadFrames = 8;
// Gray8 mattes use one quarter of the former RGBA cache and upload footprint.
// Preserve that memory budget as useful decode lead so mask followers are ready
// before the transport reaches their exact presented frame.
constexpr int kMaximumMaskLookaheadFrames = 16;
constexpr int kPreviewExactMaskDecodeWaitMs = 8;

bool gradingPreviewEnabledForTrack(const TimelineClip& clip,
                                   const QVector<TimelineTrack>& tracks)
{
    if (clip.trackIndex >= 0 && clip.trackIndex < tracks.size()) {
        return tracks.at(clip.trackIndex).gradingPreviewEnabled;
    }
    // Compatibility for malformed/legacy timelines without an owning track.
    return clip.gradingPreviewEnabled;
}

QString cacheRegistrationKeyForClip(const TimelineClip& clip)
{
    const QString decodePath = interactivePreviewMediaPathForClip(clip);
    return QStringLiteral("%1|%2|%3|%4|%5|%6|%7|%8|%9")
        .arg(decodePath)
        .arg(clip.filePath)
        .arg(static_cast<int>(clip.sourceKind))
        .arg(clip.startFrame)
        .arg(clip.durationFrames)
        .arg(clip.sourceInFrame)
        .arg(clip.sourceDurationFrames)
        .arg(QString::number(clip.playbackRate, 'f', 6))
        .arg(QString::number(clip.sourceFps, 'f', 6));
}

TimelineClip directVulkanDecodeClip(const TimelineClip& clip, bool useProxyMedia)
{
    TimelineClip directClip = clip;
    if (!useProxyMedia) {
        directClip.useProxy = false;
        directClip.proxyPath.clear();
    }
    return directClip;
}

bool directVulkanPreviewSupportsClip(const TimelineClip& clip)
{
    if (clip.clipRole == ClipRole::TranscriptSubtitle) {
        return false;
    }
    if (clip.mediaType == ClipMediaType::Title &&
        !clip.transcriptOverlay.enabled) {
        return true;
    }
    return !clip.filePath.isEmpty() &&
           clip.sourceKind != MediaSourceKind::ImageSequence &&
           (clip.mediaType == ClipMediaType::Video || clip.mediaType == ClipMediaType::Image);
}

bool directVulkanPreviewUsesDecodedSource(const TimelineClip& clip)
{
    return directVulkanPreviewSupportsClip(clip) &&
           clip.mediaType != ClipMediaType::Title;
}

bool visualClipActiveAtSample(const TimelineClip& clip,
                              const QVector<TimelineTrack>& tracks,
                              int64_t samplePosition,
                              qreal framePosition,
                              bool bypassGrading)
{
    const int64_t clipStartSample = clipTimelineStartSamples(clip);
    const int64_t clipEndSample = clipTimelineEndSamples(clip);
    return clipVisualPlaybackEnabled(clip, tracks) &&
           samplePosition >= clipStartSample &&
           samplePosition < clipEndSample &&
           editor::clipIsActiveAtTimelineFrame(clip, tracks, framePosition, bypassGrading);
}

TimelineClip::GradingKeyframe maskGradeForClip(const TimelineClip& clip)
{
    TimelineClip::GradingKeyframe grade;
    grade.brightness = clip.maskGradeBrightness;
    grade.contrast = clip.maskGradeContrast;
    grade.saturation = clip.maskGradeSaturation;
    grade.curvePointsR = clip.maskGradeCurvePointsR;
    grade.curvePointsG = clip.maskGradeCurvePointsG;
    grade.curvePointsB = clip.maskGradeCurvePointsB;
    grade.curvePointsLuma = clip.maskGradeCurvePointsLuma;
    grade.curveSmoothingEnabled = clip.maskGradeCurveSmoothingEnabled;
    return grade;
}

QVector<TimelineClip> directVulkanPlaybackClips(const QVector<TimelineClip>& clips,
                                                const QVector<TimelineTrack>& tracks,
                                                bool useProxyMedia,
                                                const ClipParentChildIndex* relationships)
{
    QVector<TimelineClip> playbackClips;
    playbackClips.reserve(clips.size());
    for (const TimelineClip& clip : clips) {
        if (clip.clipRole == ClipRole::MaskMatte ||
            !clipContributesVisualMedia(clip, clips, tracks, relationships) ||
            !directVulkanPreviewUsesDecodedSource(clip)) {
            continue;
        }
        playbackClips.push_back(directVulkanDecodeClip(clip, useProxyMedia));
    }
    return playbackClips;
}

VulkanPreviewClipFrameStatus maskChildStatusFromParentMediaAndTiming(
    const VulkanPreviewClipFrameStatus& parent)
{
    VulkanPreviewClipFrameStatus child;
    static_cast<render_detail::VulkanRenderLayerPacket&>(child) =
        static_cast<const render_detail::VulkanRenderLayerPacket&>(parent);
    child.decodePath = parent.decodePath;
    child.frameSelection = parent.frameSelection;
    child.requestedSourceFrame = parent.requestedSourceFrame;
    child.presentedSourceFrame = parent.presentedSourceFrame;
    child.active = parent.active;
    child.exact = parent.exact;
    child.hasFrame = parent.hasFrame;
    child.hardwareFrame = parent.hardwareFrame;
    child.gpuTexture = parent.gpuTexture;
    child.cpuImage = parent.cpuImage;
    child.exactFrameAvailable = parent.exactFrameAvailable;
    child.selectedFrameAvailable = parent.selectedFrameAvailable;
    child.staleFrameRejected = parent.staleFrameRejected;
    child.upToDate = parent.upToDate;
    child.currentFrameFailure = parent.currentFrameFailure;
    child.visualTimelineFramePosition = parent.visualTimelineFramePosition;
    child.frameCrossfadeActive = parent.frameCrossfadeActive;
    child.frameCrossfadeTimelineFrame = parent.frameCrossfadeTimelineFrame;
    child.frameCrossfadeRequestedSourceFrame =
        parent.frameCrossfadeRequestedSourceFrame;
    child.frameCrossfadePresentedSourceFrame =
        parent.frameCrossfadePresentedSourceFrame;
    child.frameCrossfadeOpacity = parent.frameCrossfadeOpacity;
    child.frameCrossfadeFrameSize = parent.frameCrossfadeFrameSize;
    child.frameCrossfadeFrame = parent.frameCrossfadeFrame;
    child.externalVulkanFrame = parent.externalVulkanFrame;
    child.sampledFramePregraded = parent.sampledFramePregraded;
    if (parent.sampledFramePregraded) {
        child.drawSuppressed = true;
        child.missingReason = QStringLiteral("media_owner_frame_is_pregraded");
    }
    child.sampledFrameNeedsYFlip = parent.sampledFrameNeedsYFlip;
    child.externalPhysicalDevice = parent.externalPhysicalDevice;
    child.externalDevice = parent.externalDevice;
    child.externalQueue = parent.externalQueue;
    child.externalQueueFamilyIndex = parent.externalQueueFamilyIndex;
    child.externalImage = parent.externalImage;
    child.externalImageView = parent.externalImageView;
    child.externalImageMemory = parent.externalImageMemory;
    child.externalImageLayout = parent.externalImageLayout;
    child.externalImageFormat = parent.externalImageFormat;
    child.externalReadySemaphoreFd = parent.externalReadySemaphoreFd;
    return child;
}

} // namespace

VulkanPreviewSurface::VulkanPreviewSurface(QWidget* parent)
{
    m_pipelineOwner = std::make_unique<QObject>();
    m_playbackTuning.visibleBacklogLimit = editor::debugMaxVisibleBacklog();
    m_playbackTuning.sourceLookaheadFrames = kDefaultVulkanPreviewSourceLookaheadFrames;
    m_playbackTuning.proxyLookaheadFrames = kDefaultVulkanPreviewProxyLookaheadFrames;
    m_playbackTuning.prefetchMaxQueueDepth = editor::debugPrefetchMaxQueueDepth();
    m_playbackTuning.prefetchMaxInflight = editor::debugPrefetchMaxInflight();
    m_playbackTuning.prefetchMaxPerTick = editor::debugPrefetchMaxPerTick();
    m_playbackTuning.visibleQueueReserve = editor::debugVisibleQueueReserve();
    m_playbackTuning.playbackWindowAhead = editor::debugPlaybackWindowAhead();
    m_configuredPlaybackTuning = m_playbackTuning;
    m_previousDecodePreference = editor::debugDecodePreference();
    if (m_previousDecodePreference == editor::DecodePreference::Hardware) {
        editor::setDebugDecodePreference(editor::DecodePreference::HardwareZeroCopy);
        m_forcedPreviewDecodePreference = true;
    }
    m_presenter = std::make_unique<DirectVulkanPreviewPresenter>(&m_interaction, parent);
    if (!m_presenter->isActive()) {
        m_failureReason = m_presenter->failureReason();
    }
    if (m_presenter) {
        m_presenter->setInteractionCallbacks(
            [this](const QString& clipId) {
                if (selectionRequested) {
                    selectionRequested(clipId);
                }
            },
            [this](const QString& clipId, qreal x, qreal y, bool finalize) {
                if (moveRequested) {
                    moveRequested(clipId, x, y, finalize);
                }
            },
            [this](const QString& clipId,
                   qreal x,
                   qreal y,
                   qreal scaleX,
                   qreal scaleY,
                   bool finalize) {
                if (transformRequested) {
                    transformRequested(clipId, x, y, scaleX, scaleY, finalize);
                }
            },
            [this](int64_t samplePosition) {
                if (playbackSampleRequested) {
                    playbackSampleRequested(samplePosition);
                }
            },
            [this](const QString& clipId, qreal xNorm, qreal yNorm) {
                if (correctionPointRequested) {
                    correctionPointRequested(clipId, xNorm, yNorm);
                }
            },
            [this](const QString& clipId,
                   int64_t sourceFrame,
                   int64_t sourcePresentationTimestamp,
                   qreal xNorm,
                   qreal yNorm) {
                if (maskFuzzyRemovePointRequested) {
                    maskFuzzyRemovePointRequested(
                        clipId, sourceFrame, sourcePresentationTimestamp, xNorm, yNorm);
                }
            },
            [this](const QString& clipId, qreal xNorm, qreal yNorm) {
                if (speakerPointRequested) {
                    speakerPointRequested(clipId, xNorm, yNorm);
                }
            },
            [this](const QString& clipId, qreal xNorm, qreal yNorm, qreal side) {
                if (speakerBoxRequested) {
                    speakerBoxRequested(clipId, xNorm, yNorm, side);
                }
            },
            [this](const QString& clipId,
                   int trackId,
                   const QString& streamId,
                   int64_t sourceFrame,
                   qreal xNorm,
                   qreal yNorm,
                   qreal side) {
                if (faceStreamBoxRequested) {
                    faceStreamBoxRequested(clipId, trackId, streamId, sourceFrame, xNorm, yNorm, side);
                }
            },
            [this](const QString& clipId,
                   int trackId,
                   const QString& streamId,
                   int64_t sourceFrame,
                   qreal xNorm,
                   qreal yNorm,
                   qreal side) {
                if (faceStreamBoxFocusClearRequested) {
                    faceStreamBoxFocusClearRequested(clipId, trackId, streamId, sourceFrame, xNorm, yNorm, side);
                }
            },
            [this](const QString& message) {
                if (faceStreamBoxClickStatus) {
                    faceStreamBoxClickStatus(message);
                }
            },
            [this](const QString& clipId) {
                if (createKeyframeRequested) {
                    createKeyframeRequested(clipId);
                }
            },
            [this](const QString& clipId, const QSize& size) {
                if (resizeOutputToMediaRequested) {
                    resizeOutputToMediaRequested(clipId, size);
                }
            });
    }
}

VulkanPreviewSurface::~VulkanPreviewSurface()
{
    if (m_cache) {
        m_cache->stopPrefetching();
    }
    if (m_decoder) {
        m_decoder->shutdown();
    }
    if (m_forcedPreviewDecodePreference) {
        editor::setDebugDecodePreference(m_previousDecodePreference);
    }
}

bool VulkanPreviewSurface::isNativeActive() const
{
    return m_presenter && m_presenter->isActive();
}

bool VulkanPreviewSurface::isNativePresentationActive() const
{
    return m_presenter && m_presenter->widget() != nullptr;
}

QWidget* VulkanPreviewSurface::asWidget()
{
    return m_presenter ? m_presenter->widget() : nullptr;
}

const QWidget* VulkanPreviewSurface::asWidget() const
{
    return m_presenter ? m_presenter->widget() : nullptr;
}

void VulkanPreviewSurface::requestNativeUpdate()
{
    if (m_bulkUpdating || !m_presenter) {
        return;
    }
    if (m_interaction.playing) {
        m_presenter->requestFrameUpdate();
    } else {
        m_presenter->requestUpdate();
    }
}

void VulkanPreviewSurface::updateNativeTitle()
{
    if (m_presenter) {
        m_presenter->updateTitle();
    }
}

void VulkanPreviewSurface::setPlaybackState(bool playing)
{
    m_interaction.playing = playing;
    if (!playing) {
        m_playbackSmoothnessSamples.clear();
        m_adaptivePlaybackBoostLevel = 0;
        m_lastAdaptivePlaybackTuningAdjustMs = 0;
        m_adaptivePlaybackChurnLimited = false;
        m_lastVisibleDecodeRequestAtMs = 0;
        m_lastVisibleDecodeRequestSample = -1;
        applyAdaptivePlaybackTuning();
    }
    if (m_cache) {
        m_cache->setPlaybackState(editor::TimelineCache::PlaybackState::Stopped);
    }
    if (m_playbackPipeline) {
        m_playbackPipeline->setPlaybackActive(playing);
        m_playbackPipeline->setPlayheadSample(
            m_interaction.currentSample >= 0
                ? m_interaction.currentSample
                : frameToSamples(m_interaction.currentFrame));
    }
    requestFramesForCurrentPosition();
    requestNativeUpdate();
}

void VulkanPreviewSurface::setPlaybackSpeed(qreal speed)
{
    m_playbackSpeed = qBound<qreal>(0.1, speed, 4.0);
    applyAdaptivePlaybackTuning();
    if (m_cache) {
        m_cache->setPlaybackSpeed(m_playbackSpeed);
    }
    if (m_playbackPipeline) {
        m_playbackPipeline->setPlaybackSpeed(m_playbackSpeed);
    }
}

void VulkanPreviewSurface::setCurrentFrame(int64_t frame)
{
    const int64_t boundedFrame = std::max<int64_t>(0, frame);
    if (m_interaction.currentFrame == boundedFrame &&
        qFuzzyCompare(m_interaction.currentFramePosition + 1.0,
                      static_cast<qreal>(boundedFrame) + 1.0)) {
        return;
    }
    m_interaction.currentFrame = boundedFrame;
    m_interaction.currentFramePosition = static_cast<qreal>(m_interaction.currentFrame);
    if (m_cache) {
        m_cache->setPlayheadFrame(m_interaction.currentFrame);
    }
    if (m_playbackPipeline) {
        m_playbackPipeline->setPlayheadSample(frameToSamples(m_interaction.currentFrame));
    }
    requestFramesForCurrentPosition();
    updateNativeTitle();
    requestNativeUpdate();
}

void VulkanPreviewSurface::setCurrentPlaybackSample(int64_t samplePosition)
{
    auto recordMax = [](qint64 value, qint64* target) {
        if (target && value > *target) {
            *target = value;
        }
    };
    const int64_t boundedSample = std::max<int64_t>(0, samplePosition);
    if (m_interaction.currentSample == boundedSample) {
        return;
    }
    m_lastPlaybackActiveSetCheckMs = 0;
    m_lastPlaybackFrameRequestMs = 0;
    auto activeVisualClipIdsAtSample = [this](int64_t sample) {
        QSet<QString> ids;
        const qreal framePosition = samplesToFramePosition(sample);
        for (const TimelineClip& clip : m_interaction.clips) {
            if (!directVulkanPreviewUsesDecodedSource(clip)) {
                continue;
            }
            if (visualClipActiveAtSample(clip,
                                         m_interaction.tracks,
                                         sample,
                                         framePosition,
                                         m_bypassGrading)) {
                ids.insert(clip.id);
            }
        }
        return ids;
    };
    const int64_t previousSample = m_interaction.currentSample;
    if (m_interaction.playing && previousSample >= 0 && !m_lastPresentedFrameByClip.isEmpty()) {
        QElapsedTimer activeSetTimer;
        activeSetTimer.start();
        const int64_t sampleDelta = qAbs(boundedSample - previousSample);
        const bool largeJump =
            sampleDelta > frameToSamples(editor::kPreviewMaxHeldPresentationFrameDelta);
        const bool activeVisualSetChanged =
            activeVisualClipIdsAtSample(previousSample) != activeVisualClipIdsAtSample(boundedSample);
        m_lastPlaybackActiveSetCheckMs = activeSetTimer.elapsed();
        recordMax(m_lastPlaybackActiveSetCheckMs, &m_maxPlaybackActiveSetCheckMs);
        if (largeJump || activeVisualSetChanged) {
            m_lastPresentedFrameByClip.clear();
        }
    }
    m_interaction.currentSample = boundedSample;
    m_interaction.currentFramePosition = samplesToFramePosition(m_interaction.currentSample);
    m_interaction.currentFrame = qMax<int64_t>(
        0, static_cast<int64_t>(std::floor(m_interaction.currentFramePosition)));
    syncAudioPreviewPanToPlayhead(&m_interaction);
    if (m_cache) {
        m_cache->setPlayheadFrame(m_interaction.currentFrame);
    }
    if (m_playbackPipeline) {
        m_playbackPipeline->setPlayheadSample(m_interaction.currentSample);
    }
    {
        QElapsedTimer frameRequestTimer;
        frameRequestTimer.start();
        requestFramesForCurrentPosition();
        m_lastPlaybackFrameRequestMs = frameRequestTimer.elapsed();
        recordMax(m_lastPlaybackFrameRequestMs, &m_maxPlaybackFrameRequestMs);
    }
    // requestFramesForCurrentPosition() queues canonical frame-status
    // publication. That publication owns the presentation request so the
    // renderer never races ahead with the previous sample's layer packet.
}

void VulkanPreviewSurface::setClipCount(int count)
{
    m_interaction.clipCount = std::max(0, count);
    updateNativeTitle();
    requestNativeUpdate();
}

void VulkanPreviewSurface::setSelectedClipId(const QString& clipId)
{
    m_interaction.selectedClipId = clipId;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setTimelineClips(const QVector<TimelineClip>& clips)
{
    m_interaction.clips = clipsInCompositingOrder(clips);
    ++m_timelineClipRevision;
    m_clipParentChildRelationships.rebuild(m_interaction.clips, m_timelineClipRevision);
    m_interaction.clipCount = clips.size();
    if (m_interaction.ui.dragMode == PreviewDragMode::None &&
        (m_interaction.transient.transformOverrideActive ||
         m_interaction.transient.transcriptOverrideActive)) {
        jcut::direct_vulkan_preview::clearVulkanDragOverrides(&m_interaction);
    }
    m_lastPresentedFrameByClip.clear();
    m_maskPrefetchWindowKeys.clear();
    warmClipsSpeakerFramingContinuityRuntime(m_interaction.clips);
    if (m_playbackPipeline) {
        m_playbackPipeline->setTimelineClips(
            directVulkanPlaybackClips(m_interaction.clips, m_interaction.tracks, m_useProxyMedia,
                                      &m_clipParentChildRelationships));
    }
    registerVisibleClips();
    updateNativeTitle();
    requestFramesForCurrentPosition();
    requestNativeUpdate();
}

void VulkanPreviewSurface::setTimelineTracks(const QVector<TimelineTrack>& tracks)
{
    m_interaction.tracks = tracks;
    if (m_playbackPipeline) {
        m_playbackPipeline->setTimelineClips(
            directVulkanPlaybackClips(m_interaction.clips, m_interaction.tracks, m_useProxyMedia,
                                      &m_clipParentChildRelationships));
    }
    registerVisibleClips();
    requestFramesForCurrentPosition();
    requestNativeUpdate();
}

void VulkanPreviewSurface::setRenderSyncMarkers(const QVector<RenderSyncMarker>& markers)
{
    m_interaction.renderSyncMarkers = markers;
    if (m_cache) {
        m_cache->setRenderSyncMarkers(markers);
    }
    if (m_playbackPipeline) {
        m_playbackPipeline->setRenderSyncMarkers(markers);
    }
    requestFramesForCurrentPosition();
    requestNativeUpdate();
}

void VulkanPreviewSurface::setExportRanges(const QVector<ExportRangeSegment>& ranges)
{
    m_interaction.exportRanges = ranges;
    if (m_cache) {
        m_cache->setExportRanges(ranges);
    }
}

void VulkanPreviewSurface::setPlaybackTimingContext(const PlaybackTimingContext& timing)
{
    m_interaction.playbackTiming = timing;
    requestFramesForCurrentPosition();
    requestNativeUpdate();
}

void VulkanPreviewSurface::setUseProxyMedia(bool useProxyMedia)
{
    if (m_useProxyMedia == useProxyMedia) {
        return;
    }
    m_useProxyMedia = useProxyMedia;
    m_lastPresentedFrameByClip.clear();
    if (m_cache) {
        m_cache->setLookaheadFrames(effectivePlaybackLookaheadFrames());
        for (const QString& clipId : std::as_const(m_registeredClips)) {
            m_cache->unregisterClip(clipId);
        }
        m_registeredClips.clear();
        m_registeredClipRegistrationKeys.clear();
    }
    if (m_playbackPipeline) {
        m_playbackPipeline->setTimelineClips(
            directVulkanPlaybackClips(m_interaction.clips, m_interaction.tracks, m_useProxyMedia,
                                      &m_clipParentChildRelationships));
    }
    registerVisibleClips();
    requestFramesForCurrentPosition();
    requestNativeUpdate();
}

void VulkanPreviewSurface::setPlaybackTuning(const PlaybackTuning& tuning)
{
    PlaybackTuning normalized;
    normalized.visibleBacklogLimit = qBound(1, tuning.visibleBacklogLimit, 16);
    normalized.sourceLookaheadFrames = qBound(1, tuning.sourceLookaheadFrames, 32);
    normalized.proxyLookaheadFrames = qBound(1, tuning.proxyLookaheadFrames, 64);
    normalized.prefetchMaxQueueDepth = qBound(1, tuning.prefetchMaxQueueDepth, 32);
    normalized.prefetchMaxInflight = qBound(1, tuning.prefetchMaxInflight, 16);
    normalized.prefetchMaxPerTick = qBound(1, tuning.prefetchMaxPerTick, 16);
    normalized.visibleQueueReserve = qBound(0, tuning.visibleQueueReserve, 64);
    normalized.playbackWindowAhead = qBound(1, tuning.playbackWindowAhead, 24);
    normalized.maxVisibleDecodeFps = qBound(1, tuning.maxVisibleDecodeFps, 120);
    normalized.decodeAutotuneEnabled = tuning.decodeAutotuneEnabled;
    normalized.decodeAutotuneChurnObsoleteRatePermille =
        qBound(0, tuning.decodeAutotuneChurnObsoleteRatePermille, 1000);
    normalized.decodeAutotuneMaxBoostLevel = qBound(0, tuning.decodeAutotuneMaxBoostLevel, 8);
    normalized.decodeAutotuneMinAdjustIntervalMs =
        qBound(100, tuning.decodeAutotuneMinAdjustIntervalMs, 30000);
    normalized.decodeAutotuneWindowMs = qBound(500, tuning.decodeAutotuneWindowMs, 60000);
    normalized.decodeAutotuneMinSamples = qBound(1, tuning.decodeAutotuneMinSamples, 600);
    normalized.decodeAutotuneStarvedLateRatePermille =
        qBound(0, tuning.decodeAutotuneStarvedLateRatePermille, 1000);
    normalized.decodeAutotuneStarvedExactHitRatePermille =
        qBound(0, tuning.decodeAutotuneStarvedExactHitRatePermille, 1000);
    normalized.decodeAutotuneStarvedAvgFrameLag =
        qBound(1, tuning.decodeAutotuneStarvedAvgFrameLag, 120);
    normalized.decodeAutotuneRecoveredLateRatePermille =
        qBound(0, tuning.decodeAutotuneRecoveredLateRatePermille, 1000);
    normalized.decodeAutotuneRecoveredExactHitRatePermille =
        qBound(0, tuning.decodeAutotuneRecoveredExactHitRatePermille, 1000);
    normalized.decodeAutotuneRecoveredAvgFrameLag =
        qBound(1, tuning.decodeAutotuneRecoveredAvgFrameLag, 120);
    normalized.decodeAutotuneMaxVisibleBacklogLimit =
        qBound(1, tuning.decodeAutotuneMaxVisibleBacklogLimit, 16);
    normalized.decodeAutotuneMaxSourceLookaheadFrames =
        qBound(1, tuning.decodeAutotuneMaxSourceLookaheadFrames, 32);
    normalized.decodeAutotuneMaxProxyLookaheadFrames =
        qBound(1, tuning.decodeAutotuneMaxProxyLookaheadFrames, 64);
    normalized.decodeAutotuneMaxVisibleBacklogLimit =
        qMax(normalized.visibleBacklogLimit,
             normalized.decodeAutotuneMaxVisibleBacklogLimit);
    normalized.decodeAutotuneMaxSourceLookaheadFrames =
        qMax(normalized.sourceLookaheadFrames,
             normalized.decodeAutotuneMaxSourceLookaheadFrames);
    normalized.decodeAutotuneMaxProxyLookaheadFrames =
        qMax(normalized.proxyLookaheadFrames,
             normalized.decodeAutotuneMaxProxyLookaheadFrames);
    normalized.decodeAutotuneVisibleBacklogStep =
        qBound(1, tuning.decodeAutotuneVisibleBacklogStep, 8);
    normalized.decodeAutotuneLookaheadStep =
        qBound(1, tuning.decodeAutotuneLookaheadStep, 16);
    normalized.decodeAutotuneMaxPrefetchMaxQueueDepth =
        qBound(1, tuning.decodeAutotuneMaxPrefetchMaxQueueDepth, 32);
    normalized.decodeAutotuneMaxPrefetchMaxInflight =
        qBound(1, tuning.decodeAutotuneMaxPrefetchMaxInflight, 16);
    normalized.decodeAutotuneMaxPrefetchMaxPerTick =
        qBound(1, tuning.decodeAutotuneMaxPrefetchMaxPerTick, 16);
    normalized.decodeAutotuneMaxVisibleQueueReserve =
        qBound(0, tuning.decodeAutotuneMaxVisibleQueueReserve, 64);
    normalized.decodeAutotuneMaxPlaybackWindowAhead =
        qBound(1, tuning.decodeAutotuneMaxPlaybackWindowAhead, 24);
    normalized.decodeAutotuneMaxPrefetchMaxQueueDepth =
        qMax(normalized.prefetchMaxQueueDepth,
             normalized.decodeAutotuneMaxPrefetchMaxQueueDepth);
    normalized.decodeAutotuneMaxPrefetchMaxInflight =
        qMax(normalized.prefetchMaxInflight,
             normalized.decodeAutotuneMaxPrefetchMaxInflight);
    normalized.decodeAutotuneMaxPrefetchMaxPerTick =
        qMax(normalized.prefetchMaxPerTick,
             normalized.decodeAutotuneMaxPrefetchMaxPerTick);
    normalized.decodeAutotuneMaxVisibleQueueReserve =
        qMax(normalized.visibleQueueReserve,
             normalized.decodeAutotuneMaxVisibleQueueReserve);
    normalized.decodeAutotuneMaxPlaybackWindowAhead =
        qMax(normalized.playbackWindowAhead,
             normalized.decodeAutotuneMaxPlaybackWindowAhead);
    normalized.decodeAutotunePrefetchQueueDepthStep =
        qBound(1, tuning.decodeAutotunePrefetchQueueDepthStep, 16);
    normalized.decodeAutotunePrefetchConcurrencyStep =
        qBound(1, tuning.decodeAutotunePrefetchConcurrencyStep, 8);
    normalized.decodeAutotuneVisibleQueueReserveStep =
        qBound(1, tuning.decodeAutotuneVisibleQueueReserveStep, 16);
    normalized.decodeAutotunePlaybackWindowAheadStep =
        qBound(1, tuning.decodeAutotunePlaybackWindowAheadStep, 8);
    if (m_configuredPlaybackTuning.visibleBacklogLimit == normalized.visibleBacklogLimit &&
        m_configuredPlaybackTuning.sourceLookaheadFrames == normalized.sourceLookaheadFrames &&
        m_configuredPlaybackTuning.proxyLookaheadFrames == normalized.proxyLookaheadFrames &&
        m_configuredPlaybackTuning.prefetchMaxQueueDepth == normalized.prefetchMaxQueueDepth &&
        m_configuredPlaybackTuning.prefetchMaxInflight == normalized.prefetchMaxInflight &&
        m_configuredPlaybackTuning.prefetchMaxPerTick == normalized.prefetchMaxPerTick &&
        m_configuredPlaybackTuning.visibleQueueReserve == normalized.visibleQueueReserve &&
        m_configuredPlaybackTuning.playbackWindowAhead == normalized.playbackWindowAhead &&
        m_configuredPlaybackTuning.maxVisibleDecodeFps == normalized.maxVisibleDecodeFps &&
        m_configuredPlaybackTuning.decodeAutotuneEnabled == normalized.decodeAutotuneEnabled &&
        m_configuredPlaybackTuning.decodeAutotuneChurnObsoleteRatePermille == normalized.decodeAutotuneChurnObsoleteRatePermille &&
        m_configuredPlaybackTuning.decodeAutotuneMaxBoostLevel == normalized.decodeAutotuneMaxBoostLevel &&
        m_configuredPlaybackTuning.decodeAutotuneMinAdjustIntervalMs == normalized.decodeAutotuneMinAdjustIntervalMs &&
        m_configuredPlaybackTuning.decodeAutotuneWindowMs == normalized.decodeAutotuneWindowMs &&
        m_configuredPlaybackTuning.decodeAutotuneMinSamples == normalized.decodeAutotuneMinSamples &&
        m_configuredPlaybackTuning.decodeAutotuneStarvedLateRatePermille == normalized.decodeAutotuneStarvedLateRatePermille &&
        m_configuredPlaybackTuning.decodeAutotuneStarvedExactHitRatePermille == normalized.decodeAutotuneStarvedExactHitRatePermille &&
        m_configuredPlaybackTuning.decodeAutotuneStarvedAvgFrameLag == normalized.decodeAutotuneStarvedAvgFrameLag &&
        m_configuredPlaybackTuning.decodeAutotuneRecoveredLateRatePermille == normalized.decodeAutotuneRecoveredLateRatePermille &&
        m_configuredPlaybackTuning.decodeAutotuneRecoveredExactHitRatePermille == normalized.decodeAutotuneRecoveredExactHitRatePermille &&
        m_configuredPlaybackTuning.decodeAutotuneRecoveredAvgFrameLag == normalized.decodeAutotuneRecoveredAvgFrameLag &&
        m_configuredPlaybackTuning.decodeAutotuneMaxVisibleBacklogLimit == normalized.decodeAutotuneMaxVisibleBacklogLimit &&
        m_configuredPlaybackTuning.decodeAutotuneMaxSourceLookaheadFrames == normalized.decodeAutotuneMaxSourceLookaheadFrames &&
        m_configuredPlaybackTuning.decodeAutotuneMaxProxyLookaheadFrames == normalized.decodeAutotuneMaxProxyLookaheadFrames &&
        m_configuredPlaybackTuning.decodeAutotuneVisibleBacklogStep == normalized.decodeAutotuneVisibleBacklogStep &&
        m_configuredPlaybackTuning.decodeAutotuneLookaheadStep == normalized.decodeAutotuneLookaheadStep &&
        m_configuredPlaybackTuning.decodeAutotuneMaxPrefetchMaxQueueDepth == normalized.decodeAutotuneMaxPrefetchMaxQueueDepth &&
        m_configuredPlaybackTuning.decodeAutotuneMaxPrefetchMaxInflight == normalized.decodeAutotuneMaxPrefetchMaxInflight &&
        m_configuredPlaybackTuning.decodeAutotuneMaxPrefetchMaxPerTick == normalized.decodeAutotuneMaxPrefetchMaxPerTick &&
        m_configuredPlaybackTuning.decodeAutotuneMaxVisibleQueueReserve == normalized.decodeAutotuneMaxVisibleQueueReserve &&
        m_configuredPlaybackTuning.decodeAutotuneMaxPlaybackWindowAhead == normalized.decodeAutotuneMaxPlaybackWindowAhead &&
        m_configuredPlaybackTuning.decodeAutotunePrefetchQueueDepthStep == normalized.decodeAutotunePrefetchQueueDepthStep &&
        m_configuredPlaybackTuning.decodeAutotunePrefetchConcurrencyStep == normalized.decodeAutotunePrefetchConcurrencyStep &&
        m_configuredPlaybackTuning.decodeAutotuneVisibleQueueReserveStep == normalized.decodeAutotuneVisibleQueueReserveStep &&
        m_configuredPlaybackTuning.decodeAutotunePlaybackWindowAheadStep == normalized.decodeAutotunePlaybackWindowAheadStep) {
        return;
    }
    m_configuredPlaybackTuning = normalized;
    if (!m_configuredPlaybackTuning.decodeAutotuneEnabled) {
        m_adaptivePlaybackBoostLevel = 0;
        m_adaptivePlaybackChurnLimited = false;
        m_lastAdaptivePlaybackTuningReason = QStringLiteral("disabled");
    } else {
        m_adaptivePlaybackBoostLevel =
            qBound(0, m_adaptivePlaybackBoostLevel, m_configuredPlaybackTuning.decodeAutotuneMaxBoostLevel);
    }
    applyAdaptivePlaybackTuning();
}

PreviewSurface::PlaybackTuning VulkanPreviewSurface::playbackTuning() const
{
    return m_configuredPlaybackTuning;
}

int VulkanPreviewSurface::effectivePlaybackLookaheadFrames() const
{
    return m_useProxyMedia ? m_playbackTuning.proxyLookaheadFrames
                           : m_playbackTuning.sourceLookaheadFrames;
}

bool VulkanPreviewSurface::visibleCpuUploadFallbackEnabled() const
{
    return m_presenter && m_presenter->isActive();
}

bool VulkanPreviewSurface::visibleDecodeRequiresDirectVulkanPayload() const
{
    return !visibleCpuUploadFallbackEnabled();
}

void VulkanPreviewSurface::invalidateTranscriptOverlayCache(const QString& clipFilePath)
{
    if (clipFilePath.trimmed().isEmpty()) {
        m_facedetectionsOverlayCache.clear();
        m_facedetectionsArtifactRootCache.clear();
        m_facedetectionsProcessedArtifactRootCache.clear();
    } else {
        m_facedetectionsOverlayCache.remove(QFileInfo(clipFilePath).absoluteFilePath());
        m_facedetectionsOverlayCache.remove(clipFilePath);
        m_facedetectionsArtifactRootCache.clear();
        m_facedetectionsProcessedArtifactRootCache.clear();
    }
    refreshFacestreamOverlays();
    requestNativeUpdate();
}

void VulkanPreviewSurface::beginBulkUpdate()
{
    ++m_bulkDepth;
    m_bulkUpdating = true;
}

void VulkanPreviewSurface::endBulkUpdate()
{
    if (m_bulkDepth > 0) {
        --m_bulkDepth;
    }
    m_bulkUpdating = m_bulkDepth > 0;
    if (!m_bulkUpdating) {
        requestFramesForCurrentPosition();
        requestNativeUpdate();
    }
}

QString VulkanPreviewSurface::backendName() const
{
    return m_presenter ? m_presenter->backendName() : QStringLiteral("Vulkan Preview Unavailable");
}

void VulkanPreviewSurface::setRenderBackendPreference(const QString& backendName)
{
    Q_UNUSED(backendName);
}

void VulkanPreviewSurface::setAudioMuted(bool muted)
{
    m_interaction.audioMuted = muted;
}

void VulkanPreviewSurface::setAudioVolume(qreal volume)
{
    m_interaction.audioVolume = std::clamp(volume, 0.0, 1.0);
}

void VulkanPreviewSurface::setOutputSize(const QSize& size)
{
    const QSize outputSize(std::max(16, size.width()),
                           std::max(16, size.height()));
    if (m_interaction.outputSize != outputSize) {
        m_interaction.outputSize = outputSize;
    }
    requestNativeUpdate();
}

void VulkanPreviewSurface::setHideOutsideOutputWindow(bool hide)
{
    m_hideOutsideOutputWindow = hide;
    m_interaction.hideOutsideOutputWindow = hide;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setBypassGrading(bool bypass)
{
    m_bypassGrading = bypass;
    queueFrameStatusRefresh(false);
    requestNativeUpdate();
}

void VulkanPreviewSurface::setCorrectionsEnabled(bool enabled)
{
    m_correctionsEnabled = enabled;
    queueFrameStatusRefresh(false);
    requestNativeUpdate();
}

void VulkanPreviewSurface::setShowCorrectionOverlays(bool show)
{
    m_showCorrectionOverlays = show;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setSelectedCorrectionPolygon(int polygonIndex)
{
    m_selectedCorrectionPolygon = polygonIndex;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setBackgroundColor(const QColor& color)
{
    m_interaction.backgroundColor = color;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setPreviewZoom(qreal zoom)
{
    const qreal oldZoom = m_interaction.previewZoom;
    m_interaction.previewZoom = std::clamp(zoom, 0.1, 20.0);
    if (!qFuzzyCompare(oldZoom, m_interaction.previewZoom) && m_presenter && m_presenter->widget()) {
        const QRectF surfaceRect = PreviewViewTransform::rectForWidget(
            m_presenter->widget(),
            PreviewSurfaceCoordinateSpace::DeviceSurface);
        const QRectF baseRect = PreviewViewTransform::baseRectForWidget(
            surfaceRect,
            m_interaction.outputSize,
            36.0);
        m_interaction.previewPanOffset =
            PreviewViewTransform::clampedPanOffset(baseRect, m_interaction.previewZoom, m_interaction.previewPanOffset);
    }
    requestNativeUpdate();
}

void VulkanPreviewSurface::setInstagramSafeAreaGuidesVisible(bool visible)
{
    if (m_interaction.instagramSafeAreaGuides == visible) {
        return;
    }
    m_interaction.instagramSafeAreaGuides = visible;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setAlignmentGridGuidesVisible(bool visible)
{
    if (m_interaction.alignmentGridGuides == visible) {
        return;
    }
    m_interaction.alignmentGridGuides = visible;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setShowSpeakerTrackPoints(bool show)
{
    m_showSpeakerTrackPoints = show;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setShowSpeakerTrackBoxes(bool show)
{
    m_showSpeakerTrackBoxes = show;
    refreshFacestreamOverlays();
    requestNativeUpdate();
}

void VulkanPreviewSurface::setShowRawDetections(bool show)
{
    if (m_showRawDetections == show) {
        return;
    }
    m_showRawDetections = show;
    refreshFacestreamOverlays();
    requestNativeUpdate();
}

void VulkanPreviewSurface::setShowCurrentSpeakerName(bool show)
{
    if (m_interaction.showCurrentSpeakerName == show) {
        return;
    }
    m_interaction.showCurrentSpeakerName = show;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setShowCurrentSpeakerOrganization(bool show)
{
    if (m_interaction.showCurrentSpeakerOrganization == show) {
        return;
    }
    m_interaction.showCurrentSpeakerOrganization = show;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setCurrentSpeakerNameTextScale(qreal scale)
{
    const qreal normalized = qBound<qreal>(0.25, scale, 3.0);
    if (qFuzzyCompare(m_interaction.currentSpeakerNameTextScale, normalized)) {
        return;
    }
    m_interaction.currentSpeakerNameTextScale = normalized;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setCurrentSpeakerOrganizationTextScale(qreal scale)
{
    const qreal normalized = qBound<qreal>(0.25, scale, 3.0);
    if (qFuzzyCompare(m_interaction.currentSpeakerOrganizationTextScale, normalized)) {
        return;
    }
    m_interaction.currentSpeakerOrganizationTextScale = normalized;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setCurrentSpeakerNameVerticalPosition(qreal position)
{
    const qreal normalized = qBound<qreal>(0.0, position, 1.0);
    if (qFuzzyCompare(m_interaction.currentSpeakerNameVerticalPosition, normalized)) {
        return;
    }
    m_interaction.currentSpeakerNameVerticalPosition = normalized;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setCurrentSpeakerOrganizationVerticalPosition(qreal position)
{
    const qreal normalized = qBound<qreal>(0.0, position, 1.0);
    if (qFuzzyCompare(m_interaction.currentSpeakerOrganizationVerticalPosition, normalized)) {
        return;
    }
    m_interaction.currentSpeakerOrganizationVerticalPosition = normalized;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setCurrentSpeakerNameColor(const QColor& color)
{
    if (!color.isValid() || m_interaction.currentSpeakerNameColor == color) {
        return;
    }
    m_interaction.currentSpeakerNameColor = color;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setCurrentSpeakerOrganizationColor(const QColor& color)
{
    if (!color.isValid() || m_interaction.currentSpeakerOrganizationColor == color) {
        return;
    }
    m_interaction.currentSpeakerOrganizationColor = color;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setCurrentSpeakerBackgroundColor(const QColor& color)
{
    if (!color.isValid() || m_interaction.currentSpeakerBackgroundColor == color) {
        return;
    }
    m_interaction.currentSpeakerBackgroundColor = color;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setCurrentSpeakerBorderColor(const QColor& color)
{
    if (!color.isValid() || m_interaction.currentSpeakerBorderColor == color) {
        return;
    }
    m_interaction.currentSpeakerBorderColor = color;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setCurrentSpeakerBackgroundCornerRadius(qreal radius)
{
    const qreal normalized = qBound<qreal>(0.0, radius, 128.0);
    if (qFuzzyCompare(m_interaction.currentSpeakerBackgroundCornerRadius, normalized)) {
        return;
    }
    m_interaction.currentSpeakerBackgroundCornerRadius = normalized;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setCurrentSpeakerBorderWidth(qreal width)
{
    const qreal normalized = qBound<qreal>(0.0, width, 16.0);
    if (qFuzzyCompare(m_interaction.currentSpeakerBorderWidth, normalized)) {
        return;
    }
    m_interaction.currentSpeakerBorderWidth = normalized;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setCurrentSpeakerShadowEnabled(bool enabled)
{
    if (m_interaction.currentSpeakerShadowEnabled == enabled) {
        return;
    }
    m_interaction.currentSpeakerShadowEnabled = enabled;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setCurrentSpeakerShadowColor(const QColor& color)
{
    if (!color.isValid() || m_interaction.currentSpeakerShadowColor == color) {
        return;
    }
    m_interaction.currentSpeakerShadowColor = color;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setTranscriptOverlayTimingPaddingMs(int prependMs, int postpendMs, int offsetMs)
{
    const int normalizedPrepend = qMax(0, prependMs);
    const int normalizedPostpend = qMax(0, postpendMs);
    const int normalizedOffset = qBound(-10000, offsetMs, 10000);
    if (m_interaction.transcriptPrependMs == normalizedPrepend &&
        m_interaction.transcriptPostpendMs == normalizedPostpend &&
        m_interaction.transcriptOffsetMs == normalizedOffset) {
        return;
    }
    m_interaction.transcriptPrependMs = normalizedPrepend;
    m_interaction.transcriptPostpendMs = normalizedPostpend;
    m_interaction.transcriptOffsetMs = normalizedOffset;
    invalidateTranscriptOverlayCache();
    requestNativeUpdate();
}

void VulkanPreviewSurface::setPlaybackStatusOverlayText(const QString& text)
{
    const QString normalized = text.trimmed();
    if (m_interaction.playbackStatusOverlayText == normalized) {
        return;
    }
    m_interaction.playbackStatusOverlayText = normalized;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setPlaybackStatusOverlayProgress(qreal progress)
{
    const qreal normalized = progress < 0.0 ? -1.0 : qBound<qreal>(0.0, progress, 1.0);
    if (qFuzzyCompare(m_interaction.playbackStatusOverlayProgress + 1.0, normalized + 1.0)) {
        return;
    }
    m_interaction.playbackStatusOverlayProgress = normalized;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setSelectedSpeakerAssignedFaceTrackIds(const QSet<int>& trackIds)
{
    if (m_interaction.selectedSpeakerAssignedFaceTrackIds == trackIds) {
        return;
    }
    m_interaction.selectedSpeakerAssignedFaceTrackIds = trackIds;
    m_appliedFacestreamOverlaySnapshotKey.clear();
    refreshFacestreamOverlays();
    requestNativeUpdate();
}

void VulkanPreviewSurface::setFacestreamOverlaySource(const QString& source)
{
    m_facedetectionsOverlaySource = normalizedFacestreamOverlaySource(source);
    refreshFacestreamOverlays();
    requestNativeUpdate();
}

void VulkanPreviewSurface::setAudioSpeakerHoverModalEnabled(bool enabled)
{
    m_audioSpeakerHoverModalEnabled = enabled;
    m_interaction.audioSpeakerHoverModalEnabled = enabled;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setAudioWaveformVisible(bool visible)
{
    m_audioWaveformVisible = visible;
    m_interaction.audioWaveformVisible = visible;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setAudioVisualizationMode(AudioVisualizationMode mode)
{
    m_audioVisualizationMode = mode;
    m_interaction.audioVisualizationMode = mode;
    requestNativeUpdate();
}

void VulkanPreviewSurface::setLoiaconoSpectrumSettings(const LoiaconoSpectrumSettings& settings)
{
    m_loiaconoSpectrumSettings = settings;
    m_interaction.loiaconoSpectrumSettings = settings;
    requestNativeUpdate();
}

bool VulkanPreviewSurface::audioSpeakerHoverModalEnabled() const
{
    return m_audioSpeakerHoverModalEnabled;
}

bool VulkanPreviewSurface::audioWaveformVisible() const
{
    return m_audioWaveformVisible;
}

void VulkanPreviewSurface::setViewMode(ViewMode mode)
{
    if (m_interaction.viewMode == mode) {
        return;
    }
    m_interaction.viewMode = mode;
    requestNativeUpdate();
}

PreviewSurface::ViewMode VulkanPreviewSurface::viewMode() const
{
    return m_interaction.viewMode;
}

void VulkanPreviewSurface::setAudioDynamicsSettings(const AudioDynamicsSettings& settings)
{
    m_audioDynamics = settings;
    m_interaction.audioDynamics = settings;
    requestNativeUpdate();
}

PreviewSurface::AudioDynamicsSettings VulkanPreviewSurface::audioDynamicsSettings() const
{
    return m_audioDynamics;
}

void VulkanPreviewSurface::setTranscriptOverlayInteractionEnabled(bool enabled)
{
    if (m_interaction.transcriptOverlayInteractionEnabled == enabled) {
        return;
    }
    m_interaction.transcriptOverlayInteractionEnabled = enabled;
    if (!enabled && m_interaction.ui.dragMode != PreviewDragMode::None) {
        m_interaction.ui.dragMode = PreviewDragMode::None;
        m_interaction.ui.dragOriginBounds = QRectF();
    }
    requestNativeUpdate();
}

void VulkanPreviewSurface::setTitleOverlayInteractionOnly(bool enabled)
{
    if (m_interaction.titleOverlayInteractionOnly == enabled) {
        return;
    }
    m_interaction.titleOverlayInteractionOnly = enabled;
    if (m_interaction.titleOverlayInteractionOnly) {
        bool selectedClipIsTitle = false;
        for (const TimelineClip& clip : m_interaction.clips) {
            if (clip.id == m_interaction.selectedClipId) {
                selectedClipIsTitle = clip.mediaType == ClipMediaType::Title;
                break;
            }
        }
        if (!selectedClipIsTitle) {
            m_interaction.ui.dragMode = PreviewDragMode::None;
            m_interaction.ui.dragOriginBounds = QRectF();
        }
    }
    requestNativeUpdate();
}

void VulkanPreviewSurface::setFaceDetectionsAssignmentInteractionEnabled(bool enabled)
{
    if (m_interaction.faceStreamAssignmentInteractionEnabled == enabled) {
        return;
    }
    m_interaction.faceStreamAssignmentInteractionEnabled = enabled;
    m_interaction.transient.hoveredFaceDetectionsTrackId = -1;
    m_interaction.transient.hoveredFaceDetectionsClipId.clear();
    m_interaction.transient.hoveredFaceDetectionsId.clear();
    if (enabled) {
        m_interaction.ui.dragMode = PreviewDragMode::None;
        m_interaction.ui.dragOriginBounds = QRectF();
    }
    refreshFacestreamOverlays();
    requestNativeUpdate();
}

void VulkanPreviewSurface::setCorrectionDrawMode(bool enabled)
{
    if (m_interaction.correctionDrawMode == enabled) {
        return;
    }
    m_interaction.correctionDrawMode = enabled;
    requestNativeUpdate();
}

bool VulkanPreviewSurface::correctionDrawMode() const
{
    return m_interaction.correctionDrawMode;
}

void VulkanPreviewSurface::setMaskFuzzyRemoveMode(bool enabled)
{
    m_interaction.maskFuzzyRemoveMode = enabled;
    requestNativeUpdate();
}

bool VulkanPreviewSurface::transcriptOverlayInteractionEnabled() const
{
    return m_interaction.transcriptOverlayInteractionEnabled;
}

bool VulkanPreviewSurface::titleOverlayInteractionOnly() const
{
    return m_interaction.titleOverlayInteractionOnly;
}

bool VulkanPreviewSurface::faceStreamAssignmentInteractionEnabled() const
{
    return m_interaction.faceStreamAssignmentInteractionEnabled;
}

void VulkanPreviewSurface::setCorrectionDraftPoints(const QVector<QPointF>& points)
{
    m_interaction.ui.correctionDraftPoints = points;
    requestNativeUpdate();
}

qreal VulkanPreviewSurface::previewZoom() const
{
    return m_interaction.previewZoom;
}

void VulkanPreviewSurface::resetPreviewPan()
{
    m_interaction.previewPanOffset = QPointF();
    requestNativeUpdate();
}

QSize VulkanPreviewSurface::outputSize() const
{
    return m_interaction.outputSize;
}

bool VulkanPreviewSurface::bypassGrading() const
{
    return m_bypassGrading;
}

bool VulkanPreviewSurface::correctionsEnabled() const
{
    return m_correctionsEnabled;
}

bool VulkanPreviewSurface::audioMuted() const
{
    return m_interaction.audioMuted;
}

int VulkanPreviewSurface::audioVolumePercent() const
{
    return qRound(m_interaction.audioVolume * 100.0);
}

QString VulkanPreviewSurface::activeAudioClipLabel() const
{
    return m_activeAudioClipLabel;
}

bool VulkanPreviewSurface::isSampleWithinClip(const TimelineClip& clip, int64_t samplePosition) const
{
    const int64_t clipStartSample = clipTimelineStartSamples(clip);
    const int64_t clipEndSample = clipTimelineEndSamples(clip);
    return samplePosition >= clipStartSample && samplePosition < clipEndSample;
}

int64_t VulkanPreviewSurface::sourceFrameForSample(const TimelineClip& clip, int64_t samplePosition) const
{
    return clipFrameMappingForClock(
        clip,
        renderFrameClockForTimelineSample(samplePosition),
        m_interaction.renderSyncMarkers).sourceFrame;
}

void VulkanPreviewSurface::ensureFramePipeline()
{
    if (m_cache || !m_pipelineOwner) {
        return;
    }

    m_decoder = std::make_unique<editor::AsyncDecoder>();
    if (!m_decoder->initialize()) {
        return;
    }
    QObject::connect(m_decoder.get(),
                     &editor::AsyncDecoder::error,
                     m_pipelineOwner.get(),
                     [this](const QString& path, const QString& message) {
                         if (message == QStringLiteral("hardware_decode_unsupported") &&
                             hardwareDecodeConversionRequested) {
                             hardwareDecodeConversionRequested(path);
                         }
                     });
    if (editor::MemoryBudget* budget = m_decoder->memoryBudget()) {
        budget->setMaxCpuMemory(kVulkanPreviewCpuCacheBytes);
        budget->setMaxGpuMemory(kVulkanPreviewGpuCacheBytes);
    }

    m_cache = std::make_unique<editor::TimelineCache>(m_decoder.get(), m_decoder->memoryBudget(),
                                                      nullptr);
    m_cache->setMaxMemory(kVulkanPreviewCpuCacheBytes);
    if (editor::MemoryBudget* budget = m_decoder->memoryBudget()) {
        budget->setMaxCpuMemory(kVulkanPreviewCpuCacheBytes);
        budget->setMaxGpuMemory(kVulkanPreviewGpuCacheBytes);
    }
    m_cache->setLookaheadFrames(effectivePlaybackLookaheadFrames());
    m_cache->setPlaybackSpeed(m_playbackSpeed);
    m_cache->setPlaybackState(editor::TimelineCache::PlaybackState::Stopped);
    m_cache->setPlayheadFrame(m_interaction.currentFrame);
    m_cache->setRenderSyncMarkers(m_interaction.renderSyncMarkers);
    m_cache->setExportRanges(m_interaction.exportRanges);
    m_playbackPipeline = std::make_unique<editor::PlaybackFramePipeline>(m_decoder.get(),
                                                                         m_pipelineOwner.get());
    m_playbackPipeline->setPlaybackActive(m_interaction.playing);
    m_playbackPipeline->setPlayheadSample(
        m_interaction.currentSample >= 0
            ? m_interaction.currentSample
            : frameToSamples(m_interaction.currentFrame));
    m_playbackPipeline->setPlaybackSpeed(m_playbackSpeed);
    m_playbackPipeline->setTimelineClips(
        directVulkanPlaybackClips(m_interaction.clips, m_interaction.tracks, m_useProxyMedia,
                                  &m_clipParentChildRelationships));
    m_playbackPipeline->setRenderSyncMarkers(m_interaction.renderSyncMarkers);
    QObject::connect(m_cache.get(),
                     &editor::TimelineCache::frameLoaded,
                     m_pipelineOwner.get(),
                     [this](const QString& clipId, int64_t frame, FrameHandle) {
                         if (!loadedFrameAffectsCurrentView(clipId, frame)) {
                             return;
                         }
                         queueFrameStatusRefresh(false);
                     });
    QObject::connect(m_playbackPipeline.get(),
                     &editor::PlaybackFramePipeline::frameAvailable,
                     m_pipelineOwner.get(),
                     [this]() {
                         queueFrameStatusRefresh(false);
                     });
    registerVisibleClips();
}

void VulkanPreviewSurface::registerVisibleClips()
{
    if (!m_cache) {
        return;
    }

    QSet<QString> visible;
    QHash<QString, QString> nextRegisteredClipRegistrationKeys;
    for (const TimelineClip& clip : m_interaction.clips) {
        if (clip.clipRole == ClipRole::MaskMatte ||
            !clipContributesVisualMedia(
                clip, m_interaction.clips, m_interaction.tracks,
                &m_clipParentChildRelationships) ||
            !directVulkanPreviewUsesDecodedSource(clip)) {
            continue;
        }
        const TimelineClip decodeClip = directVulkanDecodeClip(clip, m_useProxyMedia);
        visible.insert(clip.id);
        const QString registrationKey = cacheRegistrationKeyForClip(decodeClip);
        nextRegisteredClipRegistrationKeys.insert(clip.id, registrationKey);
        const bool alreadyRegistered = m_registeredClips.contains(clip.id);
        const bool registrationChanged =
            m_registeredClipRegistrationKeys.value(clip.id) != registrationKey;
        if (!alreadyRegistered || registrationChanged) {
            if (alreadyRegistered) {
                m_cache->unregisterClip(clip.id);
            }
            m_cache->registerClip(decodeClip);
            m_registeredClips.insert(clip.id);
        }
    }

    for (auto it = m_registeredClips.begin(); it != m_registeredClips.end();) {
        if (!visible.contains(*it)) {
            m_cache->unregisterClip(*it);
            it = m_registeredClips.erase(it);
        } else {
            ++it;
        }
    }
    m_registeredClipRegistrationKeys = nextRegisteredClipRegistrationKeys;
}

void VulkanPreviewSurface::prefetchMaskBuffersForPlayback()
{
    const int futureFrames = m_interaction.playing
        ? qMin(effectivePlaybackLookaheadFrames(), kMaximumMaskLookaheadFrames)
        : 0;
    QSet<QString> nextWindowKeys;

    const auto requestMasksAt = [this, &nextWindowKeys](int64_t,
                                                        qreal framePosition) {
        const qreal visualFramePosition =
            playbackVisualTimelineFramePosition(framePosition,
                                                m_interaction.playbackTiming);
        const int64_t visualSample =
            framePositionToSamples(visualFramePosition);
        RenderFrameClock visualClock = renderFrameClockForTimelineSample(visualSample);
        visualClock.timelineFramePosition = visualFramePosition;
        visualClock.timelineFrame =
            qMax<int64_t>(0, static_cast<int64_t>(std::floor(visualFramePosition)));
        prefetchRenderableClipMaskBuffersForClock(
            m_interaction.clips,
            m_interaction.tracks,
            m_interaction.renderSyncMarkers,
            visualClock,
            &nextWindowKeys,
            &m_maskPrefetchWindowKeys,
            m_bypassGrading);
    };

    for (int offset = 0; offset <= futureFrames; ++offset) {
        const int64_t samplePosition =
            m_interaction.currentSample + frameToSamples(offset);
        requestMasksAt(samplePosition, samplesToFramePosition(samplePosition));
    }

    const int transitionLeadFrames = qMax(
        qMax(editor::debugPlaybackWindowAhead(),
             editor::debugFileVideoPlaybackWindowAhead()),
        m_interaction.playbackTiming.frameCrossfadeFrames);
    const int64_t upcomingRangeStart =
        upcomingNoncontiguousPlaybackRangeStart(
            m_interaction.currentFramePosition,
            m_interaction.playbackTiming,
            transitionLeadFrames);
    if (upcomingRangeStart >= 0) {
        const int transitionMaskWindowFrames = qMax(
            futureFrames,
            m_interaction.playbackTiming.frameCrossfadeFrames);
        for (int offset = 0;
             offset <= transitionMaskWindowFrames;
             ++offset) {
            const int64_t timelineFrame =
                upcomingRangeStart + offset;
            requestMasksAt(frameToSamples(timelineFrame),
                           static_cast<qreal>(timelineFrame));
        }
    }

    const PlaybackFrameCrossfade frameCrossfade =
        playbackFrameCrossfadeAtTimelineFrame(m_interaction.currentFramePosition,
                                              m_interaction.playbackTiming);
    if (frameCrossfade.active) {
        const int64_t primaryTimelineFrame =
            qMax<int64_t>(0, frameCrossfade.primaryTimelineFrame);
        const int64_t secondaryTimelineFrame =
            qMax<int64_t>(0, frameCrossfade.secondaryTimelineFrame);
        requestMasksAt(frameToSamples(primaryTimelineFrame),
                       static_cast<qreal>(primaryTimelineFrame));
        requestMasksAt(frameToSamples(secondaryTimelineFrame),
                       static_cast<qreal>(secondaryTimelineFrame));
    }

    m_maskPrefetchWindowKeys = std::move(nextWindowKeys);
}

void VulkanPreviewSurface::requestFramesForCurrentPosition()
{
    if (m_bulkUpdating) {
        return;
    }
    if (m_interaction.playing && m_presenter &&
        !m_presenter->canPresentFrames()) {
        ++m_visualDecodeSuspendedUnexposed;
        m_lastVisibleRequestDecision = QStringLiteral("presentation_suspended");
        m_lastVisibleRequestBlockReason = QStringLiteral("native_surface_unexposed");
        return;
    }
    const qreal visualFramePosition =
        playbackVisualTimelineFramePosition(m_interaction.currentFramePosition,
                                            m_interaction.playbackTiming);
    const int64_t visualSample = framePositionToSamples(visualFramePosition);
    const PlaybackFrameCrossfade currentFrameCrossfade =
        playbackFrameCrossfadeAtTimelineFrame(
            m_interaction.currentFramePosition,
            m_interaction.playbackTiming);
    const qreal primaryMediaFramePosition =
        currentFrameCrossfade.active &&
                currentFrameCrossfade.primaryTimelineFrame >= 0
            ? static_cast<qreal>(currentFrameCrossfade.primaryTimelineFrame)
            : visualFramePosition;
    const int64_t primaryMediaSample =
        framePositionToSamples(primaryMediaFramePosition);

    int activeDecodableClipCount = 0;
    bool hasActiveDecodableClip = false;
    for (const TimelineClip& clip : m_interaction.clips) {
        if (clip.clipRole == ClipRole::MaskMatte) {
            continue;
        }
        if (!directVulkanPreviewUsesDecodedSource(clip)) {
            continue;
        }
        const bool visibleSource = visualClipActiveAtSample(
            clip,
            m_interaction.tracks,
            primaryMediaSample,
            primaryMediaFramePosition,
            m_bypassGrading);
        const bool childMediaProvider =
            m_clipParentChildRelationships.hasVisibleChild(
                clip, m_interaction.clips, m_interaction.tracks) &&
            isSampleWithinClip(clip, primaryMediaSample);
        if (visibleSource || childMediaProvider) {
            hasActiveDecodableClip = true;
            ++activeDecodableClipCount;
        }
    }
    editor::accumulatePlaybackStageMetric(&m_timelineInputStageMetric,
                                  1,
                                  hasActiveDecodableClip ? 1 : 0,
                                  hasActiveDecodableClip ? 0 : 1,
                                  hasActiveDecodableClip
                                      ? QStringLiteral("active_clip")
                                      : QStringLiteral("source_unavailable"),
                                  hasActiveDecodableClip
                                      ? QStringLiteral("timeline_input_ready")
                                      : QStringLiteral("no_active_decodable_clip"));
    editor::accumulatePlaybackStageMetric(&m_sourceMappingStageMetric,
                                  1,
                                  hasActiveDecodableClip ? 1 : 0,
                                  hasActiveDecodableClip ? 0 : 1,
                                  hasActiveDecodableClip
                                      ? QStringLiteral("mapped")
                                      : QStringLiteral("source_unavailable"),
                                  hasActiveDecodableClip
                                      ? QStringLiteral("active_clip_count=%1").arg(activeDecodableClipCount)
                                      : QStringLiteral("no_active_decodable_clip"));
    if (!hasActiveDecodableClip) {
        queueFrameStatusRefresh(false);
        return;
    }

    ensureFramePipeline();
    if (!m_cache) {
        editor::accumulatePlaybackStageMetric(&m_visibleRequestStageMetric,
                                      1,
                                      0,
                                      1,
                                      QStringLiteral("source_unavailable"),
                                      QStringLiteral("cache_unavailable"));
        queueFrameStatusRefresh(false);
        return;
    }

    registerVisibleClips();
    prefetchMaskBuffersForPlayback();
    if (m_interaction.playing && m_playbackPipeline) {
        const auto onPlaybackFrameReady = [this]() {
            if (!m_pipelineOwner) {
                return;
            }
            QMetaObject::invokeMethod(
                m_pipelineOwner.get(),
                [this]() {
                    queueFrameStatusRefresh(false);
                },
                Qt::QueuedConnection);
        };
        const int transitionLeadFrames = qMax(
            qMax(editor::debugPlaybackWindowAhead(),
                 editor::debugFileVideoPlaybackWindowAhead()),
            m_interaction.playbackTiming.frameCrossfadeFrames);
        const int64_t upcomingRangeStart =
            upcomingNoncontiguousPlaybackRangeStart(
                m_interaction.currentFramePosition,
                m_interaction.playbackTiming,
                transitionLeadFrames);
        const int backlog = m_playbackPipeline->pendingVisibleRequestCount();
        ++m_visibleRequestAttempts;
        const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
        const qint64 minimumRequestIntervalMs =
            qMax<qint64>(1, 1000 / m_playbackTuning.maxVisibleDecodeFps);
        const int64_t discontinuityThresholdSamples =
            frameToSamples(qMax(3, static_cast<int>(std::ceil(m_playbackSpeed)) + 1));
        const bool discontinuity =
            m_lastVisibleDecodeRequestSample < 0 ||
            std::abs(primaryMediaSample - m_lastVisibleDecodeRequestSample) >
                discontinuityThresholdSamples;
        const bool cadenceReady =
            m_lastVisibleDecodeRequestAtMs <= 0 ||
            nowMs - m_lastVisibleDecodeRequestAtMs >= minimumRequestIntervalMs;
        const bool sampleChanged =
            primaryMediaSample != m_lastVisibleDecodeRequestSample;
        const bool shouldDispatch =
            discontinuity || (cadenceReady && sampleChanged);
        m_lastVisibleRequestClipId.clear();
        m_lastVisibleRequestFrame = -1;
        m_lastVisibleRequestCached = false;
        m_lastVisibleRequestExactCached = false;
        m_lastVisibleRequestDisplayableCached = false;
        m_lastVisibleRequestPending = backlog > 0;
        m_lastVisibleRequestForceRetry = false;
        m_lastVisibleRequestBacklog = backlog;
        m_lastVisibleRequestDecision = shouldDispatch
            ? QStringLiteral("playback_pipeline_window")
            : sampleChanged
                ? QStringLiteral("decode_cadence_limited")
                : QStringLiteral("decode_sample_unchanged");
        m_lastVisibleRequestBlockReason.clear();
        if (shouldDispatch) {
            ++m_visibleRequestDispatched;
            m_lastVisibleDecodeRequestAtMs = nowMs;
            m_lastVisibleDecodeRequestSample = primaryMediaSample;
            m_playbackPipeline->requestFramesForSample(
                primaryMediaSample,
                onPlaybackFrameReady);
        } else if (sampleChanged) {
            ++m_visibleRequestCadenceSkipped;
        }
        editor::accumulatePlaybackStageMetric(&m_visibleRequestStageMetric,
                                              1,
                                              backlog == 0 ? 1 : 0,
                                              0,
                                              QStringLiteral("playback_pipeline"),
                                                  QStringLiteral("pending=%1 request=%2")
                                                  .arg(backlog)
                                                  .arg(shouldDispatch ? 1 : 0));
        if (upcomingRangeStart >= 0) {
            m_playbackPipeline->prefetchFramesForSample(
                frameToSamples(upcomingRangeStart),
                onPlaybackFrameReady);
        }
        if (currentFrameCrossfade.active) {
            m_playbackPipeline->prefetchFramesForSample(
                frameToSamples(qMax<int64_t>(
                    0, currentFrameCrossfade.secondaryTimelineFrame)),
                onPlaybackFrameReady);
        }
        queueFrameStatusRefresh(false);
        return;
    }

    qint64 visibleAttemptCount = 0;
    qint64 visibleDispatchedCount = 0;
    qint64 visibleRequestReadyCount = 0;
    qint64 visibleRequestUnavailableCount = 0;
    for (const TimelineClip& clip : m_interaction.clips) {
        if (clip.clipRole == ClipRole::MaskMatte ||
            !directVulkanPreviewUsesDecodedSource(clip)) {
            continue;
        }
        const bool visibleSource = visualClipActiveAtSample(
            clip,
            m_interaction.tracks,
            primaryMediaSample,
            primaryMediaFramePosition,
            m_bypassGrading);
        const bool childMediaProvider =
            m_clipParentChildRelationships.hasVisibleChild(
                clip, m_interaction.clips, m_interaction.tracks) &&
            isSampleWithinClip(clip, primaryMediaSample);
        if (!visibleSource && !childMediaProvider) {
            continue;
        }

        const bool staticImageClip = clip.mediaType == ClipMediaType::Image;
        const int64_t localFrame = sourceFrameForSample(clip, primaryMediaSample);
        const int64_t requestFrame = staticImageClip ? 0 : localFrame;
        const bool requireDirectVulkanPayload =
            clip.mediaType != ClipMediaType::Image && visibleDecodeRequiresDirectVulkanPayload();
        const PlaybackFrameCrossfade& frameCrossfade = currentFrameCrossfade;
        if (frameCrossfade.active) {
            const int64_t secondaryTimelineFrame =
                qMax<int64_t>(0, frameCrossfade.secondaryTimelineFrame);
            const int64_t secondarySample = frameToSamples(secondaryTimelineFrame);
            const bool secondaryVisible = visualClipActiveAtSample(
                clip,
                m_interaction.tracks,
                secondarySample,
                static_cast<qreal>(secondaryTimelineFrame),
                m_bypassGrading);
            const bool secondaryChildMediaProvider =
                m_clipParentChildRelationships.hasVisibleChild(
                    clip, m_interaction.clips, m_interaction.tracks) &&
                isSampleWithinClip(clip, secondarySample);
            if (secondaryVisible || secondaryChildMediaProvider) {
                const int64_t secondaryFrame = staticImageClip
                    ? 0
                    : sourceFrameForSample(clip, secondarySample);
                const bool secondaryDisplayableCached =
                    m_cache->hasDisplayableFrameForPreview(clip.id,
                                                           secondaryFrame,
                                                           m_interaction.playing,
                                                           true,
                                                           requireDirectVulkanPayload);
                if (!secondaryDisplayableCached &&
                    !m_cache->isVisibleRequestPending(clip.id, secondaryFrame)) {
                    const QString secondaryClipId = clip.id;
                    m_cache->requestFrame(
                        clip.id,
                        secondaryFrame,
                        [this, secondaryClipId, secondaryFrame](FrameHandle frame) {
                            Q_UNUSED(frame);
                            if (!m_pipelineOwner) {
                                return;
                            }
                            QMetaObject::invokeMethod(
                                m_pipelineOwner.get(),
                                [this, secondaryClipId, secondaryFrame]() {
                                    if (m_interaction.playing &&
                                        !loadedFrameAffectsCurrentView(secondaryClipId, secondaryFrame)) {
                                        return;
                                    }
                                    queueFrameStatusRefresh(false);
                                },
                                Qt::QueuedConnection);
                        },
                        requireDirectVulkanPayload);
                }
            }
        }
        const bool displayableCached = m_cache->hasDisplayableFrameForPreview(
            clip.id,
            requestFrame,
            m_interaction.playing,
            true,
            requireDirectVulkanPayload);
        const bool exactCached = m_cache->hasExactFrameForPreview(
            clip.id,
            requestFrame,
            m_interaction.playing,
            true,
            requireDirectVulkanPayload);
        const bool pending = m_cache->isVisibleRequestPending(clip.id, requestFrame);
        const bool pendingNearby = m_cache->isNearbyVisibleRequestPending(
            clip.id, requestFrame, editor::debugSupersedeSlackFrames());
        const bool forceRetry = m_cache->shouldForceVisibleRequestRetry(clip.id, requestFrame, 2000);
        const int backlog = m_cache->pendingVisibleRequestCount();
        ++visibleAttemptCount;
        m_lastVisibleRequestClipId = clip.id;
        m_lastVisibleRequestFrame = localFrame;
        m_lastVisibleRequestCached = exactCached;
        m_lastVisibleRequestExactCached = exactCached;
        m_lastVisibleRequestDisplayableCached = displayableCached;
        m_lastVisibleRequestPending = pending;
        m_lastVisibleRequestForceRetry = forceRetry;
        m_lastVisibleRequestBacklog = backlog;
        ++m_visibleRequestAttempts;
        // Keep the visible-request contract explicit in this hot path:
        // - exact_frame_already_cached only blocks when the exact frame is already resident
        // - a merely displayableCached approximate frame does not suppress an exact request
        // - saturated lookahead still dispatches the current visible request as
        //   "dispatch_current_over_backlog"
        // - pendingNearby suppresses dispatch when a nearby frame is already pending,
        //   reducing redundant decode work that gets superseded before completion
        const editor::PreviewVisibleRequestDecision requestDecision =
            editor::evaluatePreviewVisibleRequest(editor::PreviewVisibleRequestInputs{
                exactCached,
                displayableCached,
                pending,
                pendingNearby,
                forceRetry,
                backlog,
                m_playbackTuning.visibleBacklogLimit,
            });
        m_lastVisibleRequestDecision = requestDecision.decision;
        m_lastVisibleRequestBlockReason = requestDecision.blockReason;
        if (!requestDecision.dispatch) {
            ++m_visibleRequestBlocked;
            visibleRequestUnavailableCount += (!displayableCached && !exactCached) ? 1 : 0;
            continue;
        }
        ++m_visibleRequestDispatched;
        ++visibleDispatchedCount;
        visibleRequestReadyCount += displayableCached || exactCached ? 1 : 0;
        visibleRequestUnavailableCount += (!displayableCached && !exactCached) ? 1 : 0;
        const QString requestedClipId = clip.id;
        const int64_t requestedFrame = requestFrame;
        m_cache->requestFrame(clip.id, requestFrame, [this, requestedClipId, requestedFrame](FrameHandle frame) {
                ++m_visibleRequestCallbacks;
                const bool nullFrame = frame.isNull();
                if (nullFrame) {
                    ++m_visibleRequestNullCallbacks;
                    m_lastVisibleRequestCallbackPayload = QStringLiteral("null");
                } else if (frame.hasHardwareFrame()) {
                    m_lastVisibleRequestCallbackPayload = QStringLiteral("hardware frame=%1").arg(frame.frameNumber());
                } else if (frame.hasGpuTexture()) {
                    m_lastVisibleRequestCallbackPayload = QStringLiteral("gpu_texture frame=%1").arg(frame.frameNumber());
                } else if (frame.hasCpuImage()) {
                    m_lastVisibleRequestCallbackPayload = QStringLiteral("cpu frame=%1").arg(frame.frameNumber());
                } else {
                    m_lastVisibleRequestCallbackPayload = QStringLiteral("unsupported_payload frame=%1").arg(frame.frameNumber());
                }
                if (!m_pipelineOwner) {
                    return;
                }
                QMetaObject::invokeMethod(
                    m_pipelineOwner.get(),
                    [this, requestedClipId, requestedFrame, nullFrame]() {
                        const bool affectsCurrent = loadedFrameAffectsCurrentView(requestedClipId, requestedFrame);
                        if (m_interaction.playing && !affectsCurrent) {
                            return;
                        }
                        queueFrameStatusRefresh(nullFrame && affectsCurrent);
                    },
                    Qt::QueuedConnection);
            },
            requireDirectVulkanPayload);
    }
    if (visibleAttemptCount > 0) {
        editor::accumulatePlaybackStageMetric(&m_visibleRequestStageMetric,
                                      visibleAttemptCount,
                                      visibleDispatchedCount,
                                      visibleRequestUnavailableCount,
                                      QStringLiteral("request_evaluated"),
                                      QStringLiteral("ready=%1 blocked=%2")
                                          .arg(visibleRequestReadyCount)
                                          .arg(visibleRequestUnavailableCount));
    }
    queueFrameStatusRefresh(false);
}

bool VulkanPreviewSurface::loadedFrameAffectsCurrentView(const QString& clipId, int64_t frame) const
{
    if (clipId.trimmed().isEmpty()) {
        return false;
    }

    const int lookaheadFrames = qMax(0, effectivePlaybackLookaheadFrames());
    const qreal visualFramePosition =
        playbackVisualTimelineFramePosition(m_interaction.currentFramePosition,
                                            m_interaction.playbackTiming);
    const int64_t visualSample = framePositionToSamples(visualFramePosition);
    const PlaybackFrameCrossfade currentFrameCrossfade =
        playbackFrameCrossfadeAtTimelineFrame(
            m_interaction.currentFramePosition,
            m_interaction.playbackTiming);
    const qreal primaryMediaFramePosition =
        currentFrameCrossfade.active &&
                currentFrameCrossfade.primaryTimelineFrame >= 0
            ? static_cast<qreal>(currentFrameCrossfade.primaryTimelineFrame)
            : visualFramePosition;
    const int64_t primaryMediaSample =
        framePositionToSamples(primaryMediaFramePosition);
    for (const TimelineClip& clip : m_interaction.clips) {
        if (clip.clipRole == ClipRole::MaskMatte ||
            clip.id != clipId ||
            !directVulkanPreviewUsesDecodedSource(clip)) {
            continue;
        }
        const bool visibleSource = visualClipActiveAtSample(
            clip,
            m_interaction.tracks,
            primaryMediaSample,
            primaryMediaFramePosition,
            m_bypassGrading);
        const bool hiddenChildMediaProvider =
            !clipVisualPlaybackEnabled(clip, m_interaction.tracks) &&
            m_clipParentChildRelationships.hasVisibleChild(
                clip, m_interaction.clips, m_interaction.tracks) &&
            isSampleWithinClip(clip, primaryMediaSample);
        if (!visibleSource && !hiddenChildMediaProvider) {
            continue;
        }
        const int64_t localFrame = clip.mediaType == ClipMediaType::Image
            ? 0
            : sourceFrameForSample(clip, primaryMediaSample);
        if (frame == localFrame) {
            return true;
        }
        const PlaybackFrameCrossfade& frameCrossfade = currentFrameCrossfade;
        if (frameCrossfade.active) {
            const int64_t secondaryTimelineFrame =
                qMax<int64_t>(0, frameCrossfade.secondaryTimelineFrame);
            const int64_t secondarySample = frameToSamples(secondaryTimelineFrame);
            const bool secondaryVisible = visualClipActiveAtSample(
                clip,
                m_interaction.tracks,
                secondarySample,
                static_cast<qreal>(secondaryTimelineFrame),
                m_bypassGrading);
            const bool secondaryChildMediaProvider =
                m_clipParentChildRelationships.hasVisibleChild(
                    clip, m_interaction.clips, m_interaction.tracks) &&
                isSampleWithinClip(clip, secondarySample);
            if (secondaryVisible || secondaryChildMediaProvider) {
                const int64_t secondaryFrame = clip.mediaType == ClipMediaType::Image
                    ? 0
                    : sourceFrameForSample(clip, secondarySample);
                if (frame == secondaryFrame) {
                    return true;
                }
            }
        }
        if (m_interaction.playing &&
            frame > localFrame &&
            frame <= (localFrame + lookaheadFrames)) {
            return true;
        }
        return false;
    }
    return false;
}

void VulkanPreviewSurface::queueFrameStatusRefresh(bool requestVisibleFrames)
{
    if (!m_pipelineOwner) {
        return;
    }
    m_frameStatusRefreshNeedsVisibleRequest =
        m_frameStatusRefreshNeedsVisibleRequest || requestVisibleFrames;
    if (m_interaction.playing && !requestVisibleFrames) {
        constexpr qint64 kPlaybackFrameStatusRefreshIntervalMs = 33;
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const qint64 elapsedSinceQueued = m_lastFrameStatusRefreshQueuedAtMs > 0
            ? now - m_lastFrameStatusRefreshQueuedAtMs
            : kPlaybackFrameStatusRefreshIntervalMs;
        if (elapsedSinceQueued < kPlaybackFrameStatusRefreshIntervalMs) {
            if (!m_frameStatusRefreshCoalesceQueued) {
                m_frameStatusRefreshCoalesceQueued = true;
                QPointer<QObject> owner(m_pipelineOwner.get());
                QTimer::singleShot(
                    static_cast<int>(kPlaybackFrameStatusRefreshIntervalMs - elapsedSinceQueued),
                    m_pipelineOwner.get(),
                    [this, owner]() {
                        if (!owner) {
                            return;
                        }
                        m_frameStatusRefreshCoalesceQueued = false;
                        queueFrameStatusRefresh(false);
                    });
            }
            return;
        }
        m_lastFrameStatusRefreshQueuedAtMs = now;
    }
    if (m_frameStatusRefreshQueued) {
        return;
    }
    m_frameStatusRefreshQueued = true;
    QMetaObject::invokeMethod(
        m_pipelineOwner.get(),
        [this]() {
            m_frameStatusRefreshQueued = false;
            const bool requestVisibleFrames = m_frameStatusRefreshNeedsVisibleRequest;
            m_frameStatusRefreshNeedsVisibleRequest = false;
            if (m_frameStatusRefreshInProgress) {
                m_frameStatusRefreshNeedsVisibleRequest =
                    m_frameStatusRefreshNeedsVisibleRequest || requestVisibleFrames;
                // The in-flight refresh will publish its status and request a
                // native update when it completes. Do not recursively enqueue
                // refreshes from decoder callbacks; that can starve the
                // swapchain presenter while transport continues advancing.
                return;
            }
            m_frameStatusRefreshInProgress = true;
            refreshVulkanFrameStatuses();
            m_frameStatusRefreshInProgress = false;
            if (requestVisibleFrames) {
                if (m_cache) {
                    const qint64 now = QDateTime::currentMSecsSinceEpoch();
                    if (now - m_lastFrameStatusTrimMs >= 500) {
                        m_cache->trimCache();
                        m_lastFrameStatusTrimMs = now;
                    }
                }
                requestFramesForCurrentPosition();
            }
            // Present each canonical prepared state once. Decoder completion
            // may legitimately improve the current sample from held/missing
            // to exact; an unchanged callback must not redraw it.
            if (!m_interaction.playing || m_frameStatusPresentationChanged) {
                requestNativeUpdate();
            }
        },
        Qt::QueuedConnection);
}

void VulkanPreviewSurface::refreshVulkanFrameStatuses()
{
    QElapsedTimer refreshTimer;
    refreshTimer.start();
    QVector<VulkanPreviewClipFrameStatus> statuses;
    const PlaybackTimelineFrameClocks frameClocks =
        playbackTimelineFrameClocks(m_interaction.currentFramePosition,
                                    m_interaction.playbackTiming);
    const qreal visualFramePosition = frameClocks.visualTimelineFrame;
    const qreal transformFramePosition = frameClocks.visualTimelineFrame;
    const int64_t visualSample = framePositionToSamples(visualFramePosition);
    const PlaybackFrameCrossfade currentFrameCrossfade =
        playbackFrameCrossfadeAtTimelineFrame(
            frameClocks.transportTimelineFrame,
            m_interaction.playbackTiming);
    const qreal primaryMediaFramePosition =
        currentFrameCrossfade.active &&
                currentFrameCrossfade.primaryTimelineFrame >= 0
            ? static_cast<qreal>(currentFrameCrossfade.primaryTimelineFrame)
            : visualFramePosition;
    const int64_t primaryMediaSample =
        framePositionToSamples(primaryMediaFramePosition);
    QSet<QString> maskMatteSourceIds;
    for (const TimelineClip& clip : m_interaction.clips) {
        const TimelineClip* sourceParent =
            clip.clipRole == ClipRole::MaskMatte
                ? clipParent(clip, m_interaction.clips)
                : nullptr;
        const TimelineClip& timingSource =
            resolvedClipTimingSource(clip, m_interaction.clips);
        if (clip.clipRole == ClipRole::MaskMatte &&
            sourceParent &&
            sourceParent->clipRole == ClipRole::Media &&
            sourceParent->mediaType == ClipMediaType::Video &&
            !sourceParent->filePath.trimmed().isEmpty() &&
            clip.maskEnabled &&
            clipVisualPlaybackEnabled(clip, m_interaction.tracks) &&
            timingSource.startFrame <= primaryMediaFramePosition &&
            primaryMediaFramePosition <
                timingSource.startFrame + timingSource.durationFrames) {
            const QString sourceId = clip.linkedSourceClipId.trimmed();
            if (!sourceId.isEmpty()) {
                maskMatteSourceIds.insert(sourceId);
            }
        }
    }
    int exactCount = 0;
    int approxCount = 0;
    int missingCount = 0;
    int hardwareCount = 0;
    int cpuCount = 0;
    int64_t maxFrameLag = 0;
    qint64 correctionsUnavailableCount = 0;
    for (const TimelineClip& clip : m_interaction.clips) {
        if (clip.clipRole == ClipRole::MaskMatte) {
            continue;
        }
        if (!directVulkanPreviewSupportsClip(clip)) {
            continue;
        }
        const bool titleClip = clip.mediaType == ClipMediaType::Title;
        const bool crossfadeMediaClip =
            !titleClip &&
            clipShouldApplySpeechFilterFrameCrossfade(clip) &&
            currentFrameCrossfade.active;
        const qreal clipFramePosition = crossfadeMediaClip
            ? primaryMediaFramePosition
            : visualFramePosition;
        const int64_t clipSample = crossfadeMediaClip
            ? primaryMediaSample
            : visualSample;
        const bool activeAsVisibleLayer = visualClipActiveAtSample(
            clip,
            m_interaction.tracks,
            clipSample,
            clipFramePosition,
            m_bypassGrading);
        const bool activeAsMediaProvider =
            maskMatteSourceIds.contains(clip.id) &&
            isSampleWithinClip(clip, clipSample);
        if (!activeAsMediaProvider && !activeAsVisibleLayer) {
            continue;
        }

        const int64_t titleTimelineFrame =
            static_cast<int64_t>(std::floor(visualFramePosition));
        const int64_t localFrame = titleClip
            ? qBound<int64_t>(
                  0,
                  titleTimelineFrame - clip.startFrame,
                  qMax<int64_t>(0, clip.durationFrames - 1))
            : sourceFrameForSample(clip, clipSample);
        const bool staticImageClip = clip.mediaType == ClipMediaType::Image;
        const int64_t requestFrame = staticImageClip ? 0 : localFrame;
        const PlaybackFrameCrossfade frameCrossfade = crossfadeMediaClip
            ? currentFrameCrossfade
            : PlaybackFrameCrossfade{};
        const int64_t secondaryTimelineFrame =
            frameCrossfade.active ? qMax<int64_t>(0, frameCrossfade.secondaryTimelineFrame) : -1;
        const int64_t secondarySample =
            secondaryTimelineFrame >= 0 ? frameToSamples(secondaryTimelineFrame) : -1;
        const bool secondaryClipVisible =
            frameCrossfade.active &&
            secondarySample >= 0 &&
            visualClipActiveAtSample(clip,
                                     m_interaction.tracks,
                                     secondarySample,
                                     static_cast<qreal>(secondaryTimelineFrame),
                                     m_bypassGrading);
        const bool secondaryChildMediaProvider =
            frameCrossfade.active &&
            secondarySample >= 0 &&
            maskMatteSourceIds.contains(clip.id) &&
            isSampleWithinClip(clip, secondarySample);
        const bool secondaryClipActive =
            secondaryClipVisible || secondaryChildMediaProvider;
        const int64_t secondaryRequestFrame = secondaryClipActive
            ? (staticImageClip ? 0 : sourceFrameForSample(clip, secondarySample))
            : -1;
        const int64_t baseMaxStaleFrameDelta =
            editor::previewMaxPlaybackStaleFrameDelta(resolvedSourceFps(clip));
        const int64_t maxStaleFrameDelta =
            qMax<int64_t>(baseMaxStaleFrameDelta,
                          editor::previewMaxPlaybackStaleFrameDelta(resolvedSourceFps(clip), m_playbackSpeed));
        const int64_t maxHeldFrameDelta = m_interaction.playing
            ? qMax<int64_t>(maxStaleFrameDelta,
                            static_cast<int64_t>(std::ceil(resolvedSourceFps(clip) * 4.0)))
            : -1;
        const bool usePlaybackPipeline = !titleClip && m_interaction.playing && m_playbackPipeline;
        const FrameHandle heldFrame = m_lastPresentedFrameByClip.value(clip.id);
        const int64_t maxRetainedFrameDelta = usePlaybackPipeline
            ? maxHeldFrameDelta
            : editor::kPreviewMaxHeldPresentationFrameDelta;
        editor::PreviewFrameSelectionResult frameSelection;
        FrameHandle exactFrame;
        FrameHandle selectedFrame;
        bool selectedTooStale = false;
        if (!titleClip) {
            frameSelection = editor::selectPreviewFrame(
                editor::PreviewFrameSelectionRequest{
                    clip.id,
                    requestFrame,
                    m_interaction.playing,
                    usePlaybackPipeline,
                    false,
                    m_interaction.playing,
                    false,
                    false,
                    maxRetainedFrameDelta,
                },
                m_cache.get(),
                m_playbackPipeline.get(),
                heldFrame,
                [](const FrameHandle& frame) {
                    return !frame.isNull() &&
                           !frame.hasCpuImage() &&
                           !frame.hasHardwareFrame() &&
                           !frame.hasGpuTexture();
                });
            exactFrame = frameSelection.exactFrame;
            selectedFrame = frameSelection.frame;
            const int64_t selectedStaleFrameDelta =
                frameSelection.selectedHeld ? maxHeldFrameDelta : maxStaleFrameDelta;
            selectedTooStale =
                !staticImageClip &&
                m_interaction.playing &&
                editor::previewFrameIsTooStaleForPlayback(selectedFrame, requestFrame, selectedStaleFrameDelta);
        }
        if (selectedTooStale) {
            selectedFrame = FrameHandle();
        }

        VulkanPreviewClipFrameStatus status;
        status.clipId = clip.id;
        status.payloadKind = titleClip
            ? render_detail::VulkanRenderLayerPayloadKind::GeneratedText
            : render_detail::VulkanRenderLayerPayloadKind::DecodedFrame;
        status.mediaOwnerClipId = clip.id;
        status.timingOwnerClipId = clip.id;
        status.effectsOwnerClipId = clip.id;
        status.matteOwnerClipId = clip.id;
        status.label = clip.label;
        status.decodePath = QStringLiteral("missing");
        status.frameSelection = frameSelection.selection;
        status.staleFrameRejected = selectedTooStale;
        status.requestedSourceFrame = requestFrame;
        status.visualTimelineFramePosition = visualFramePosition;
        status.active = true;
        // A hidden source may still provide the exact decoded payload for a
        // visible Mask Matte child. Keep that status available for cloning,
        // but never composite the full-frame parent itself.
        status.drawSuppressed = activeAsMediaProvider && !activeAsVisibleLayer;
        status.effectsPath = QStringLiteral("evaluateEffectiveVisualEffectsAtPosition");
        const bool trackGradingPreviewEnabled =
            gradingPreviewEnabledForTrack(clip, m_interaction.tracks);
        status.gradingBypassed = m_bypassGrading || !trackGradingPreviewEnabled;
        status.correctionsEnabled = m_correctionsEnabled;
        status.transform = evaluateClipRenderTransformWithSourceLockAtPosition(
            clip,
            m_interaction.clips,
            transformFramePosition,
            m_interaction.renderSyncMarkers,
            m_interaction.playbackTiming,
            m_interaction.outputSize);
        status.speakerFramingEnabled =
            evaluateClipSpeakerFramingEnabledAtPosition(clip, transformFramePosition);
        status.speakerFramingDynamic = status.speakerFramingEnabled && clip.speakerFramingKeyframes.isEmpty();
        status.speakerFramingKeyframeCount = clip.speakerFramingKeyframes.size();
        status.speakerFramingTargetKeyframeCount = clip.speakerFramingTargetKeyframes.size();
        status.speakerFramingEnabledKeyframeCount = clip.speakerFramingEnabledKeyframes.size();
        status.speakerFramingCenterSmoothingFrames = clip.speakerFramingCenterSmoothingFrames;
        status.speakerFramingZoomSmoothingFrames = clip.speakerFramingZoomSmoothingFrames;
        status.speakerFramingSmoothingMode = clip.speakerFramingSmoothingMode;
        status.speakerFramingCenterSmoothingStrength = clip.speakerFramingCenterSmoothingStrength;
        status.speakerFramingZoomSmoothingStrength = clip.speakerFramingZoomSmoothingStrength;
        const TimelineClip::TransformKeyframe framingTarget =
            evaluateClipSpeakerFramingTargetAtPosition(clip, transformFramePosition);
        status.speakerFramingTargetX = framingTarget.translationX;
        status.speakerFramingTargetY = framingTarget.translationY;
        status.speakerFramingTargetBox = framingTarget.scaleX;
        const TimelineClip effectsClip =
            clipWithResolvedTimingOwner(clip, m_interaction.clips);
        EffectiveVisualEffects effects = evaluateEffectiveVisualEffectsAtPosition(
            effectsClip,
            m_interaction.tracks,
            visualFramePosition,
            m_interaction.renderSyncMarkers,
            m_interaction.playbackTiming);
        if (m_bypassGrading || !trackGradingPreviewEnabled) {
            effects.grading = TimelineClip::GradingKeyframe{};
        }
        if (!m_correctionsEnabled) {
            effects.correctionPolygons.clear();
        }
        status.setGrading(effects.grading);
        if (titleClip) {
            const EvaluatedTitle title = prepareRenderableTitleForVulkanText(
                clip,
                static_cast<qreal>(titleTimelineFrame),
                m_interaction.currentFramePosition,
                m_interaction.playbackTiming,
                static_cast<qreal>(effects.grading.opacity),
                m_interaction.outputSize);
            if (title.valid) {
                status.textInputs.title3D.push_back(title);
                status.frameSelection = QStringLiteral("gpu-title-draw");
                status.frameSize = m_interaction.outputSize;
                status.targetRect = titleRenderBounds(title, m_interaction.outputSize);
                status.exactFrameAvailable = true;
                status.selectedFrameAvailable = true;
                status.exact = true;
                status.upToDate = true;
            } else {
                status.drawSuppressed = true;
                status.missingReason = QStringLiteral("title_evaluated_invisible");
            }
        }
        status.maskFeather = effects.maskFeather;
        status.maskFeatherGamma = effects.maskFeatherGamma;
        status.maskFeatherFalloff = effects.maskFeatherFalloff;
        status.maskEdgeGrayAmount = effects.maskEdgeGrayAmount;
        status.maskEdgeGrayWidth = effects.maskEdgeGrayWidth;
        status.maskEdgeGrayGamma = effects.maskEdgeGrayGamma;
        status.maskInvert = clip.maskInvert;
        status.maskErode = clip.maskErode;
        status.maskDilate = clip.maskDilate;
        status.maskBlur = clip.maskBlur;
        status.maskTemporalStabilizeEnabled =
            clip.maskTemporalStabilizeEnabled;
        status.maskTemporalStabilizeStrength =
            clip.maskTemporalStabilizeStrength;
        status.maskTemporalStabilizeMotionRadius =
            clip.maskTemporalStabilizeMotionRadius;
        status.setCorrectionPolygons(effects.correctionPolygons);
        status.correctionsApplied = false;
        status.correctionsSupported = status.correctionPolygonCount == 0;
        status.curveLutSupported = true;
        status.gradingShaderActive = true;
        if (effects.grading.opacity <= 0.0001) {
            status.drawSuppressed = true;
            status.missingReason = QStringLiteral("skipped_zero_opacity");
        }
        const bool selectedHasHardwareFrame = !selectedFrame.isNull() && selectedFrame.hasHardwareFrame();
        const bool selectedHasGpuTexture = !selectedFrame.isNull() && selectedFrame.hasGpuTexture();
        const bool selectedHasCpuFrame = !selectedFrame.isNull() && selectedFrame.hasCpuImage();
        if (!titleClip) {
            status.exactFrameAvailable = !exactFrame.isNull();
            status.selectedFrameAvailable = !selectedFrame.isNull();
            status.hasFrame = !selectedFrame.isNull() &&
                              (selectedHasHardwareFrame || selectedHasGpuTexture || selectedHasCpuFrame);
            status.exact = status.hasFrame && !exactFrame.isNull() && selectedFrame == exactFrame;
            status.upToDate = status.exact;
        }
        status.currentFrameFailure = m_interaction.playing && !status.upToDate && !status.drawSuppressed;
        if (titleClip) {
            // Titles are generated Vulkan draw inputs. They deliberately have
            // no decoded frame and must not be reported as cache/decode misses.
            status.decodePath.clear();
        } else if (status.hasFrame) {
            status.frame = selectedFrame;
            status.presentedSourceFrame = selectedFrame.frameNumber();
            m_lastPresentedFrameByClip.insert(clip.id, selectedFrame);
            status.frameSize = selectedFrame.size();
            const bool generatedMaskMatte = clip.clipRole == ClipRole::MaskMatte;
            const bool gpuMaskEnabled =
                clip.maskEnabled && !clip.maskFramesDir.trimmed().isEmpty() &&
                (generatedMaskMatte || clip.maskShowOnly ||
                 clip.maskForegroundLayerEnabled || clip.maskRepeatEnabled);
            if (gpuMaskEnabled) {
                QString maskIdentity;
                const auto mask =
                    rawClipMaskBufferWaitFor(clip,
                                             status.frame,
                                             kPreviewExactMaskDecodeWaitMs,
                                             &maskIdentity);
                if (mask && !mask->empty()) {
                    status.maskBuffer = mask;
                    status.maskSourceSize =
                        QSize(mask->size.width, mask->size.height);
                    status.maskIdentity = maskIdentity;
                    if (clip.maskTemporalStabilizeEnabled &&
                        status.frame.frameNumber() >= 0) {
                        QString previousIdentity;
                        QString nextIdentity;
                        status.previousMaskBuffer = rawClipMaskBuffer(
                            clip,
                            qMax<int64_t>(0, status.frame.frameNumber() - 1),
                            &previousIdentity);
                        status.nextMaskBuffer = rawClipMaskBuffer(
                            clip,
                            status.frame.frameNumber() + 1,
                            &nextIdentity);
                        status.temporalMaskIdentity =
                            previousIdentity + QLatin1Char('|') + nextIdentity;
                    }
                    status.maskTextureEnabled = true;
                    status.maskClipSource = generatedMaskMatte;
                    status.maskForegroundLayerEnabled = clip.maskForegroundLayerEnabled;
                    status.maskShowOnly = clip.maskShowOnly;
                    if (generatedMaskMatte) {
                        status.maskBoundingBoxNorm =
                            render_detail::normalizedMaskContentBounds(
                                *status.maskBuffer,
                                clip.tilingMaskIslandSigma,
                                clip.maskInvert,
                                status.maskIdentity);
                    }
                    status.maskBoundingBoxPreview =
                        generatedMaskMatte && clip.maskBoundingBoxPreview;
                    status.maskGradeEnabled = false;
                    status.maskOpacity = clip.maskOpacity;
                    status.maskDropShadowEnabled = clip.maskDropShadowEnabled;
                    status.maskDropShadowRadius = clip.maskDropShadowRadius;
                    status.maskDropShadowOffsetX = clip.maskDropShadowOffsetX;
                    status.maskDropShadowOffsetY = clip.maskDropShadowOffsetY;
                    status.maskDropShadowOpacity = clip.maskDropShadowOpacity;
                    status.setMaskGrade(maskGradeForClip(clip));
                    if (status.correctionPolygonCount > 0) {
                        status.correctionsApplied = true;
                        status.correctionsSupported = true;
                    }
                    if (generatedMaskMatte) {
                        status.maskGradeEnabled = true;
                        status.setMaskGrade(effects.grading);
                    }
                }
            }
            status.hardwareFrame = selectedHasHardwareFrame;
            status.gpuTexture = selectedHasGpuTexture;
            status.cpuImage = selectedHasCpuFrame && !selectedHasHardwareFrame && !selectedHasGpuTexture;
            if (status.gpuTexture) {
                status.decodePath = QStringLiteral("gpu_texture");
            } else if (status.hardwareFrame) {
                status.decodePath = QStringLiteral("hardware_frame");
            } else if (status.cpuImage) {
                status.decodePath = QStringLiteral("cpu_upload");
            } else {
                status.decodePath = QStringLiteral("unsupported_payload");
            }
            maxFrameLag = qMax(maxFrameLag, qAbs(status.requestedSourceFrame - status.presentedSourceFrame));
            exactCount += status.exact ? 1 : 0;
            approxCount += status.exact ? 0 : 1;
            hardwareCount += status.hardwareFrame ? 1 : 0;
            cpuCount += status.cpuImage ? 1 : 0;
            const TimelineClip effectClip =
                clipWithResolvedTimingOwner(
                evaluateClipEffectAnimationAtPosition(
                    clipWithRenderableEffectSettings(
                        clip, m_interaction.tracks),
                    visualFramePosition,
                    m_interaction.renderSyncMarkers,
                    m_interaction.playbackTiming),
                m_interaction.clips);
            const QSize renderOutputSize = m_interaction.outputSize.isValid()
                ? m_interaction.outputSize
                : status.frameSize;
            const QRectF renderOutputRect(
                QPointF(0.0, 0.0), QSizeF(renderOutputSize));
            const QRectF renderFitted =
                render_detail::fitRectF(status.frameSize, renderOutputSize);
            const PreviewClipGeometry renderGeometry =
                PreviewViewTransform::clipGeometry(
                    renderFitted,
                    QPointF(1.0, 1.0),
                    QPointF(status.transform.translationX,
                            status.transform.translationY),
                    status.transform.rotation,
                    QPointF(status.transform.scaleX,
                            status.transform.scaleY));
            TimelineClip foregroundEffectClip = effectClip;
            if (effectClip.edgeFillEffect ==
                    BackgroundFillEffect::ProgressiveEdgeStretch ||
                effectClip.edgeFillEffect ==
                    BackgroundFillEffect::ProgressiveBidirectionalEdgeStretch) {
                foregroundEffectClip.effectPreset = ClipEffectPreset::None;
                foregroundEffectClip.maskRepeatEnabled = false;
            }
            const QRectF effectBounds =
                (foregroundEffectClip.effectPreset ==
                     ClipEffectPreset::SourceTile ||
                 foregroundEffectClip.effectPreset ==
                     ClipEffectPreset::SmoothEdge ||
                 foregroundEffectClip.maskRepeatEnabled)
                    ? renderGeometry.bounds.intersected(renderOutputRect)
                    : renderOutputRect;
            QRectF tilingMaskBounds;
            if ((foregroundEffectClip.effectPreset == ClipEffectPreset::SourceTile ||
                 foregroundEffectClip.effectPreset == ClipEffectPreset::RecursiveZoomTile) &&
                foregroundEffectClip.tilingUseMaskBounds && status.maskBuffer) {
                const QRectF normalizedMaskBounds =
                    render_detail::normalizedMaskContentBounds(
                        *status.maskBuffer,
                        foregroundEffectClip.tilingMaskIslandSigma,
                        status.maskInvert,
                        status.maskIdentity);
                if (!normalizedMaskBounds.isEmpty()) {
                    tilingMaskBounds =
                        renderGeometry.clipToScreen
                            .mapRect(PreviewViewTransform::localRectForNormalizedRect(
                                normalizedMaskBounds, renderGeometry.localRect))
                            .intersected(renderOutputRect);
                }
            }
            status.targetRect = renderOutputRect;
            status.fittedRect = renderFitted;
            status.effectPlan = render_detail::vulkanEffectPipelinePlan(
                foregroundEffectClip,
                effectBounds,
                status.frameSize,
                visualFramePosition,
                render_detail::clipEffectPlaybackFramePosition(
                    foregroundEffectClip,
                    m_interaction.clips,
                    m_interaction.currentFramePosition,
                    m_interaction.playbackTiming,
                    m_interaction.tracks),
                m_interaction.playbackTiming,
                tilingMaskBounds);
            if (status.maskClipSource && status.maskBuffer &&
                render_detail::effectPresetUsesGeneratedMaskDomain(
                    foregroundEffectClip.effectPreset)) {
                const QRectF normalizedMaskDomain =
                    render_detail::normalizedMaskContentBounds(
                        *status.maskBuffer,
                        foregroundEffectClip.tilingMaskIslandSigma,
                        status.maskInvert,
                        status.maskIdentity);
                const QRectF maskDomain =
                    normalizedMaskDomain.isEmpty()
                        ? QRectF{}
                        : renderGeometry.clipToScreen
                              .mapRect(PreviewViewTransform::localRectForNormalizedRect(
                                  normalizedMaskDomain,
                                  renderGeometry.localRect))
                              .intersected(renderOutputRect);
                const QRectF generatedEffectDomain =
                    foregroundEffectClip.effectPreset == ClipEffectPreset::RecursiveZoomTile &&
                            foregroundEffectClip.tilingUseMaskBounds
                        ? maskDomain
                        : renderOutputRect;
                render_detail::applyGeneratedEffectMaskDomain(
                    status.effectPlan,
                    generatedEffectDomain,
                    renderOutputRect,
                    true,
                    normalizedMaskDomain);
            }
            auto auxiliaryFrame = [&](int64_t frameNumber) {
                FrameHandle result = usePlaybackPipeline
                    ? m_playbackPipeline->getFrame(clip.id, frameNumber)
                    : m_cache->getCachedFrame(clip.id, frameNumber);
                if (result.isNull()) result = m_cache->getBestCachedFrame(clip.id, frameNumber);
                if (result.isNull()) {
                    m_cache->requestFrame(clip.id, frameNumber, [this](FrameHandle) {
                        queueFrameStatusRefresh(false);
                    });
                }
                return result;
            };
            if (!staticImageClip && effectClip.effectPreset == ClipEffectPreset::DifferenceMatte) {
                const int64_t referenceFrame = qMax<int64_t>(
                    0, requestFrame - qBound(1, effectClip.differenceReferenceFrames, 300));
                status.differenceReferenceFrame = auxiliaryFrame(referenceFrame);
                status.differenceMatteEnabled = !status.differenceReferenceFrame.isNull();
                status.differenceThreshold = qBound<qreal>(0.0, effectClip.differenceThreshold, 1.0);
                status.differenceSoftness = qBound<qreal>(0.0, effectClip.differenceSoftness, 1.0);
            } else if (!staticImageClip && effectClip.effectPreset == ClipEffectPreset::TemporalEcho) {
                status.temporalEchoDecay = qBound<qreal>(0.0, effectClip.temporalEchoDecay, 1.0);
                const int count = qBound(1, effectClip.temporalEchoCount, 12);
                const int spacing = qBound(1, effectClip.temporalEchoSpacingFrames, 120);
                for (int i = 1; i <= count; ++i) {
                    const FrameHandle echo = auxiliaryFrame(qMax<int64_t>(0, requestFrame - i * spacing));
                    if (!echo.isNull()) status.temporalEchoFrames.push_back(echo);
                }
            }
            if (secondaryClipActive && secondaryRequestFrame >= 0) {
                FrameHandle secondaryFrame = usePlaybackPipeline
                    ? m_playbackPipeline->getPresentationFrame(clip.id, secondaryRequestFrame)
                    : m_cache->getBestCachedFrame(clip.id, secondaryRequestFrame);
                if (!staticImageClip &&
                    m_interaction.playing &&
                    editor::previewFrameIsTooStaleForPlayback(
                        secondaryFrame, secondaryRequestFrame, maxHeldFrameDelta)) {
                    secondaryFrame = FrameHandle();
                }
                const bool secondaryDrawable =
                    !secondaryFrame.isNull() &&
                    (secondaryFrame.hasHardwareFrame() ||
                     secondaryFrame.hasGpuTexture() ||
                     secondaryFrame.hasCpuImage());
                if (secondaryDrawable) {
                    status.frameCrossfadeActive = true;
                    status.frameCrossfadeTimelineFrame = secondaryTimelineFrame;
                    status.frameCrossfadeRequestedSourceFrame = secondaryRequestFrame;
                    status.frameCrossfadePresentedSourceFrame = secondaryFrame.frameNumber();
                    status.frameCrossfadeOpacity =
                        qBound(0.0f, frameCrossfade.secondaryOpacity, 1.0f);
                    status.frameCrossfadeFrame = secondaryFrame;
                    status.frameCrossfadeFrameSize = secondaryFrame.size();
                    if (gpuMaskEnabled) {
                        status.frameCrossfadeMaskBuffer = rawClipMaskBuffer(
                            clip,
                            status.frameCrossfadeFrame,
                            &status.frameCrossfadeMaskIdentity);
                        status.frameCrossfadeMaskTextureEnabled =
                            status.frameCrossfadeMaskBuffer &&
                            !status.frameCrossfadeMaskBuffer->empty();
                    }
                    maxFrameLag = qMax(
                        maxFrameLag,
                        qAbs(status.frameCrossfadeRequestedSourceFrame -
                             status.frameCrossfadePresentedSourceFrame));
                }
            }
        } else {
            if (!m_cache) {
                status.missingReason = QStringLiteral("cache_unavailable");
            } else if (frameSelection.rejectedStale) {
                status.missingReason = QStringLiteral("unsupported_payload_rejected");
            } else if (selectedFrame.isNull()) {
                status.missingReason = QStringLiteral("no_decoded_frame_for_active_clip");
            } else if (!selectedHasHardwareFrame && !selectedHasGpuTexture && !selectedHasCpuFrame) {
                status.missingReason = QStringLiteral("decoded_frame_has_no_supported_payload");
            } else {
                status.missingReason = QStringLiteral("decoded_frame_rejected");
            }
            status.decodePath = QStringLiteral("missing");
            ++missingCount;
        }
        statuses.push_back(status);
    }

    if (!maskMatteSourceIds.isEmpty()) {
        QHash<QString, VulkanPreviewClipFrameStatus> statusByClipId;
        for (const VulkanPreviewClipFrameStatus& status : std::as_const(statuses)) {
            statusByClipId.insert(status.clipId, status);
        }
        QVector<VulkanPreviewClipFrameStatus> orderedStatuses;
        orderedStatuses.reserve(statuses.size() + maskMatteSourceIds.size());
        QSet<QString> emittedClipIds;
        for (const TimelineClip& clip : m_interaction.clips) {
            const TimelineClip* sourceParent =
                clip.clipRole == ClipRole::MaskMatte
                    ? clipParent(clip, m_interaction.clips)
                    : nullptr;
            if (clip.clipRole == ClipRole::MaskMatte &&
                sourceParent &&
                sourceParent->clipRole == ClipRole::Media &&
                sourceParent->mediaType == ClipMediaType::Video &&
                !sourceParent->filePath.trimmed().isEmpty() &&
                clip.maskEnabled &&
                clipVisualPlaybackEnabled(clip, m_interaction.tracks)) {
                const QString sourceId = clip.linkedSourceClipId.trimmed();
                const TimelineClip& timingSource =
                    resolvedClipTimingSource(clip, m_interaction.clips);
                if (statusByClipId.contains(sourceId) &&
                    timingSource.startFrame <= visualFramePosition &&
                    visualFramePosition < timingSource.startFrame + timingSource.durationFrames) {
                    const VulkanPreviewClipFrameStatus& parentStatus =
                        statusByClipId.value(sourceId);
                    VulkanPreviewClipFrameStatus markerStatus =
                        maskChildStatusFromParentMediaAndTiming(parentStatus);
                    markerStatus.clipId = clip.id;
                    markerStatus.label = clip.label;
                    markerStatus.mediaOwnerClipId = sourceId;
                    markerStatus.timingOwnerClipId = sourceId;
                    markerStatus.effectsOwnerClipId = clip.id;
                    markerStatus.matteOwnerClipId = clip.id;
                    markerStatus.maskBuffer =
                        rawClipMaskBufferWaitFor(
                            clip,
                            markerStatus.frame,
                            kPreviewExactMaskDecodeWaitMs,
                            &markerStatus.maskIdentity);
                    if (markerStatus.maskBuffer) {
                        markerStatus.maskSourceSize = QSize(
                            markerStatus.maskBuffer->size.width,
                            markerStatus.maskBuffer->size.height);
                    }
                    markerStatus.maskTextureEnabled =
                        markerStatus.maskBuffer &&
                        !markerStatus.maskBuffer->empty();
                    markerStatus.frameCrossfadeMaskBuffer =
                        markerStatus.frameCrossfadeActive
                            ? rawClipMaskBufferWaitFor(
                                  clip,
                                  markerStatus.frameCrossfadeFrame,
                                  kPreviewExactMaskDecodeWaitMs,
                                  &markerStatus.frameCrossfadeMaskIdentity)
                            : std::shared_ptr<const jcut::core::ImageBuffer>{};
                    markerStatus.frameCrossfadeMaskTextureEnabled =
                        markerStatus.frameCrossfadeMaskBuffer &&
                        !markerStatus.frameCrossfadeMaskBuffer->empty();
                    markerStatus.maskClipSource = true;
                    markerStatus.maskForegroundLayerEnabled =
                        clip.maskForegroundLayerEnabled;
                    markerStatus.maskShowOnly = clip.maskShowOnly;
                    if (markerStatus.maskBuffer) {
                        markerStatus.maskBoundingBoxNorm =
                            render_detail::normalizedMaskContentBounds(
                                *markerStatus.maskBuffer,
                                clip.tilingMaskIslandSigma,
                                clip.maskInvert,
                                markerStatus.maskIdentity);
                    }
                    markerStatus.maskBoundingBoxPreview =
                        clip.maskBoundingBoxPreview;
                    markerStatus.maskOpacity = clip.maskOpacity;
                    markerStatus.maskDropShadowEnabled = clip.maskDropShadowEnabled;
                    markerStatus.maskDropShadowRadius = clip.maskDropShadowRadius;
                    markerStatus.maskDropShadowOffsetX = clip.maskDropShadowOffsetX;
                    markerStatus.maskDropShadowOffsetY = clip.maskDropShadowOffsetY;
                    markerStatus.maskDropShadowOpacity = clip.maskDropShadowOpacity;
                    markerStatus.maskFeather = clip.maskFeather;
                    markerStatus.maskFeatherGamma = clip.maskFeatherGamma;
                    markerStatus.maskFeatherFalloff = clip.maskFeatherFalloff;
                    markerStatus.maskEdgeGrayAmount = clip.maskEdgeGrayAmount;
                    markerStatus.maskEdgeGrayWidth = clip.maskEdgeGrayWidth;
                    markerStatus.maskEdgeGrayGamma = clip.maskEdgeGrayGamma;
                    markerStatus.maskDilate = clip.maskDilate;
                    markerStatus.maskErode = clip.maskErode;
                    markerStatus.maskBlur = clip.maskBlur;
                    markerStatus.maskTemporalStabilizeEnabled =
                        clip.maskTemporalStabilizeEnabled;
                    markerStatus.maskTemporalStabilizeStrength =
                        clip.maskTemporalStabilizeStrength;
                    markerStatus.maskTemporalStabilizeMotionRadius =
                        clip.maskTemporalStabilizeMotionRadius;
                    if (clip.maskTemporalStabilizeEnabled &&
                        markerStatus.frame.frameNumber() >= 0) {
                        QString previousIdentity;
                        QString nextIdentity;
                        markerStatus.previousMaskBuffer = rawClipMaskBuffer(
                            clip,
                            qMax<int64_t>(
                                0, markerStatus.frame.frameNumber() - 1),
                            &previousIdentity);
                        markerStatus.nextMaskBuffer = rawClipMaskBuffer(
                            clip,
                            markerStatus.frame.frameNumber() + 1,
                            &nextIdentity);
                        markerStatus.temporalMaskIdentity =
                            previousIdentity + QLatin1Char('|') + nextIdentity;
                    }
                    markerStatus.maskInvert = clip.maskInvert;
                    markerStatus.drawSuppressed = markerStatus.sampledFramePregraded;
                    if (!markerStatus.sampledFramePregraded) {
                        markerStatus.missingReason.clear();
                    }
                    // The marker reuses the linked source's decoded frame and
                    // mask texture, but visual effects belong to the child
                    // Mask Matte itself. Cloning the entire source status here
                    // previously replaced the matte's migrated/keyframed grade
                    // with the source clip's grade.
                    const TimelineClip matteEffectsClip =
                        clipWithResolvedTimingOwner(clip, m_interaction.clips);
                    EffectiveVisualEffects matteEffects =
                        evaluateEffectiveVisualEffectsAtPosition(
                            matteEffectsClip,
                            m_interaction.tracks,
                            visualFramePosition,
                            m_interaction.renderSyncMarkers,
                            m_interaction.playbackTiming);
                    if (m_bypassGrading ||
                        !gradingPreviewEnabledForTrack(clip, m_interaction.tracks)) {
                        matteEffects.grading = TimelineClip::GradingKeyframe{};
                    }
                    if (!m_correctionsEnabled) {
                        matteEffects.correctionPolygons.clear();
                    }
                    markerStatus.gradingBypassed =
                        m_bypassGrading ||
                        !gradingPreviewEnabledForTrack(clip, m_interaction.tracks);
                    markerStatus.setGrading(matteEffects.grading);
                    markerStatus.setCorrectionPolygons(
                        matteEffects.correctionPolygons);
                    const TimelineClip matteEffectClip =
                        clipWithResolvedTimingOwner(
                            evaluateClipEffectAnimationAtPosition(
                                clipWithRenderableEffectSettings(
                                    clip, m_interaction.tracks),
                                visualFramePosition,
                                m_interaction.renderSyncMarkers,
                                m_interaction.playbackTiming),
                            m_interaction.clips);
                    const QSize renderOutputSize =
                        m_interaction.outputSize.isValid()
                            ? m_interaction.outputSize
                            : markerStatus.frameSize;
                    const QRectF renderOutputRect(
                        QPointF(0.0, 0.0), QSizeF(renderOutputSize));
                    const QRectF renderFitted = render_detail::fitRectF(
                        markerStatus.frameSize, renderOutputSize);
                    const PreviewClipGeometry renderGeometry =
                        PreviewViewTransform::clipGeometry(
                            renderFitted,
                            QPointF(1.0, 1.0),
                            QPointF(markerStatus.transform.translationX,
                                    markerStatus.transform.translationY),
                            markerStatus.transform.rotation,
                            QPointF(markerStatus.transform.scaleX,
                                    markerStatus.transform.scaleY));
                    const QRectF effectBounds =
                        (matteEffectClip.effectPreset ==
                             ClipEffectPreset::SourceTile ||
                         matteEffectClip.effectPreset ==
                             ClipEffectPreset::SmoothEdge ||
                         matteEffectClip.maskRepeatEnabled)
                            ? renderGeometry.bounds.intersected(
                                  renderOutputRect)
                            : renderOutputRect;
                    QRectF tilingMaskBounds;
                    if ((matteEffectClip.effectPreset == ClipEffectPreset::SourceTile ||
                         matteEffectClip.effectPreset == ClipEffectPreset::RecursiveZoomTile) &&
                        matteEffectClip.tilingUseMaskBounds &&
                        markerStatus.maskBuffer) {
                        const QRectF normalizedMaskBounds =
                            render_detail::normalizedMaskContentBounds(
                                *markerStatus.maskBuffer,
                                matteEffectClip.tilingMaskIslandSigma,
                                markerStatus.maskInvert,
                                markerStatus.maskIdentity);
                        if (!normalizedMaskBounds.isEmpty()) {
                            tilingMaskBounds =
                                renderGeometry.clipToScreen
                                    .mapRect(PreviewViewTransform::localRectForNormalizedRect(
                                        normalizedMaskBounds,
                                        renderGeometry.localRect))
                                    .intersected(renderOutputRect);
                        }
                    }
                    markerStatus.targetRect = renderOutputRect;
                    markerStatus.fittedRect = renderFitted;
                    markerStatus.effectPlan =
                        render_detail::vulkanEffectPipelinePlan(
                            matteEffectClip,
                            effectBounds,
                            markerStatus.frameSize,
                            visualFramePosition,
                            render_detail::clipEffectPlaybackFramePosition(
                                matteEffectClip,
                                m_interaction.clips,
                                m_interaction.currentFramePosition,
                                m_interaction.playbackTiming,
                                m_interaction.tracks),
                            m_interaction.playbackTiming,
                            tilingMaskBounds);
                    if (markerStatus.maskClipSource &&
                        markerStatus.maskBuffer &&
                        render_detail::effectPresetUsesGeneratedMaskDomain(
                            matteEffectClip.effectPreset)) {
                        const QRectF normalizedMaskDomain =
                            render_detail::normalizedMaskContentBounds(
                                *markerStatus.maskBuffer,
                                matteEffectClip.tilingMaskIslandSigma,
                                markerStatus.maskInvert,
                                markerStatus.maskIdentity);
                        const QRectF maskDomain =
                            normalizedMaskDomain.isEmpty()
                                ? QRectF{}
                                : renderGeometry.clipToScreen
                                      .mapRect(PreviewViewTransform::localRectForNormalizedRect(
                                          normalizedMaskDomain,
                                          renderGeometry.localRect))
                                      .intersected(renderOutputRect);
                        const QRectF generatedEffectDomain =
                            matteEffectClip.effectPreset == ClipEffectPreset::RecursiveZoomTile &&
                                    matteEffectClip.tilingUseMaskBounds
                                ? maskDomain
                                : renderOutputRect;
                        render_detail::applyGeneratedEffectMaskDomain(
                            markerStatus.effectPlan,
                            generatedEffectDomain,
                            renderOutputRect,
                            true,
                            normalizedMaskDomain);
                    }
                    markerStatus.correctionsApplied = false;
                    markerStatus.correctionsSupported =
                        markerStatus.correctionPolygonCount == 0 ||
                        markerStatus.maskTextureEnabled;
                    markerStatus.correctionsApplied =
                        markerStatus.correctionPolygonCount > 0 &&
                        markerStatus.maskTextureEnabled;
                    if (!markerStatus.correctionsSupported) {
                        ++correctionsUnavailableCount;
                    }
                    // Decode state belongs to the source, but source-only
                    // temporal effects must not hitch a ride on the virtual
                    // mask marker merely because its status was cloned.
                    markerStatus.differenceMatteEnabled = false;
                    markerStatus.differenceReferenceFrame = {};
                    markerStatus.temporalEchoFrames.clear();
                    // Mask-matte draws use the mask shader, so route the
                    // matte's standard grading model through that shader's
                    // grade inputs. The linked source layer remains unchanged.
                    markerStatus.maskGradeEnabled = true;
                    markerStatus.setMaskGrade(matteEffects.grading);
                    markerStatus.maskFeather = matteEffects.maskFeather;
                    markerStatus.maskFeatherGamma = matteEffects.maskFeatherGamma;
                    markerStatus.maskFeatherFalloff = matteEffects.maskFeatherFalloff;
                    markerStatus.maskEdgeGrayAmount = matteEffects.maskEdgeGrayAmount;
                    markerStatus.maskEdgeGrayWidth = matteEffects.maskEdgeGrayWidth;
                    markerStatus.maskEdgeGrayGamma = matteEffects.maskEdgeGrayGamma;
                    if (matteEffects.grading.opacity <= 0.001) {
                        markerStatus.drawSuppressed = true;
                        markerStatus.missingReason = QStringLiteral("skipped_zero_opacity");
                    }
                    if (!markerStatus.maskTextureEnabled) {
                        markerStatus.drawSuppressed = true;
                        markerStatus.missingReason = QStringLiteral("mask_texture_unavailable");
                    }
                    orderedStatuses.push_back(markerStatus);
                }
                continue;
            }
            if (clip.clipRole == ClipRole::MaskMatte) {
                continue;
            }
            if (statusByClipId.contains(clip.id)) {
                emittedClipIds.insert(clip.id);
                if (clipVisualPlaybackEnabled(clip, m_interaction.tracks) ||
                    maskMatteSourceIds.contains(clip.id)) {
                    orderedStatuses.push_back(statusByClipId.value(clip.id));
                }
            }
        }
        for (const VulkanPreviewClipFrameStatus& status : std::as_const(statuses)) {
            if (!emittedClipIds.contains(status.clipId)) {
                orderedStatuses.push_back(status);
            }
        }
        statuses = orderedStatuses;
    }

    const qint64 decodedStatusCount = exactCount + approxCount + missingCount;
    editor::accumulatePlaybackStageMetric(&m_cacheLookupStageMetric,
                                  qMax<qint64>(1, decodedStatusCount),
                                  exactCount + approxCount,
                                  missingCount,
                                  decodedStatusCount == 0
                                      ? QStringLiteral("source_unavailable")
                                      : QStringLiteral("cache_checked"),
                                  decodedStatusCount == 0
                                      ? QStringLiteral("no_active_decoded_sources")
                                      : QStringLiteral("missing=%1").arg(missingCount));
    editor::accumulatePlaybackStageMetric(&m_decoderOutputStageMetric,
                                  qMax<qint64>(1, decodedStatusCount),
                                  exactCount + approxCount,
                                  missingCount,
                                  decodedStatusCount == 0
                                      ? QStringLiteral("source_unavailable")
                                      : QStringLiteral("decode_evaluated"),
                                  decodedStatusCount == 0
                                      ? QStringLiteral("no_active_decoded_sources")
                                      : QStringLiteral("hardware=%1 cpu=%2 missing=%3")
                                            .arg(hardwareCount)
                                            .arg(cpuCount)
                                            .arg(missingCount));
    editor::accumulatePlaybackStageMetric(&m_frameSelectionStageMetric,
                                  qMax<qint64>(1, decodedStatusCount),
                                  exactCount + approxCount,
                                  missingCount,
                                  decodedStatusCount == 0
                                      ? QStringLiteral("source_unavailable")
                                      : QStringLiteral("selection_evaluated"),
                                  decodedStatusCount == 0
                                      ? QStringLiteral("no_active_decoded_sources")
                                      : QStringLiteral("exact=%1 approx=%2 stale=%3")
                                            .arg(exactCount)
                                            .arg(approxCount)
                                            .arg(missingCount));
    editor::accumulatePlaybackStageMetric(&m_correctionsMaskStageMetric,
                                  qMax<qint64>(1, statuses.size()),
                                  statuses.size() - correctionsUnavailableCount,
                                  correctionsUnavailableCount,
                                  QStringLiteral("mask_evaluated"),
                                  QStringLiteral("corrections_unavailable=%1")
                                      .arg(correctionsUnavailableCount));
    editor::accumulatePlaybackStageMetric(&m_effectsEvalStageMetric,
                                  qMax<qint64>(1, statuses.size()),
                                  statuses.size(),
                                  0,
                                  QStringLiteral("effects_evaluated"),
                                  QStringLiteral("active_statuses=%1").arg(statuses.size()));
    editor::accumulatePlaybackStageMetric(&m_gradingShaderStageMetric,
                                  qMax<qint64>(1, statuses.size()),
                                  statuses.size(),
                                  0,
                                  QStringLiteral("grading_evaluated"),
                                  QStringLiteral("active_statuses=%1").arg(statuses.size()));
    editor::accumulatePlaybackStageMetric(&m_transformStageMetric,
                                  qMax<qint64>(1, statuses.size()),
                                  statuses.size(),
                                  statuses.isEmpty() ? 1 : 0,
                                  statuses.isEmpty()
                                      ? QStringLiteral("source_unavailable")
                                      : QStringLiteral("transform_evaluated"),
                                  statuses.isEmpty()
                                      ? QStringLiteral("no_active_statuses")
                                      : QStringLiteral("active_statuses=%1").arg(statuses.size()));

    QStringList presentationKeyParts;
    presentationKeyParts.reserve(1 + statuses.size() * 7);
    presentationKeyParts.push_back(QString::number(m_interaction.currentSample));
    for (const VulkanPreviewClipFrameStatus& status : statuses) {
        presentationKeyParts.push_back(status.clipId);
        presentationKeyParts.push_back(QString::number(status.requestedSourceFrame));
        presentationKeyParts.push_back(QString::number(status.presentedSourceFrame));
        presentationKeyParts.push_back(status.renderPayloadReady()
                                           ? QStringLiteral("ready")
                                           : QStringLiteral("missing"));
        presentationKeyParts.push_back(status.renderPayloadExact()
                                           ? QStringLiteral("exact")
                                           : QStringLiteral("held"));
        presentationKeyParts.push_back(status.drawSuppressed
                                           ? QStringLiteral("suppressed")
                                           : QStringLiteral("visible"));
        presentationKeyParts.push_back(status.maskIdentity);
    }
    const QString presentationKey =
        presentationKeyParts.join(QChar::fromLatin1('|'));
    m_frameStatusPresentationChanged =
        presentationKey != m_lastFrameStatusPresentationKey;
    if (m_frameStatusPresentationChanged) {
        m_lastFrameStatusPresentationKey = presentationKey;
    }
    m_interaction.vulkanFrameStatuses = statuses;
    if (editor::debugTemporalDebugOverlayEnabled()) {
        QStringList debugLines;
        debugLines << QStringLiteral("sample=%1 timeline=%2 speed=%3x")
                          .arg(static_cast<qint64>(m_interaction.currentSample))
                          .arg(static_cast<qint64>(m_interaction.currentFrame))
                          .arg(m_playbackSpeed, 0, 'f', 2);
        if (!statuses.isEmpty()) {
            const VulkanPreviewClipFrameStatus& status = statuses.constFirst();
            const qint64 lag = status.hasFrame && status.requestedSourceFrame >= 0 && status.presentedSourceFrame >= 0
                                   ? status.requestedSourceFrame - status.presentedSourceFrame
                                   : static_cast<qint64>(-1);
            const qint64 subtitleSourceFrame =
                status.hasFrame && status.presentedSourceFrame >= 0
                    ? status.presentedSourceFrame
                    : status.requestedSourceFrame;
            debugLines << QStringLiteral("video req=%1 shown=%2 lag=%3 sel=%4 exact=%5 stale=%6 failure=%7")
                              .arg(static_cast<qint64>(status.requestedSourceFrame))
                              .arg(static_cast<qint64>(status.presentedSourceFrame))
                              .arg(lag)
                              .arg(status.frameSelection)
                              .arg(status.exact ? QStringLiteral("yes") : QStringLiteral("no"))
                              .arg(status.staleFrameRejected ? QStringLiteral("yes") : QStringLiteral("no"))
                              .arg(status.currentFrameFailure ? QStringLiteral("yes") : QStringLiteral("no"));
            debugLines << QStringLiteral("subtitle source=%1 basis=%2")
                              .arg(subtitleSourceFrame)
                              .arg(status.hasFrame ? QStringLiteral("presented") : QStringLiteral("requested"));
            if (!status.missingReason.isEmpty()) {
                debugLines << QStringLiteral("missing=%1").arg(status.missingReason);
            }
        } else {
            debugLines << QStringLiteral("video no-active-status");
        }
        if (m_cache) {
            const QJsonObject retention =
                m_cache->visibleDecodeRetentionPolicySnapshot(QDateTime::currentMSecsSinceEpoch());
            debugLines << QStringLiteral("cache pending=%1 keep=%2 reason=%3")
                              .arg(m_cache->pendingVisibleRequestCount())
                              .arg(retention.value(QStringLiteral("effective_keep_frames")).toInt())
                              .arg(retention.value(QStringLiteral("reason")).toString());
            debugLines << QStringLiteral("request exact=%1 displayable=%2 decision=%3")
                              .arg(m_lastVisibleRequestExactCached ? QStringLiteral("yes") : QStringLiteral("no"))
                              .arg(m_lastVisibleRequestDisplayableCached ? QStringLiteral("yes") : QStringLiteral("no"))
                              .arg(m_lastVisibleRequestDecision);
        }
        if (m_playbackPipeline) {
            debugLines << QStringLiteral("playback pending=%1 buffered=%2")
                              .arg(m_playbackPipeline->pendingVisibleRequestCount())
                              .arg(m_playbackPipeline->bufferedFrameCount());
        }
        m_interaction.temporalDebugOverlayText = debugLines.join(QStringLiteral(" | "));
    } else {
        m_interaction.temporalDebugOverlayText.clear();
    }
    m_frameStatusExactCount = exactCount;
    m_frameStatusApproxCount = approxCount;
    m_frameStatusMissingCount = missingCount;
    m_frameStatusHardwareCount = hardwareCount;
    m_frameStatusCpuCount = cpuCount;
    recordPlaybackSmoothnessSample(exactCount, approxCount, missingCount, maxFrameLag);
    refreshFacestreamOverlays();
    m_lastFrameStatusRefreshMs = refreshTimer.elapsed();
    m_maxFrameStatusRefreshMs = qMax(m_maxFrameStatusRefreshMs, m_lastFrameStatusRefreshMs);
    ++m_frameStatusRefreshCount;
    if (!m_interaction.playing &&
        missingCount > 0 &&
        !statuses.isEmpty() &&
        m_cache &&
        m_cache->pendingVisibleRequestCount() == 0) {
        queueFrameStatusRefresh(true);
    }
    if (m_interaction.playing && m_lastFrameStatusRefreshMs >= 16) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (now - m_lastFrameStatusRefreshWarnAtMs >= 1000) {
            m_lastFrameStatusRefreshWarnAtMs = now;
            qWarning().noquote()
                << QStringLiteral("[PREVIEW WARN] frame status refresh slow: elapsed_ms=%1 statuses=%2 exact=%3 approx=%4 missing=%5 max_frame_lag=%6")
                       .arg(m_lastFrameStatusRefreshMs)
                       .arg(statuses.size())
                       .arg(exactCount)
                       .arg(approxCount)
                       .arg(missingCount)
                       .arg(static_cast<qint64>(maxFrameLag));
        }
    }
}


bool VulkanPreviewSurface::preparePlaybackAdvance(int64_t targetFrame)
{
    return preparePlaybackAdvanceSample(frameToSamples(targetFrame));
}

bool VulkanPreviewSurface::preparePlaybackAdvanceSample(int64_t targetSample)
{
    ensureFramePipeline();
    if (!m_cache || !m_playbackPipeline) {
        return false;
    }
    const qreal transportFramePosition = samplesToFramePosition(targetSample);
    const qreal visualFramePosition = playbackVisualTimelineFramePosition(
        transportFramePosition, m_interaction.playbackTiming);
    const PlaybackFrameCrossfade frameCrossfade =
        playbackFrameCrossfadeAtTimelineFrame(
            transportFramePosition, m_interaction.playbackTiming);
    const qreal primaryMediaFramePosition =
        frameCrossfade.active && frameCrossfade.primaryTimelineFrame >= 0
            ? static_cast<qreal>(frameCrossfade.primaryTimelineFrame)
            : visualFramePosition;
    const int64_t primaryMediaSample =
        framePositionToSamples(primaryMediaFramePosition);
    m_playbackPipeline->setPlaybackActive(true);
    m_playbackPipeline->setPlayheadSample(primaryMediaSample);

    const bool targetIsCurrentPresentationSample = targetSample == m_interaction.currentSample;
    bool ready = true;
    for (const TimelineClip& clip : m_interaction.clips) {
        if (clip.clipRole == ClipRole::MaskMatte ||
            !directVulkanPreviewUsesDecodedSource(clip)) {
            continue;
        }
        const bool crossfadeMediaClip =
            clipShouldApplySpeechFilterFrameCrossfade(clip) &&
            frameCrossfade.active;
        const int64_t clipSample = crossfadeMediaClip
            ? primaryMediaSample
            : framePositionToSamples(visualFramePosition);
        if (!clipContributesVisualMedia(
                clip, m_interaction.clips, m_interaction.tracks,
                &m_clipParentChildRelationships) ||
            !isSampleWithinClip(clip, clipSample)) {
            continue;
        }
        const int64_t localFrame = clip.mediaType == ClipMediaType::Image
            ? 0
            : sourceFrameForSample(clip, clipSample);
        const bool targetDisplayable =
            !m_playbackPipeline->getFrame(clip.id, localFrame).isNull();
        if (!targetDisplayable) {
            if (targetIsCurrentPresentationSample) {
                ready = false;
            }
            continue;
        }
    }
    return ready;
}

bool VulkanPreviewSurface::hasPlaybackLookaheadBuffered(int futureFrames) const
{
    if (futureFrames < 0) {
        return true;
    }
    if (!m_playbackPipeline) {
        return false;
    }

    for (int offset = 0; offset <= futureFrames; ++offset) {
        const int64_t samplePosition = m_interaction.currentSample + frameToSamples(offset);
        const qreal framePosition = samplesToFramePosition(samplePosition);
        const qreal visualFramePosition =
            playbackVisualTimelineFramePosition(framePosition, m_interaction.playbackTiming);
        const int64_t visualSample = framePositionToSamples(visualFramePosition);
        const PlaybackFrameCrossfade frameCrossfade =
            playbackFrameCrossfadeAtTimelineFrame(
                framePosition, m_interaction.playbackTiming);
        const qreal primaryMediaFramePosition =
            frameCrossfade.active && frameCrossfade.primaryTimelineFrame >= 0
                ? static_cast<qreal>(frameCrossfade.primaryTimelineFrame)
                : visualFramePosition;
        const int64_t primaryMediaSample =
            framePositionToSamples(primaryMediaFramePosition);
        for (const TimelineClip& clip : m_interaction.clips) {
            if (clip.clipRole == ClipRole::MaskMatte ||
                !directVulkanPreviewUsesDecodedSource(clip)) {
                continue;
            }
            const bool crossfadeMediaClip =
                clipShouldApplySpeechFilterFrameCrossfade(clip) &&
                frameCrossfade.active;
            const qreal clipFramePosition = crossfadeMediaClip
                ? primaryMediaFramePosition
                : visualFramePosition;
            const int64_t clipSample = crossfadeMediaClip
                ? primaryMediaSample
                : visualSample;
            const bool visibleSource = visualClipActiveAtSample(
                clip,
                m_interaction.tracks,
                clipSample,
                clipFramePosition,
                m_bypassGrading);
            const bool childMediaProvider =
                m_clipParentChildRelationships.hasVisibleChild(
                    clip, m_interaction.clips, m_interaction.tracks) &&
                isSampleWithinClip(clip, clipSample);
            if (!visibleSource && !childMediaProvider) {
                continue;
            }
            const int64_t localFrame = clip.mediaType == ClipMediaType::Image
                ? 0
                : sourceFrameForSample(clip, clipSample);
            if (m_playbackPipeline->getFrame(clip.id, localFrame).isNull()) {
                return false;
            }
        }
    }

    return true;
}

bool VulkanPreviewSurface::currentPlaybackFrameReadyForStart() const
{
    const qreal visualFramePosition =
        playbackVisualTimelineFramePosition(m_interaction.currentFramePosition,
                                            m_interaction.playbackTiming);
    const int64_t visualSample = framePositionToSamples(visualFramePosition);
    const PlaybackFrameCrossfade frameCrossfade =
        playbackFrameCrossfadeAtTimelineFrame(
            m_interaction.currentFramePosition,
            m_interaction.playbackTiming);
    const qreal primaryMediaFramePosition =
        frameCrossfade.active && frameCrossfade.primaryTimelineFrame >= 0
            ? static_cast<qreal>(frameCrossfade.primaryTimelineFrame)
            : visualFramePosition;
    const int64_t primaryMediaSample =
        framePositionToSamples(primaryMediaFramePosition);
    for (const TimelineClip& clip : m_interaction.clips) {
        if (clip.clipRole == ClipRole::MaskMatte ||
            !directVulkanPreviewUsesDecodedSource(clip)) {
            continue;
        }
        const bool crossfadeMediaClip =
            clipShouldApplySpeechFilterFrameCrossfade(clip) &&
            frameCrossfade.active;
        const qreal clipFramePosition = crossfadeMediaClip
            ? primaryMediaFramePosition
            : visualFramePosition;
        const int64_t clipSample = crossfadeMediaClip
            ? primaryMediaSample
            : visualSample;
        const bool visibleSource = visualClipActiveAtSample(
            clip,
            m_interaction.tracks,
            clipSample,
            clipFramePosition,
            m_bypassGrading);
        const bool childMediaProvider =
            m_clipParentChildRelationships.hasVisibleChild(
                clip, m_interaction.clips, m_interaction.tracks) &&
            isSampleWithinClip(clip, clipSample);
        if (!visibleSource && !childMediaProvider) {
            continue;
        }

        const int64_t localFrame = clip.mediaType == ClipMediaType::Image
            ? 0
            : sourceFrameForSample(clip, clipSample);
        if (m_playbackPipeline &&
            !m_playbackPipeline->getFrame(clip.id, localFrame).isNull()) {
            continue;
        }

        bool presentedExactFrame = false;
        for (const VulkanPreviewClipFrameStatus& status : m_interaction.vulkanFrameStatuses) {
            if (status.clipId != clip.id || !status.active || !status.hasFrame) {
                continue;
            }
            if (status.exact || status.presentedSourceFrame == localFrame) {
                presentedExactFrame = true;
                break;
            }
        }
        if (!presentedExactFrame) {
            return false;
        }
    }
    return true;
}

bool VulkanPreviewSurface::warmPlaybackLookahead(int futureFrames, int timeoutMs)
{
    if (futureFrames <= 0) {
        return true;
    }
    ensureFramePipeline();
    if (!m_playbackPipeline) {
        return false;
    }
    m_playbackPipeline->setPlaybackActive(true);
    m_playbackPipeline->setPlayheadSample(m_interaction.currentSample);
    const int cappedFutureFrames = qMin(futureFrames, effectivePlaybackLookaheadFrames());
    m_playbackPipeline->requestFramesForSample(
        m_interaction.currentSample,
        [this]() {
            if (!m_pipelineOwner) {
                return;
            }
            QMetaObject::invokeMethod(
                m_pipelineOwner.get(),
                [this]() {
                    queueFrameStatusRefresh(false);
                },
                Qt::QueuedConnection);
        });
    const int overlayWarmupTimeoutMs = qBound(25, timeoutMs / 3, 250);
    const bool overlayLookaheadReady =
        warmFacestreamOverlayLookahead(cappedFutureFrames, overlayWarmupTimeoutMs);
    if (!overlayLookaheadReady) {
        qInfo().noquote()
            << QStringLiteral("[PREVIEW] speaker-track overlay warmup deferred some buckets: future_frames=%1 timeout_ms=%2")
                   .arg(cappedFutureFrames)
                   .arg(overlayWarmupTimeoutMs);
    }
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        if (hasPlaybackLookaheadBuffered(cappedFutureFrames) ||
            currentPlaybackFrameReadyForStart()) {
            return true;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 8);
        QThread::msleep(8);
    }
    const bool ready = hasPlaybackLookaheadBuffered(cappedFutureFrames) ||
                       currentPlaybackFrameReadyForStart();
    if (!ready) {
        m_playbackPipeline->setPlaybackActive(false);
    }
    return ready;
}

QImage VulkanPreviewSurface::latestPresentedFrameImageForClip(const QString& clipId) const
{
    if (clipId.isEmpty()) {
        return QImage();
    }

    QString mediaOwnerClipId = clipId;
    const auto clipIt = std::find_if(
        m_interaction.clips.cbegin(),
        m_interaction.clips.cend(),
        [&clipId](const TimelineClip& clip) { return clip.id == clipId; });
    if (clipIt != m_interaction.clips.cend()) {
        const TimelineClip* mediaOwner =
            clipSelectionContext(&*clipIt, m_interaction.clips).owner();
        if (mediaOwner) {
            mediaOwnerClipId = mediaOwner->id;
        }
    }

    const editor::FrameHandle frame =
        m_lastPresentedFrameByClip.value(mediaOwnerClipId);
    if (frame.hasCpuImage()) {
        return frame.cpuImage();
    }
    return render_detail::frameHandleToCpuImage(frame);
}

QVector<PreviewSurface::PipelineStageSnapshot> VulkanPreviewSurface::livePipelineSnapshots() const
{
    QVector<PipelineStageSnapshot> snapshots;
    QImage previewImage;
    const QImage decoderDiagnosticImage;
    const QJsonObject presenterSnapshot = m_presenter ? m_presenter->profilingSnapshot() : QJsonObject{};
    if (m_presenter) {
        m_presenter->requestPipelineTapReadback();
        previewImage = m_presenter->latestPipelineTapImage();
    }
    auto playbackCounterForLabel = [this, &presenterSnapshot](const QString& label) -> QJsonObject {
        if (label == QStringLiteral("01 Timeline Input")) {
            return editor::playbackStageMetricToJson(m_timelineInputStageMetric, QStringLiteral("preview"));
        }
        if (label == QStringLiteral("02 Source Mapping")) {
            return editor::playbackStageMetricToJson(m_sourceMappingStageMetric, QStringLiteral("preview"));
        }
        if (label == QStringLiteral("03 Cache Lookup")) {
            return editor::playbackStageMetricToJson(m_cacheLookupStageMetric, QStringLiteral("preview"));
        }
        if (label == QStringLiteral("04 Decoder Output")) {
            return editor::playbackStageMetricToJson(m_decoderOutputStageMetric, QStringLiteral("preview"));
        }
        if (label == QStringLiteral("05 Hardware Handoff")) {
            return presenterSnapshot.value(QStringLiteral("playback_pipeline_stages"))
                .toObject()
                .value(QStringLiteral("gpu_handoff"))
                .toObject();
        }
        if (label == QStringLiteral("06 Frame Selection")) {
            return editor::playbackStageMetricToJson(m_frameSelectionStageMetric, QStringLiteral("preview"));
        }
        if (label == QStringLiteral("07 Corrections / Mask")) {
            return editor::playbackStageMetricToJson(m_correctionsMaskStageMetric, QStringLiteral("preview"));
        }
        if (label == QStringLiteral("08 Effects Evaluation")) {
            return editor::playbackStageMetricToJson(m_effectsEvalStageMetric, QStringLiteral("preview"));
        }
        if (label == QStringLiteral("09 Grading Shader Output")) {
            return editor::playbackStageMetricToJson(m_gradingShaderStageMetric, QStringLiteral("preview"));
        }
        if (label == QStringLiteral("10 Transform")) {
            return editor::playbackStageMetricToJson(m_transformStageMetric, QStringLiteral("preview"));
        }
        if (label == QStringLiteral("11 Vulkan Composite")) {
            return presenterSnapshot.value(QStringLiteral("playback_pipeline_stages"))
                .toObject()
                .value(QStringLiteral("command_recording"))
                .toObject();
        }
        if (label == QStringLiteral("12 FaceDetections Overlay")) {
            return editor::playbackStageMetricToJson(m_overlayPrepStageMetric, QStringLiteral("preview"));
        }
        if (label == QStringLiteral("15 Presented Surface")) {
            return presenterSnapshot.value(QStringLiteral("playback_pipeline_stages"))
                .toObject()
                .value(QStringLiteral("presentation"))
                .toObject();
        }
        return QJsonObject{};
    };
    auto decoderStageImage = [](const VulkanPreviewClipFrameStatus& status) {
        return QImage();
    };
    auto addStage = [&snapshots, &playbackCounterForLabel](const QString& label,
                                 const QString& detail,
                                 const QImage& image,
                                 const QString& kind,
                                 bool exact,
                                 bool active,
                                 const QString& state = QString(),
                                 const QJsonObject& facts = QJsonObject{}) {
        QJsonObject nextFacts = facts;
        const QJsonObject counter = playbackCounterForLabel(label);
        QString nextDetail = detail;
        if (!counter.isEmpty()) {
            nextFacts.insert(QStringLiteral("playback_counter"), counter);
            nextDetail += QStringLiteral(" | count %1 miss %2")
                              .arg(counter.value(QStringLiteral("attempts")).toInteger(0))
                              .arg(counter.value(QStringLiteral("source_unavailable")).toInteger(0));
        }
        snapshots.push_back(PipelineStageSnapshot{label, nextDetail, image, kind, exact, active, state, nextFacts});
    };

    addStage(QStringLiteral("00 Preview State"),
             QStringLiteral("%1 | timeline frame %2 | sample %3 | clips %4")
                 .arg(backendName())
                 .arg(m_interaction.currentFrame)
                 .arg(m_interaction.currentSample)
                 .arg(m_interaction.clipCount),
             QImage(),
             QStringLiteral("surface"),
             true,
             true);

    const int cachePendingVisible = m_cache ? m_cache->pendingVisibleRequestCount() : 0;
    const int playbackPendingVisible =
        m_playbackPipeline ? m_playbackPipeline->pendingVisibleRequestCount() : 0;
    const qint64 textureDraws =
        static_cast<qint64>(presenterSnapshot.value(QStringLiteral("texture_draw_count")).toDouble());
    const qint64 fallbackDraws =
        static_cast<qint64>(presenterSnapshot.value(QStringLiteral("clear_fallback_draw_count")).toDouble());
    const qint64 explicitFailureDraws =
        static_cast<qint64>(presenterSnapshot.value(QStringLiteral("explicit_failure_draw_count")).toDouble());
    const qint64 handoffAttempts =
        static_cast<qint64>(presenterSnapshot.value(QStringLiteral("handoff_attempts")).toDouble());
    const qint64 handoffSuccesses =
        static_cast<qint64>(presenterSnapshot.value(QStringLiteral("handoff_successes")).toDouble());
    const qint64 sampledImages =
        static_cast<qint64>(presenterSnapshot.value(QStringLiteral("sampled_image_ready_count")).toDouble());

    for (const VulkanPreviewClipFrameStatus& status : m_interaction.vulkanFrameStatuses) {
        const TimelineClip* clip = nullptr;
        for (const TimelineClip& candidate : m_interaction.clips) {
            if (candidate.id == status.clipId) {
                clip = &candidate;
                break;
            }
        }
        const QString clipLabel = status.label.isEmpty() ? status.clipId : status.label;
        const bool decodedPayload = status.requiresDecodedFrame();
        const bool renderPayloadReady = status.renderPayloadReady();
        const bool renderPayloadExact = status.renderPayloadExact();
        const qint64 frameLag = decodedPayload && status.hasFrame
                                    ? qMax<qint64>(0, status.requestedSourceFrame - status.presentedSourceFrame)
                                    : -1;
        const QString exactState = renderPayloadExact
                                       ? QStringLiteral("ready")
                                       : (renderPayloadReady
                                              ? QStringLiteral("failure_approximate")
                                              : QStringLiteral("failure_missing"));
        addStage(QStringLiteral("01 Timeline Input"),
                 clip ? QStringLiteral("%1 | %2 | %3 | timeline %4-%5")
                            .arg(clipLabel,
                                 clipMediaTypeLabel(clip->mediaType),
                                 mediaSourceKindLabel(clip->sourceKind))
                            .arg(clip->startFrame)
                            .arg(clip->startFrame + qMax<int64_t>(0, clip->durationFrames - 1))
                      : QStringLiteral("%1 | active status").arg(clipLabel),
                 QImage(),
                 QStringLiteral("timeline"),
                 true,
                 status.active,
                 status.active ? QStringLiteral("ready") : QStringLiteral("waiting"),
                 QJsonObject{
                     {QStringLiteral("clip_id"), status.clipId},
                     {QStringLiteral("active"), status.active},
                     {QStringLiteral("payload_kind"),
                      render_detail::vulkanRenderLayerPayloadKindName(
                          status.payloadKind)}
                 });
        if (decodedPayload) {
        addStage(QStringLiteral("02 Source Mapping"),
                 clip ? QStringLiteral("sample %1 -> source frame %2 | source in %3 | sync markers %4")
                            .arg(m_interaction.currentSample)
                            .arg(status.requestedSourceFrame)
                            .arg(clip->sourceInFrame)
                            .arg(m_interaction.renderSyncMarkers.size())
                      : QStringLiteral("source frame %1").arg(status.requestedSourceFrame),
                 QImage(),
                 QStringLiteral("mapping"),
                 true,
                 status.active,
                 QStringLiteral("ready"),
                 QJsonObject{
                     {QStringLiteral("requested_source_frame"), static_cast<qint64>(status.requestedSourceFrame)},
                     {QStringLiteral("current_sample"), static_cast<qint64>(m_interaction.currentSample)},
                     {QStringLiteral("sync_marker_count"), m_interaction.renderSyncMarkers.size()}
                 });
        addStage(QStringLiteral("03 Frame Source Lookup"),
                 QStringLiteral("exact frame %1 | selected frame %2 | playback pending %3 | cache pending %4")
                     .arg(status.exactFrameAvailable ? QStringLiteral("yes") : QStringLiteral("no"))
                     .arg(status.selectedFrameAvailable ? QStringLiteral("yes") : QStringLiteral("no"))
                     .arg(playbackPendingVisible)
                     .arg(cachePendingVisible),
                 QImage(),
                 QStringLiteral("selection"),
                 status.exact,
                 status.active,
                 status.exactFrameAvailable ? QStringLiteral("ready")
                                            : (status.selectedFrameAvailable ? QStringLiteral("failure_approximate")
                                                                             : QStringLiteral("blocked")),
                 QJsonObject{
                     {QStringLiteral("exact_frame_available"), status.exactFrameAvailable},
                     {QStringLiteral("selected_frame_available"), status.selectedFrameAvailable},
                     {QStringLiteral("up_to_date"), status.upToDate},
                     {QStringLiteral("current_frame_failure"), status.currentFrameFailure},
	                     {QStringLiteral("frame_selection"), status.frameSelection},
	                     {QStringLiteral("playback_pending_visible_requests"), playbackPendingVisible},
	                     {QStringLiteral("pending_visible_requests"), cachePendingVisible},
	                     {QStringLiteral("frame_lag"), frameLag}
	                 });
        addStage(QStringLiteral("04 Decoder Output"),
                 QStringLiteral("presented frame %1 | %2 | size %3x%4 | exact frame %5")
                     .arg(status.presentedSourceFrame)
                     .arg(status.decodePath)
                     .arg(status.frameSize.width())
                     .arg(status.frameSize.height())
                     .arg(status.exactFrameAvailable ? QStringLiteral("yes") : QStringLiteral("no")),
                 decoderStageImage(status),
                 QStringLiteral("decoder"),
                 status.exact,
                 status.hasFrame,
                 exactState,
                 QJsonObject{
                     {QStringLiteral("decode_path"), status.decodePath},
                     {QStringLiteral("frame_selection"), status.frameSelection},
                     {QStringLiteral("up_to_date"), status.upToDate},
                     {QStringLiteral("current_frame_failure"), status.currentFrameFailure},
                     {QStringLiteral("requested_source_frame"), static_cast<qint64>(status.requestedSourceFrame)},
                     {QStringLiteral("presented_source_frame"), static_cast<qint64>(status.presentedSourceFrame)},
                     {QStringLiteral("frame_lag"), frameLag},
                     {QStringLiteral("hardware_frame"), status.hardwareFrame},
                     {QStringLiteral("gpu_texture"), status.gpuTexture},
                     {QStringLiteral("cpu_image"), status.cpuImage},
                     {QStringLiteral("thumbnail_source"), status.frame.hasCpuImage()
                          ? QStringLiteral("cpu_frame")
                          : (decoderDiagnosticImage.isNull()
                                 ? QStringLiteral("pending_decoder_gpu_readback")
                                 : QStringLiteral("decoder_gpu_readback"))}
                 });
        addStage(QStringLiteral("05 Hardware Handoff"),
                 QStringLiteral("mode %1 | upload %2 ms | probe %3 | error %4")
                     .arg(presenterSnapshot.value(QStringLiteral("last_handoff_mode")).toString(status.decodePath))
                     .arg(presenterSnapshot.value(QStringLiteral("last_handoff_upload_ms")).toDouble())
                     .arg(presenterSnapshot.value(QStringLiteral("last_handoff_probe_path")).toString())
                     .arg(presenterSnapshot.value(QStringLiteral("last_handoff_error")).toString(QStringLiteral("none"))),
                 decoderStageImage(status),
                 QStringLiteral("decoder"),
                 status.exact,
                 status.hasFrame,
                 presenterSnapshot.value(QStringLiteral("last_handoff_error")).toString().isEmpty()
                     ? (handoffSuccesses > 0 ? QStringLiteral("ready") : QStringLiteral("waiting"))
                     : QStringLiteral("error"),
                 QJsonObject{
                     {QStringLiteral("handoff_attempted"), handoffAttempts > 0},
                     {QStringLiteral("handoff_attempts"), handoffAttempts},
                     {QStringLiteral("handoff_successes"), handoffSuccesses},
                     {QStringLiteral("handoff_failures"), static_cast<qint64>(presenterSnapshot.value(QStringLiteral("handoff_failures")).toDouble())},
                     {QStringLiteral("last_handoff_mode"), presenterSnapshot.value(QStringLiteral("last_handoff_mode")).toString()},
                     {QStringLiteral("last_handoff_error"), presenterSnapshot.value(QStringLiteral("last_handoff_error")).toString()},
                     {QStringLiteral("last_handoff_probe_path"), presenterSnapshot.value(QStringLiteral("last_handoff_probe_path")).toString()},
                     {QStringLiteral("sampled_frame_ready"), sampledImages > 0},
                     {QStringLiteral("thumbnail_source"), status.frame.hasCpuImage()
                          ? QStringLiteral("cpu_frame")
                          : (decoderDiagnosticImage.isNull()
                                 ? QStringLiteral("pending_decoder_gpu_readback")
                                 : QStringLiteral("decoder_gpu_readback"))}
                 });
        addStage(QStringLiteral("06 Frame Selection"),
                 QStringLiteral("selected %1 | exact %2 | missing %3")
                     .arg(status.selectedFrameAvailable ? QStringLiteral("yes") : QStringLiteral("no"))
                     .arg(status.exact ? QStringLiteral("yes") : QStringLiteral("no"))
                     .arg(status.missingReason.isEmpty() ? QStringLiteral("no") : status.missingReason),
                 decoderStageImage(status),
                 QStringLiteral("selection"),
                 status.exact,
                 status.hasFrame,
                 exactState,
                 QJsonObject{
                     {QStringLiteral("selected"), status.selectedFrameAvailable},
                     {QStringLiteral("exact"), status.exact},
                     {QStringLiteral("up_to_date"), status.upToDate},
                     {QStringLiteral("current_frame_failure"), status.currentFrameFailure},
                     {QStringLiteral("stale_frame_rejected"), status.staleFrameRejected},
                     {QStringLiteral("missing_reason"), status.missingReason},
                     {QStringLiteral("draw_suppressed"), status.drawSuppressed},
                     {QStringLiteral("thumbnail_source"), status.frame.hasCpuImage()
                          ? QStringLiteral("cpu_frame")
                          : (decoderDiagnosticImage.isNull()
                                 ? QStringLiteral("pending_decoder_gpu_readback")
                                 : QStringLiteral("decoder_gpu_readback"))}
                 });
        } else {
            addStage(QStringLiteral("02 Generated Draw Input"),
                     QStringLiteral("Vulkan title packets %1 | frame %2 | bounds %3x%4")
                         .arg(status.textInputs.title3D.size())
                         .arg(status.visualTimelineFramePosition)
                         .arg(status.targetRect.width())
                         .arg(status.targetRect.height()),
                     QImage(),
                     QStringLiteral("generated_text"),
                     renderPayloadExact,
                     renderPayloadReady,
                     renderPayloadReady ? QStringLiteral("ready")
                                        : QStringLiteral("blocked"),
                     QJsonObject{
                         {QStringLiteral("payload_kind"),
                          render_detail::vulkanRenderLayerPayloadKindName(
                              status.payloadKind)},
                         {QStringLiteral("generated_draw_count"),
                          status.textInputs.title3D.size()},
                         {QStringLiteral("render_payload_ready"),
                          renderPayloadReady},
                         {QStringLiteral("draw_suppressed"),
                          status.drawSuppressed}
                     });
        }
        addStage(QStringLiteral("07 Corrections / Mask"),
                 QStringLiteral("polygons %1 | applied %2 | supported %3 | feather %4 gamma %5")
                     .arg(status.correctionPolygonCount)
                     .arg(status.correctionsApplied ? QStringLiteral("yes") : QStringLiteral("no"))
                     .arg(status.correctionsSupported ? QStringLiteral("yes") : QStringLiteral("no"))
                     .arg(status.maskFeather)
                     .arg(status.maskFeatherGamma),
                 status.correctionsApplied ? decoderStageImage(status) : QImage(),
                 QStringLiteral("mask"),
                 renderPayloadExact,
                 renderPayloadReady && decodedPayload,
                 !decodedPayload
                     ? QStringLiteral("not_applicable")
                     : (status.correctionPolygonCount == 0 || status.correctionsSupported
                            ? QStringLiteral("ready")
                            : QStringLiteral("blocked")),
                 QJsonObject{
                     {QStringLiteral("correction_polygon_count"), status.correctionPolygonCount},
                     {QStringLiteral("corrections_applied"), status.correctionsApplied},
                     {QStringLiteral("corrections_supported"), status.correctionsSupported},
                     {QStringLiteral("thumbnail_source"), status.correctionsApplied
                          ? (status.frame.hasCpuImage()
                                 ? QStringLiteral("cpu_frame")
                                 : (decoderDiagnosticImage.isNull()
                                        ? QStringLiteral("pending_decoder_gpu_readback")
                                        : QStringLiteral("decoder_gpu_readback")))
                          : QStringLiteral("not_applicable")}
                 });
        addStage(QStringLiteral("08 Effects Evaluation"),
                 QStringLiteral("%1 | opacity %2 | bypass grading %3 | curve LUT %4")
                     .arg(status.effectsPath)
                     .arg(status.grading.opacity)
                     .arg(status.gradingBypassed ? QStringLiteral("yes") : QStringLiteral("no"))
                     .arg(status.gradePayload.curveLutApplied
                              ? QStringLiteral("yes")
                              : QStringLiteral("no")),
                 previewImage,
                 QStringLiteral("effects"),
                 true,
                 status.active,
                 QStringLiteral("ready"),
                 QJsonObject{
                     {QStringLiteral("effects_path"), status.effectsPath},
                     {QStringLiteral("opacity"), status.grading.opacity},
                     {QStringLiteral("grading_bypassed"), status.gradingBypassed},
                     {QStringLiteral("curve_lut_applied"),
                      status.gradePayload.curveLutApplied},
                     {QStringLiteral("thumbnail_source"), previewImage.isNull()
                          ? QStringLiteral("pending_gpu_diagnostic_readback")
                          : QStringLiteral("gpu_diagnostic_readback")}
                 });
        addStage(QStringLiteral("09 Grading Shader Output"),
                 QStringLiteral("active %1 | brightness %2 | contrast %3 | saturation %4 | unsupported %5")
                     .arg(status.gradingShaderActive ? QStringLiteral("yes") : QStringLiteral("no"))
                     .arg(status.grading.brightness)
                     .arg(status.grading.contrast)
                     .arg(status.grading.saturation)
                     .arg(presenterSnapshot.value(QStringLiteral("last_unsupported_effect")).toString(QStringLiteral("none"))),
                 previewImage,
                 QStringLiteral("shader"),
                 renderPayloadExact,
                 renderPayloadReady,
                 presenterSnapshot.value(QStringLiteral("last_unsupported_effect")).toString().isEmpty()
                     ? QStringLiteral("ready")
                     : QStringLiteral("blocked"),
                 QJsonObject{
                     {QStringLiteral("grading_shader_active"), status.gradingShaderActive},
                     {QStringLiteral("last_unsupported_effect"), presenterSnapshot.value(QStringLiteral("last_unsupported_effect")).toString()},
                     {QStringLiteral("thumbnail_source"), previewImage.isNull()
                          ? QStringLiteral("pending_gpu_diagnostic_readback")
                          : QStringLiteral("gpu_diagnostic_readback")}
                 });
        addStage(QStringLiteral("10 Transform"),
                 QStringLiteral("translate %1,%2 | scale %3,%4 | rotate %5 | target %6")
                     .arg(status.transform.translationX)
                     .arg(status.transform.translationY)
                     .arg(status.transform.scaleX)
                     .arg(status.transform.scaleY)
                     .arg(status.transform.rotation)
                     .arg(presenterSnapshot.value(QStringLiteral("last_target_rect")).toString()),
                 previewImage,
                 QStringLiteral("transform"),
                 true,
                 status.active,
                 QStringLiteral("ready"),
                 QJsonObject{
                     {QStringLiteral("target_rect"), presenterSnapshot.value(QStringLiteral("last_target_rect")).toString()},
                     {QStringLiteral("fitted_rect"), presenterSnapshot.value(QStringLiteral("last_fitted_rect")).toString()},
                     {QStringLiteral("translation_x"), status.transform.translationX},
                     {QStringLiteral("translation_y"), status.transform.translationY},
                     {QStringLiteral("scale_x"), status.transform.scaleX},
                     {QStringLiteral("scale_y"), status.transform.scaleY},
                     {QStringLiteral("rotation"), status.transform.rotation},
                     {QStringLiteral("speaker_framing_enabled"), status.speakerFramingEnabled},
                     {QStringLiteral("speaker_framing_dynamic"), status.speakerFramingDynamic},
                     {QStringLiteral("speaker_framing_keyframe_count"), status.speakerFramingKeyframeCount},
                     {QStringLiteral("speaker_framing_target_keyframe_count"), status.speakerFramingTargetKeyframeCount},
                     {QStringLiteral("speaker_framing_enabled_keyframe_count"), status.speakerFramingEnabledKeyframeCount},
                     {QStringLiteral("speaker_framing_center_smoothing_frames"), status.speakerFramingCenterSmoothingFrames},
                     {QStringLiteral("speaker_framing_zoom_smoothing_frames"), status.speakerFramingZoomSmoothingFrames},
                     {QStringLiteral("speaker_framing_smoothing_mode"), status.speakerFramingSmoothingMode},
                     {QStringLiteral("speaker_framing_center_smoothing_strength"), status.speakerFramingCenterSmoothingStrength},
                     {QStringLiteral("speaker_framing_zoom_smoothing_strength"), status.speakerFramingZoomSmoothingStrength},
                     {QStringLiteral("speaker_framing_target_x"), status.speakerFramingTargetX},
                     {QStringLiteral("speaker_framing_target_y"), status.speakerFramingTargetY},
                     {QStringLiteral("speaker_framing_target_box"), status.speakerFramingTargetBox},
                     {QStringLiteral("thumbnail_source"), previewImage.isNull()
                          ? QStringLiteral("pending_gpu_diagnostic_readback")
                          : QStringLiteral("gpu_diagnostic_readback")}
                 });
        addStage(QStringLiteral("11 Vulkan Composite"),
                 QStringLiteral("payload %1 | handoff %2 | upload %3 ms | texture draws %4 | title draws %5 | fallback draws %6")
                     .arg(render_detail::vulkanRenderLayerPayloadKindName(
                         status.payloadKind))
                     .arg(decodedPayload
                              ? presenterSnapshot.value(QStringLiteral("last_handoff_mode")).toString(status.decodePath)
                              : QStringLiteral("not_applicable"))
                     .arg(presenterSnapshot.value(QStringLiteral("last_handoff_upload_ms")).toDouble())
                     .arg(textureDraws)
                     .arg(presenterSnapshot.value(QStringLiteral("title_drawn_count")).toInt())
                     .arg(fallbackDraws),
                 previewImage,
                 QStringLiteral("composite"),
                 renderPayloadExact,
                 renderPayloadReady,
                 (decodedPayload
                      ? sampledImages > 0 && textureDraws > 0
                      : presenterSnapshot.value(QStringLiteral("title_drawn_count")).toInt() > 0)
                     ? (status.currentFrameFailure ? QStringLiteral("failure_approximate")
                                                   : QStringLiteral("ready"))
                     : (explicitFailureDraws > 0 ? QStringLiteral("blocked") : QStringLiteral("waiting")),
                 QJsonObject{
                     {QStringLiteral("sampled_frame_ready"), sampledImages > 0},
                     {QStringLiteral("up_to_date"), status.upToDate},
                     {QStringLiteral("current_frame_failure"), status.currentFrameFailure},
                     {QStringLiteral("texture_draw_count"), textureDraws},
                     {QStringLiteral("active_clip_draw_count"), static_cast<qint64>(presenterSnapshot.value(QStringLiteral("active_clip_draw_count")).toDouble())},
                     {QStringLiteral("clear_fallback_draw_count"), fallbackDraws},
                     {QStringLiteral("fallback_draw_count"), fallbackDraws},
                     {QStringLiteral("explicit_failure_draw_count"), explicitFailureDraws},
                     {QStringLiteral("active_clip_handoff_resource_count"),
                      presenterSnapshot.value(QStringLiteral("active_clip_handoff_resource_count")).toInt()},
                     {QStringLiteral("retired_clip_handoff_resource_count"),
                      presenterSnapshot.value(QStringLiteral("retired_clip_handoff_resource_count")).toInt()},
                     {QStringLiteral("timeline_texture_draw_pipeline"), presenterSnapshot.value(QStringLiteral("timeline_texture_draw_pipeline")).toBool()},
                     {QStringLiteral("frame_lag"), frameLag},
                     {QStringLiteral("thumbnail_source"), previewImage.isNull()
                          ? QStringLiteral("pending_gpu_diagnostic_readback")
                          : QStringLiteral("gpu_diagnostic_readback")}
                 });
        addStage(QStringLiteral("12 FaceDetections Overlay"),
                 QStringLiteral("active overlays %1 | source frame %2")
                     .arg(m_interaction.facedetectionsOverlays.size())
                     .arg(status.presentedSourceFrame),
                 previewImage,
                 QStringLiteral("composite"),
                 true,
                 !m_interaction.facedetectionsOverlays.isEmpty());
    }

    if (snapshots.size() == 1 && !m_interaction.selectedClipId.isEmpty()) {
        const QImage selectedImage;
        snapshots.push_back(PipelineStageSnapshot{
            QStringLiteral("Selected Clip"),
            QStringLiteral("Vulkan path does not materialize CPU preview images"),
            selectedImage,
            QStringLiteral("decoder"),
            false,
            false});
    }

    addStage(QStringLiteral("13 Diagnostic Readback"),
             QStringLiteral("disabled by default | sampled images %1 | failures %2")
                 .arg(static_cast<qint64>(presenterSnapshot.value(QStringLiteral("sampled_image_ready_count")).toDouble()))
                 .arg(static_cast<qint64>(presenterSnapshot.value(QStringLiteral("handoff_failures")).toDouble())),
             previewImage,
             QStringLiteral("surface"),
             true,
             false,
             QStringLiteral("diagnostic_disabled"),
             QJsonObject{
                 {QStringLiteral("readback_opt_in"), true},
                 {QStringLiteral("has_image"), !previewImage.isNull()}
             });

    const qint64 presentedFrameCount =
        static_cast<qint64>(presenterSnapshot.value(QStringLiteral("presented_frames")).toDouble());
    const bool swapchainPresent =
        presenterSnapshot.value(QStringLiteral("swapchain_present")).toBool(false);
    const bool nativeWindowVisible =
        presenterSnapshot.value(QStringLiteral("native_window_visible")).toBool(false);
    const bool presenterFrameReady = swapchainPresent && nativeWindowVisible && presentedFrameCount > 0;
    addStage(QStringLiteral("14 Presented Surface"),
             QStringLiteral("swapchain presenter | final visible frame | presented %1")
                 .arg(presentedFrameCount),
             previewImage,
             QStringLiteral("surface"),
             true,
             presenterFrameReady,
             presenterFrameReady ? QStringLiteral("ready") : QStringLiteral("waiting"),
             QJsonObject{
                 {QStringLiteral("swapchain_present"), swapchainPresent},
                 {QStringLiteral("native_window_visible"), nativeWindowVisible},
                 {QStringLiteral("presented_frames"), presentedFrameCount}
             });

    return snapshots;
}

void VulkanPreviewSurface::setGpuExportPreviewFrame(
    const render_detail::OffscreenVulkanFrame& frame)
{
    if (m_presenter) {
        m_presenter->setGpuExportPreviewFrame(frame);
    }
}

void VulkanPreviewSurface::clearGpuExportPreview()
{
    if (m_presenter) {
        m_presenter->clearGpuExportPreview();
    }
}
