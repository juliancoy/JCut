#include "editor.h"
#include "playback_range_core.h"
#include "audio_source_key.h"
#include "debug_controls.h"
#include "editor_shared_media.h"
#include "playback_clock_coordinator.h"
#include "playback_debug.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QProgressDialog>
#include <QSignalBlocker>
#include <QtConcurrent/QtConcurrentRun>

#include <cmath>
#include <algorithm>

extern "C" {
#include <libavutil/hwcontext.h>
}

namespace editor {

void EditorWindow::advanceFrame()
{
    if (!m_timeline) return;
    editor::accumulatePlaybackStageMetric(&m_playbackClockStageMetric,
                                  1,
                                  0,
                                  0,
                                  QStringLiteral("tick"),
                                  QStringLiteral("advance_frame"));
    const qint64 tickNowMs = nowMs();
    const bool pitchPreservingAudioRequired = needsPitchPreservingPlaybackAudio();
    const bool audioReady =
        !pitchPreservingAudioRequired ||
        (m_audioEngine && m_audioEngine->playbackAudioReadyForFrame(m_timeline->currentFrame()));
    if (pitchPreservingAudioRequired && !audioReady) {
        editor::accumulatePlaybackStageMetric(&m_playbackClockStageMetric,
                                      0,
                                      0,
                                      1,
                                      QStringLiteral("source_unavailable"),
                                      QStringLiteral("retimed_audio_not_ready"));
        requestPlaybackAudioWarmup();
        updatePlaybackStatusOverlay();
    }

    editor::accumulatePlaybackStageMetric(&m_playbackClockStageMetric,
                                  0,
                                  1,
                                  0,
                                  QStringLiteral("monotonic_transport"),
                                  QStringLiteral("system_clock_transport"));
    if (m_lastTimelineAdvanceTickMs <= 0) {
        m_lastTimelineAdvanceTickMs = tickNowMs;
    }
    const qint64 elapsedMs = qMax<qint64>(0, tickNowMs - m_lastTimelineAdvanceTickMs);
    m_lastTimelineAdvanceTickMs = tickNowMs;

    const qreal speed = normalizedPlaybackSpeed(m_playbackSpeed);
    const double elapsedSeconds = static_cast<double>(elapsedMs) / 1000.0;
    m_timelineAdvanceCarrySamples +=
        elapsedSeconds * static_cast<double>(kAudioSampleRate) * static_cast<double>(speed);
    int64_t deltaSamples = static_cast<int64_t>(std::floor(m_timelineAdvanceCarrySamples));
    m_timelineAdvanceCarrySamples -= static_cast<double>(deltaSamples);
    if (deltaSamples <= 0) {
        editor::accumulatePlaybackStageMetric(&m_playbackClockStageMetric,
                                      0,
                                      1,
                                      0,
                                      QStringLiteral("monotonic_transport"),
                                      QStringLiteral("sub_sample_tick"));
        updatePlaybackStatusOverlay();
        return;
    }
    if (!m_playbackLoopEnabled && m_timeline &&
        m_timeline->currentFrame() >= lastPlayableFrame()) {
        stopPlaybackWithReason(QStringLiteral("range_end"));
        return;
    }

    const QVector<ExportRangeSegment> ranges = effectivePlaybackRanges();
    const int64_t currentSample = m_transportTimelineSample;
    bool reachedEnd = false;
    const int64_t nextSample = nextPlaybackSample(currentSample, deltaSamples, ranges, &reachedEnd);
    if (reachedEnd && m_playbackLoopEnabled) {
        const int64_t loopStartFrame =
            ranges.isEmpty() ? 0 : qMax<int64_t>(0, ranges.constFirst().startFrame);
        const int64_t loopStartSample = frameToSamples(loopStartFrame);
        m_timelineAdvanceCarrySamples = 0.0;
        m_lastTimelineAdvanceTickMs = tickNowMs;
        if (m_preview) {
            m_preview->preparePlaybackAdvanceSample(loopStartSample);
        }
        setCurrentPlaybackSample(loopStartSample, true, true);
        return;
    }

    if (m_preview) {
        // Video is a follower of the monotonic transport clock. A decode miss
        // must not abort the clock step or discard fractional carry; the
        // presenter holds the last usable frame while the pipeline catches up.
        const bool videoReady = m_preview->preparePlaybackAdvanceSample(nextSample);
        editor::accumulatePlaybackStageMetric(
            &m_playbackClockStageMetric,
            videoReady ? 1 : 0,
            videoReady ? 0 : 1,
            videoReady ? 0 : 1,
            videoReady ? QStringLiteral("video_ready")
                       : QStringLiteral("video_follower_waiting"),
            videoReady ? QStringLiteral("video_frame_ready")
                       : QStringLiteral("transport_not_blocked"));
    }
    setCurrentPlaybackSample(nextSample, false, true);
    updateAudioDriftRetime();
    if (reachedEnd) {
        stopPlaybackWithReason(QStringLiteral("range_end"));
    }
}

bool EditorWindow::speechFilterPlaybackEnabled() const
{
    return m_speechFilterEnabled;
}

PlaybackTimingContext EditorWindow::speechFilterPlaybackTimingContext(
    const QVector<ExportRangeSegment>& ranges) const
{
    PlaybackTimingContext context;
    context.musicalTempoBpm = m_globalTempoBpm;
    context.musicalOriginFrame = m_globalMusicalOriginFrame;
    context.timelineFps = m_outputFpsSpin
        ? m_outputFpsSpin->value() : static_cast<qreal>(kTimelineFps);
    if (!speechFilterPlaybackEnabled()) {
        return context;
    }
    context.playbackRanges = ranges;
    context.transformRanges = globalTransformPlaybackRanges();
    context.frameTransitionMode = m_speechFilterFrameTransitionMode;
    context.frameCrossfadeEnabled =
        m_speechFilterFrameTransitionMode == PlaybackFrameTransitionMode::Crossfade;
    context.frameCrossfadeFrames = qBound(0, m_speechFilterFrameCrossfadeFrames, 240);
    context.speechFadeMode = m_speechFilterFadeMode;
    context.speechFadeSamples = qMax(0, m_speechFilterFadeSamples);
    context.speechCurveStrength =
        qBound<qreal>(0.25, m_speechFilterCurveStrength, 4.0);
    return context;
}

QVector<ExportRangeSegment> EditorWindow::globalTransformPlaybackRanges() const
{
    if (!m_timeline || !speechFilterPlaybackEnabled()) {
        return {};
    }
    int64_t timelineEndFrame = 0;
    for (const TimelineClip& clip : m_timeline->clips()) {
        timelineEndFrame = qMax<int64_t>(
            timelineEndFrame,
            clip.startFrame + qMax<int64_t>(0, clip.durationFrames - 1));
    }
    if (timelineEndFrame <= 0) {
        return {};
    }
    return m_transcriptEngine.transcriptWordExportRangesDiscrete(
        {ExportRangeSegment{0, timelineEndFrame}},
        audibleTimelineClips(m_timeline->clips(), m_timeline->tracks()),
        m_timeline->renderSyncMarkers(),
        m_transcriptPrependMs,
        m_transcriptPostpendMs,
        0,
        m_transcriptOffsetMs);
}

int64_t EditorWindow::filteredPlaybackSampleForAbsoluteSample(int64_t absoluteSample) const
{
    const QVector<ExportRangeSegment> ranges = effectivePlaybackRanges();
    if (ranges.isEmpty()) return qMax<int64_t>(0, absoluteSample);

    int64_t filteredSample = 0;
    for (const ExportRangeSegment &range : ranges) {
        const int64_t rangeStartSample = frameToSamples(range.startFrame);
        const int64_t rangeEndSampleExclusive = frameToSamples(range.endFrame + 1);
        if (absoluteSample <= rangeStartSample) return filteredSample;
        if (absoluteSample < rangeEndSampleExclusive) return filteredSample + (absoluteSample - rangeStartSample);
        filteredSample += (rangeEndSampleExclusive - rangeStartSample);
    }
    return filteredSample;
}

int64_t EditorWindow::timelineSampleForFilteredPlaybackSample(int64_t filteredSample) const
{
    const QVector<ExportRangeSegment> ranges = effectivePlaybackRanges();
    if (ranges.isEmpty()) {
        return qMax<int64_t>(0, filteredSample);
    }

    int64_t remaining = qMax<int64_t>(0, filteredSample);
    for (const ExportRangeSegment& range : ranges) {
        const int64_t rangeStartSample = frameToSamples(range.startFrame);
        const int64_t rangeEndSampleExclusive = frameToSamples(range.endFrame + 1);
        const int64_t rangeLength = qMax<int64_t>(0, rangeEndSampleExclusive - rangeStartSample);
        if (remaining < rangeLength) {
            return rangeStartSample + remaining;
        }
        remaining -= rangeLength;
    }

    const ExportRangeSegment& last = ranges.constLast();
    return frameToSamples(last.endFrame + 1);
}

int64_t EditorWindow::timelineSampleForAudioFeedbackSample(int64_t audioFeedbackSample) const
{
    const QVector<ExportRangeSegment> ranges = effectivePlaybackRanges();
    return editor::projectAudioFeedbackSampleToTimelineSample(
        audioFeedbackSample,
        m_playbackAudioFeedbackAnchorTimelineSample,
        m_playbackAudioFeedbackAnchorFeedbackSample,
        ranges);
}

QVector<ExportRangeSegment> EditorWindow::effectivePlaybackRanges() const
{
    if (!m_timeline) return {};
    // Timeline/transcript mutation boundaries invalidate this cache explicitly.
    // Playback is a read path: never rebuild the dependency signature (and stat
    // every clip transcript) just to prove that an already-valid cache is valid.
    if (!m_effectivePlaybackRangesCacheSignature.isEmpty()) {
        return m_effectivePlaybackRangesCache;
    }

    QString liveTranscriptPath;
    QJsonDocument liveTranscriptDocument;
    if (m_transcriptTab && m_transcriptTab->activeTranscriptDocumentSnapshot(
            nullptr, &liveTranscriptPath, &liveTranscriptDocument)) {
        m_transcriptEngine.setActiveLiveTranscriptDocument(
            liveTranscriptPath, liveTranscriptDocument);
    } else {
        m_transcriptEngine.clearLiveTranscriptDocuments();
    }
    const QString signature = playbackRangeCacheSignature(false);

    QVector<ExportRangeSegment> ranges = m_timeline->exportRanges();
    if (speechFilterPlaybackEnabled()) {
        ranges = m_transcriptEngine.transcriptWordExportRangesDiscrete(
            ranges,
            audibleTimelineClips(m_timeline->clips(), m_timeline->tracks()),
            m_timeline->renderSyncMarkers(),
            m_transcriptPrependMs,
            m_transcriptPostpendMs,
            0,
            m_transcriptOffsetMs);
    }
    if (ranges.isEmpty()) {
        m_effectivePlaybackRangesCacheSignature = signature;
        m_effectivePlaybackRangesCache.clear();
        return m_effectivePlaybackRangesCache;
    }

    std::sort(ranges.begin(), ranges.end(), [](const ExportRangeSegment& a, const ExportRangeSegment& b) {
        if (a.startFrame != b.startFrame) {
            return a.startFrame < b.startFrame;
        }
        return a.endFrame < b.endFrame;
    });

    QVector<ExportRangeSegment> normalized;
    normalized.reserve(ranges.size());
    for (const ExportRangeSegment& range : ranges) {
        if (range.endFrame < range.startFrame) {
            continue;
        }
        if (normalized.isEmpty()) {
            normalized.push_back(range);
            continue;
        }
        ExportRangeSegment& last = normalized.last();
        if (range.startFrame <= (last.endFrame + 1)) {
            last.endFrame = qMax(last.endFrame, range.endFrame);
        } else {
            normalized.push_back(range);
        }
    }
    m_effectivePlaybackRangesCacheSignature = signature;
    m_effectivePlaybackRangesCache = normalized;
    return m_effectivePlaybackRangesCache;
}

QVector<ExportRangeSegment> EditorWindow::applySpeechFilterToExportRanges(
    const QVector<ExportRangeSegment>& ranges) const
{
    if (!m_timeline || ranges.isEmpty() || !speechFilterPlaybackEnabled()) {
        return ranges;
    }

    return m_transcriptEngine.transcriptWordExportRanges(ranges,
                                                        audibleTimelineClips(m_timeline->clips(), m_timeline->tracks()),
                                                        m_timeline->renderSyncMarkers(),
                                                        m_transcriptPrependMs,
                                                        m_transcriptPostpendMs,
                                                        m_transcriptOffsetMs);
}

QVector<ExportRangeSegment> EditorWindow::effectiveTranscriptNormalizeRanges() const
{
    if (!m_timeline) {
        return {};
    }
    if (!m_effectiveTranscriptNormalizeRangesCacheSignature.isEmpty()) {
        return m_effectiveTranscriptNormalizeRangesCache;
    }

    const int neighborWordRadius = speechFilterPlaybackEnabled() ? 10 : 0;
    const QString signature = playbackRangeCacheSignature(true, neighborWordRadius);

    m_effectiveTranscriptNormalizeRangesCache = m_transcriptEngine.transcriptWordExportRangesDiscrete(
        m_timeline->exportRanges(),
        audibleTimelineClips(m_timeline->clips(), m_timeline->tracks()),
        m_timeline->renderSyncMarkers(),
        m_transcriptPrependMs,
        m_transcriptPostpendMs,
        neighborWordRadius,
        m_transcriptOffsetMs);
    m_effectiveTranscriptNormalizeRangesCacheSignature = signature;
    return m_effectiveTranscriptNormalizeRangesCache;
}

QString EditorWindow::playbackRangeCacheSignature(bool discrete, int neighborWordRadius) const
{
    if (!m_timeline) {
        return QStringLiteral("no_timeline");
    }
    QString signature;
    signature.reserve(512);
    signature += discrete ? QStringLiteral("discrete|") : QStringLiteral("effective|");
    signature += QStringLiteral("speech=%1|pre=%2|post=%3|offset=%4|radius=%5|")
                     .arg(speechFilterPlaybackEnabled() ? 1 : 0)
                     .arg(m_transcriptPrependMs)
                     .arg(m_transcriptPostpendMs)
                     .arg(m_transcriptOffsetMs)
                     .arg(qBound(0, neighborWordRadius, 10));
    for (const ExportRangeSegment& range : m_timeline->exportRanges()) {
        signature += QStringLiteral("range:%1-%2|").arg(range.startFrame).arg(range.endFrame);
    }
    for (const RenderSyncMarker& marker : m_timeline->renderSyncMarkers()) {
        signature += QStringLiteral("marker:%1:%2:%3:%4|")
                         .arg(marker.clipId)
                         .arg(marker.frame)
                         .arg(static_cast<int>(marker.action))
                         .arg(marker.count);
    }
    for (const TimelineClip& clip : m_timeline->clips()) {
        const QString transcriptPath = m_transcriptEngine.transcriptPathForClip(clip);
        signature += QStringLiteral("clip:%1:%2:%3:%4:%5:%6:%7:%8:%9:%10:%11:%12:%13|")
                         .arg(clip.id)
                         .arg(clip.startFrame)
                         .arg(clip.startSubframeSamples)
                         .arg(clip.durationFrames)
                         .arg(clip.sourceInFrame)
                         .arg(clip.sourceInSubframeSamples)
                         .arg(clip.sourceDurationFrames)
                         .arg(clip.playbackRate, 0, 'g', 12)
                         .arg(clip.filePath)
                         .arg(transcriptPath)
                         .arg(clip.audioEnabled ? 1 : 0)
                         .arg(clip.audioSolo ? 1 : 0)
                         .arg(clip.audioGain, 0, 'g', 12);
    }
    for (const TimelineTrack& track : m_timeline->tracks()) {
        signature += QStringLiteral("track-audio:%1:%2:%3:%4|")
                         .arg(track.audioEnabled ? 1 : 0)
                         .arg(track.audioMuted ? 1 : 0)
                         .arg(track.audioSolo ? 1 : 0)
                         .arg(track.audioGain, 0, 'g', 12);
    }
    return signature;
}

void EditorWindow::invalidatePlaybackRangeCaches()
{
    m_effectivePlaybackRangesCacheSignature.clear();
    m_effectivePlaybackRangesCache.clear();
    m_effectiveTranscriptNormalizeRangesCacheSignature.clear();
    m_effectiveTranscriptNormalizeRangesCache.clear();
}

void EditorWindow::scheduleTranscriptNormalizeRangeRefresh(int delayMs)
{
    if (!anyClipTranscriptNormalizeEnabled()) {
        ++m_transcriptNormalizeRefreshGeneration;
        m_transcriptNormalizeRefreshTimer.stop();
        if (m_audioEngine) {
            m_audioEngine->setTranscriptNormalizeRanges({});
        }
        return;
    }
    ++m_transcriptNormalizeRefreshGeneration;
    const int clampedDelayMs = qMax(0, delayMs);
    if (m_transcriptNormalizeRefreshWatcher.isRunning()) {
        if (clampedDelayMs > 0) {
            m_transcriptNormalizeRefreshTimer.start(clampedDelayMs);
        }
        return;
    }
    if (clampedDelayMs <= 0) {
        startTranscriptNormalizeRangeRefresh();
        return;
    }
    m_transcriptNormalizeRefreshTimer.start(clampedDelayMs);
}

void EditorWindow::startTranscriptNormalizeRangeRefresh()
{
    m_transcriptNormalizeRefreshTimer.stop();
    if (m_transcriptNormalizeRefreshWatcher.isRunning()) {
        return;
    }
    if (!anyClipTranscriptNormalizeEnabled()) {
        m_appliedTranscriptNormalizeRefreshGeneration = m_transcriptNormalizeRefreshGeneration;
        if (m_audioEngine) {
            m_audioEngine->setTranscriptNormalizeRanges({});
        }
        return;
    }
    if (!m_timeline) {
        m_appliedTranscriptNormalizeRefreshGeneration = m_transcriptNormalizeRefreshGeneration;
        if (m_audioEngine) {
            m_audioEngine->setTranscriptNormalizeRanges({});
        }
        return;
    }

    const qint64 generation = m_transcriptNormalizeRefreshGeneration;
    const QVector<ExportRangeSegment> baseRanges = m_timeline->exportRanges();
    const QVector<TimelineClip> clips =
        audibleTimelineClips(m_timeline->clips(), m_timeline->tracks());
    const QVector<RenderSyncMarker> markers = m_timeline->renderSyncMarkers();
    const int transcriptPrependMs = m_transcriptPrependMs;
    const int transcriptPostpendMs = m_transcriptPostpendMs;
    const int transcriptOffsetMs = m_transcriptOffsetMs;
    const int neighborWordRadius = speechFilterPlaybackEnabled() ? 10 : 0;
    if (!m_effectiveTranscriptNormalizeRangesCacheSignature.isEmpty()) {
        m_appliedTranscriptNormalizeRefreshGeneration = generation;
        if (m_audioEngine) {
            m_audioEngine->setTranscriptNormalizeRanges(
                m_effectiveTranscriptNormalizeRangesCache);
        }
        return;
    }

    const QString normalizeSignature = playbackRangeCacheSignature(true, neighborWordRadius);

    m_transcriptNormalizeRefreshWatcher.setProperty("generation", generation);
    m_transcriptNormalizeRefreshWatcher.setProperty("signature", normalizeSignature);
    m_transcriptNormalizeRefreshWatcher.setFuture(QtConcurrent::run(
        [baseRanges, clips, markers, transcriptPrependMs, transcriptPostpendMs, transcriptOffsetMs,
         neighborWordRadius]() {
            TranscriptEngine engine;
            return engine.transcriptWordExportRangesDiscrete(
                baseRanges,
                clips,
                markers,
                transcriptPrependMs,
                transcriptPostpendMs,
                neighborWordRadius,
                transcriptOffsetMs);
        }));
}

int64_t EditorWindow::nextPlaybackFrame(int64_t currentFrame) const
{
    if (!m_timeline) return 0;

    const int64_t lastFrame = lastPlayableFrame();
    const QVector<ExportRangeSegment> ranges = effectivePlaybackRanges();
    if (ranges.isEmpty()) {
        const int64_t nextFrame = currentFrame + 1;
        return qMin<int64_t>(lastFrame, nextFrame);
    }

    for (const ExportRangeSegment &range : ranges) {
        if (currentFrame < range.startFrame) return qMin<int64_t>(lastFrame, range.startFrame);
        if (currentFrame >= range.startFrame && currentFrame < range.endFrame) {
            return qMin<int64_t>(lastFrame, currentFrame + 1);
        }
    }
    return qMin<int64_t>(lastFrame, ranges.constLast().endFrame);
}

int64_t EditorWindow::lastPlayableFrame() const
{
    if (!m_timeline) {
        return 0;
    }
    int64_t lastFrame = 0;
    for (const TimelineClip& clip : m_timeline->clips()) {
        if (clip.durationFrames <= 0) {
            continue;
        }
        lastFrame = qMax<int64_t>(lastFrame, clip.startFrame + clip.durationFrames - 1);
    }
    return lastFrame;
}

int64_t EditorWindow::playableTimelineEndSampleExclusive() const
{
    return frameToSamples(lastPlayableFrame() + 1);
}

int64_t EditorWindow::nextPlaybackSample(int64_t currentSample,
                                         int64_t deltaSamples,
                                         const QVector<ExportRangeSegment>& ranges,
                                         bool* reachedEnd) const
{
    if (reachedEnd) {
        *reachedEnd = false;
    }
    if (!m_timeline) {
        return qMax<int64_t>(0, currentSample + qMax<int64_t>(0, deltaSamples));
    }
    const int64_t totalSamples = playableTimelineEndSampleExclusive();
    if (deltaSamples <= 0) {
        return qBound<int64_t>(0, currentSample, totalSamples);
    }
    if (ranges.isEmpty()) {
        const int64_t next = qBound<int64_t>(0, currentSample + deltaSamples, totalSamples);
        if (reachedEnd && next >= totalSamples) {
            *reachedEnd = true;
        }
        return next;
    }

    auto rangeStartSample = [](const ExportRangeSegment& range) {
        return frameToSamples(range.startFrame);
    };
    auto rangeEndSampleExclusive = [](const ExportRangeSegment& range) {
        return frameToSamples(range.endFrame + 1);
    };

    int64_t sample = qBound<int64_t>(0, currentSample, totalSamples);
    int64_t remaining = deltaSamples;
    const int64_t lastRangeEndExclusive = rangeEndSampleExclusive(ranges.constLast());
    int guard = 0;
    while (remaining > 0 && guard++ < 4096) {
        int activeIndex = -1;
        int nextIndex = -1;
        for (int i = 0; i < ranges.size(); ++i) {
            const int64_t start = rangeStartSample(ranges.at(i));
            const int64_t endExclusive = rangeEndSampleExclusive(ranges.at(i));
            if (sample < start) {
                nextIndex = i;
                break;
            }
            if (sample >= start && sample < endExclusive) {
                activeIndex = i;
                break;
            }
        }

        if (activeIndex < 0) {
            if (nextIndex < 0) {
                sample = qBound<int64_t>(0, lastRangeEndExclusive - 1, totalSamples);
                if (reachedEnd) {
                    *reachedEnd = true;
                }
                break;
            }
            sample = rangeStartSample(ranges.at(nextIndex));
            continue;
        }

        const int64_t endExclusive = rangeEndSampleExclusive(ranges.at(activeIndex));
        const int64_t available = qMax<int64_t>(0, endExclusive - sample);
        if (remaining < available) {
            sample += remaining;
            remaining = 0;
            break;
        }
        remaining -= available;
        const int nextRangeIndex = activeIndex + 1;
        if (nextRangeIndex >= ranges.size()) {
            sample = qBound<int64_t>(0, endExclusive - 1, totalSamples);
            if (reachedEnd) {
                *reachedEnd = true;
            }
            break;
        }
        sample = rangeStartSample(ranges.at(nextRangeIndex));
    }

    return qBound<int64_t>(0, sample, totalSamples);
}

int64_t EditorWindow::stepForwardFrame(int64_t currentFrame) const
{
    if (!m_timeline) return 0;
    const int64_t lastFrame = lastPlayableFrame();
    const QVector<ExportRangeSegment> ranges = effectivePlaybackRanges();
    const auto sharedRanges =
        jcut::normalizedPlaybackRangesCore(ranges, lastFrame);
    return jcut::stepPlaybackFrameCore(
        sharedRanges, currentFrame, 1, lastFrame);
}

int64_t EditorWindow::stepBackwardFrame(int64_t currentFrame) const
{
    if (!m_timeline) return 0;
    const int64_t lastFrame = lastPlayableFrame();
    const QVector<ExportRangeSegment> ranges = effectivePlaybackRanges();
    const auto sharedRanges =
        jcut::normalizedPlaybackRangesCore(ranges, lastFrame);
    return jcut::stepPlaybackFrameCore(
        sharedRanges, currentFrame, -1, lastFrame);
}

QString EditorWindow::clipLabelForId(const QString &clipId) const
{
    if (!m_timeline) return clipId;
    for (const TimelineClip &clip : m_timeline->clips()) {
        if (clip.id == clipId) return clip.label;
    }
    return clipId;
}

QColor EditorWindow::clipColorForId(const QString &clipId) const
{
    if (!m_timeline) return QColor(QStringLiteral("#24303c"));
    for (const TimelineClip &clip : m_timeline->clips()) {
        if (clip.id == clipId) return clip.color;
    }
    return QColor(QStringLiteral("#24303c"));
}

void EditorWindow::refreshProfileInspector()
{
    if (m_profileTab) {
        m_profileTab->refresh();
    }
}

void EditorWindow::runDecodeBenchmarkFromProfile()
{
    if (m_profileTab) {
        m_profileTab->runDecodeBenchmark();
    }
}

bool EditorWindow::profileBenchmarkClip(TimelineClip *out) const
{
    if (!out) return false;
    if (!m_timeline) return false;
    const TimelineClip *selected = m_timeline->selectedClip();
    if (selected && clipHasVisuals(*selected)) {
        *out = *selected;
        return true;
    }
    const QVector<TimelineClip> clips = m_timeline->clips();
    for (const TimelineClip &clip : clips) {
        if (clipHasVisuals(clip)) {
            *out = clip;
            return true;
        }
    }
    return false;
}

QStringList EditorWindow::availableHardwareDeviceTypes() const
{
    QStringList types;
    for (AVHWDeviceType type = av_hwdevice_iterate_types(AV_HWDEVICE_TYPE_NONE);
         type != AV_HWDEVICE_TYPE_NONE;
         type = av_hwdevice_iterate_types(type)) {
        if (const char *name = av_hwdevice_get_type_name(type)) {
            types.push_back(QString::fromLatin1(name));
        }
    }
    return types;
}

void EditorWindow::setCurrentPlaybackSample(int64_t samplePosition, bool syncAudio, bool duringPlayback)
{
    QElapsedTimer seekUpdateTimer;
    seekUpdateTimer.start();
    auto uiActionProfile = m_uiActionProfiler.scope(
        QStringLiteral("playback.apply_sample"),
        uiActionContext(),
        QJsonObject{{QStringLiteral("requested_sample"), static_cast<qint64>(samplePosition)},
                    {QStringLiteral("sync_audio"), syncAudio},
                    {QStringLiteral("during_playback"), duringPlayback}});
    editor::accumulatePlaybackStageMetric(&m_playbackSampleApplyStageMetric,
                                  1,
                                  0,
                                  0,
                                  QStringLiteral("started"),
                                  duringPlayback
                                      ? QStringLiteral("during_playback")
                                      : QStringLiteral("seek_or_idle"));
    const qint64 tickNowMs = nowMs();
    const int64_t boundedSample =
        qBound<int64_t>(0, samplePosition, playableTimelineEndSampleExclusive());
    const qreal framePosition = samplesToFramePosition(boundedSample);
    const int64_t bounded =
        qBound<int64_t>(0, static_cast<int64_t>(std::floor(framePosition)), lastPlayableFrame());
    if (!duringPlayback &&
        boundedSample == m_transportTimelineSample &&
        m_timeline &&
        bounded == m_timeline->currentFrame()) {
        editor::accumulatePlaybackStageMetric(&m_playbackSampleApplyStageMetric,
                                      1,
                                      0,
                                      0,
                                      QStringLiteral("skipped"),
                                      QStringLiteral("same_idle_sample"));
        return;
    }
    
    playbackTrace(QStringLiteral("EditorWindow::setCurrentFrame"),
                  QStringLiteral("requestedSample=%1 boundedSample=%2 frame=%3")
                      .arg(samplePosition).arg(boundedSample).arg(framePosition, 0, 'f', 3));
    
    if (!m_timeline || bounded != m_timeline->currentFrame()) {
        m_lastPlayheadAdvanceMs.store(tickNowMs);
    }
    
    m_transportTimelineSample = boundedSample;
    m_filteredPlaybackSample = filteredPlaybackSampleForAbsoluteSample(boundedSample);
    if (m_audioEngine) {
        m_audioEngine->setAuthoritativeTransportSample(boundedSample);
    }
    if (!duringPlayback || syncAudio) {
        m_playbackAudioFeedbackAnchorTimelineSample = boundedSample;
        m_playbackAudioFeedbackAnchorFeedbackSample = boundedSample;
    }
    m_fastCurrentFrame.store(bounded);
    
    if (syncAudio && m_audioEngine && m_audioEngine->playbackStarted()) {
        m_audioEngine->seekToTimelineSample(boundedSample);
        m_playbackAudioFeedbackAnchorTimelineSample = boundedSample;
        m_playbackAudioFeedbackAnchorFeedbackSample = boundedSample;
    }
    
    {
        auto previewSampleProfile = m_uiActionProfiler.scope(
            QStringLiteral("playback.preview_sample"),
            uiActionContext(),
            QJsonObject{{QStringLiteral("sample"), static_cast<qint64>(boundedSample)},
                        {QStringLiteral("frame"), static_cast<qint64>(bounded)},
                        {QStringLiteral("during_playback"), duringPlayback}});
        m_preview->setCurrentPlaybackSample(boundedSample);
    }
    publishFastPlaybackSyncTelemetry();
    if (!m_startupReadinessVideoSampleApplied.exchange(true)) {
        startupReadinessMark(QStringLiteral("video.playback_sample_applied"),
                             QJsonObject{{QStringLiteral("frame"), static_cast<qint64>(bounded)},
                                         {QStringLiteral("sample"), static_cast<qint64>(boundedSample)}});
    }

    // The preview and telemetry consume every monotonic transport sample. The
    // Qt timeline, seek slider, and labels are UI followers; repainting and
    // relayout there on every playback tick competes with presentation and can
    // make A/V sync judgments meaningless.
    const bool syncQtPlaybackFollowers =
        !duringPlayback ||
        m_lastPlaybackChromeSyncMs <= 0 ||
        (tickNowMs - m_lastPlaybackChromeSyncMs) >= m_playbackUiSyncMinIntervalMs;
    if (syncQtPlaybackFollowers) {
        auto chromeProfile = m_uiActionProfiler.scope(
            QStringLiteral("playback.chrome_followers"),
            uiActionContext(),
            QJsonObject{{QStringLiteral("frame"), static_cast<qint64>(bounded)},
                        {QStringLiteral("during_playback"), duringPlayback}});
        m_timeline->setCurrentFrame(bounded);

        m_ignoreSeekSignal = true;
        m_seekSlider->setValue(static_cast<int>(qMin<int64_t>(bounded, INT_MAX)));
        m_ignoreSeekSignal = false;

        m_timecodeLabel->setText(frameToTimecode(bounded));

        updateTransportLabels();
        if (duringPlayback) {
            m_lastPlaybackChromeSyncMs = tickNowMs;
        }
    }
    if (duringPlayback) {
        const bool syncQtPlaybackTables =
            syncQtPlaybackFollowers &&
            (m_lastPlaybackTableSyncMs <= 0 ||
             (tickNowMs - m_lastPlaybackTableSyncMs) >= m_playbackTableSyncMinIntervalMs);
        if (syncQtPlaybackTables) {
            auto tableProfile = m_uiActionProfiler.scope(
                QStringLiteral("playback.table_followers"),
                uiActionContext(),
                QJsonObject{{QStringLiteral("frame"), static_cast<qint64>(bounded)}});
            syncTranscriptTableToPlayhead();
            syncKeyframeTableToPlayhead();
            syncGradingTableToPlayhead();
            m_titlesTab->syncTableToPlayhead();
            if (m_inspectorPane && m_inspectorPane->tabs()) {
                const int inspectorIndex = m_inspectorPane->tabs()->currentIndex();
                if (inspectorIndex >= 0 &&
                    m_inspectorPane->tabs()->tabText(inspectorIndex).compare(QStringLiteral("Audio"),
                                                                            Qt::CaseInsensitive) == 0) {
                    refreshAudioInspectorViews();
                }
            }
            m_lastPlaybackUiSyncMs = tickNowMs;
            m_lastPlaybackTableSyncMs = tickNowMs;
        }
    } else {
        m_lastPlaybackChromeSyncMs = 0;
        m_lastPlaybackTableSyncMs = 0;
        scheduleDeferredInspectorRefresh();
        {
            auto tableProfile = m_uiActionProfiler.scope(
                QStringLiteral("playback.table_followers"),
                uiActionContext(),
                QJsonObject{{QStringLiteral("frame"), static_cast<qint64>(bounded)},
                            {QStringLiteral("during_playback"), false}});
            syncTranscriptTableToPlayhead();
            syncKeyframeTableToPlayhead();
            syncGradingTableToPlayhead();
            m_titlesTab->syncTableToPlayhead();
            if (m_speakersTab) {
                m_speakersTab->syncCurrentSpeakerSentenceToPlayhead(/*duringPlayback=*/false);
            }
        }
        m_lastPlaybackUiSyncMs = tickNowMs;
    }
    if (!duringPlayback || (tickNowMs - m_lastPlaybackStateSaveMs) >= m_playbackStateSaveMinIntervalMs) {
        scheduleSaveState();
        m_lastPlaybackStateSaveMs = tickNowMs;
    }

    const qint64 elapsedMs = seekUpdateTimer.elapsed();
    m_lastSetCurrentPlaybackSampleDurationMs.store(elapsedMs);
    qint64 maxDuration = m_maxSetCurrentPlaybackSampleDurationMs.load();
    while (elapsedMs > maxDuration &&
           !m_maxSetCurrentPlaybackSampleDurationMs.compare_exchange_weak(maxDuration, elapsedMs)) {
    }
    if (elapsedMs >= m_slowSeekWarnThresholdMs) {
        m_setCurrentPlaybackSampleSlowCount.fetch_add(1);
        if (debugPlaybackWarnEnabled()) {
            qWarning().noquote()
                << QStringLiteral("[PLAYBACK WARN] slow setCurrentPlaybackSample: %1 ms | frame=%2 duringPlayback=%3 syncAudio=%4")
                       .arg(elapsedMs)
                       .arg(bounded)
                       .arg(duringPlayback)
                       .arg(syncAudio);
        }
    } else if (debugPlaybackVerboseEnabled()) {
        playbackTrace(QStringLiteral("EditorWindow::setCurrentPlaybackSample.complete"),
                      QStringLiteral("elapsed_ms=%1 frame=%2 duringPlayback=%3 syncAudio=%4")
                          .arg(elapsedMs)
                          .arg(bounded)
                          .arg(duringPlayback)
                          .arg(syncAudio));
    }
    editor::accumulatePlaybackStageMetric(&m_playbackSampleApplyStageMetric,
                                  0,
                                  1,
                                  0,
                                  elapsedMs >= m_slowSeekWarnThresholdMs
                                      ? QStringLiteral("slow")
                                      : QStringLiteral("applied"),
                                  QStringLiteral("elapsed_ms=%1").arg(elapsedMs));
}

void EditorWindow::setCurrentFrame(int64_t frame, bool syncAudio)
{
    setCurrentPlaybackSample(frameToSamples(frame), syncAudio);
}

EditorWindow::PlaybackRuntimeConfig EditorWindow::playbackRuntimeConfig() const
{
    PlaybackRuntimeConfig config;
    config.speed = m_playbackSpeed;
    config.clockSource = m_playbackClockSource;
    config.audioWarpMode = m_playbackAudioWarpMode;
    config.loopEnabled = m_playbackLoopEnabled;
    return config;
}

void EditorWindow::applyPlaybackRuntimeConfig(const PlaybackRuntimeConfig& requestedConfig)
{
    const qreal normalizedSpeed = normalizedPlaybackSpeed(requestedConfig.speed);
    const PlaybackAudioWarpMode normalizedWarpMode =
        normalizedPlaybackAudioWarpMode(normalizedSpeed, requestedConfig.audioWarpMode);
    const PlaybackClockSource normalizedClockSource = PlaybackClockSource::Auto;
    const bool normalizedLoopEnabled = requestedConfig.loopEnabled;

    const bool speedChanged = qAbs(m_playbackSpeed - normalizedSpeed) >= 0.0001;
    const bool clockChanged = m_playbackClockSource != normalizedClockSource;
    const bool warpChanged = m_playbackAudioWarpMode != normalizedWarpMode;
    const bool loopChanged = m_playbackLoopEnabled != normalizedLoopEnabled;
    if (!speedChanged && !clockChanged && !warpChanged && !loopChanged) {
        return;
    }

    m_playbackSpeed = normalizedSpeed;
    m_playbackClockSource = normalizedClockSource;
    m_playbackAudioWarpMode = normalizedWarpMode;
    m_playbackLoopEnabled = normalizedLoopEnabled;
    if (m_preview) {
        m_preview->setPlaybackSpeed(m_playbackSpeed);
    }

    if (m_playbackSpeedCombo) {
        const int speedIndex = m_playbackSpeedCombo->findData(normalizedSpeed);
        if (speedIndex >= 0 && speedIndex != m_playbackSpeedCombo->currentIndex()) {
            QSignalBlocker blocker(m_playbackSpeedCombo);
            m_playbackSpeedCombo->setCurrentIndex(speedIndex);
        }
    }
    if (m_playbackClockSourceCombo) {
        const int index =
            m_playbackClockSourceCombo->findData(playbackClockSourceToString(normalizedClockSource));
        if (index >= 0 && m_playbackClockSourceCombo->currentIndex() != index) {
            QSignalBlocker blocker(m_playbackClockSourceCombo);
            m_playbackClockSourceCombo->setCurrentIndex(index);
        }
    }
    if (m_playbackAudioWarpModeCombo) {
        const int index =
            m_playbackAudioWarpModeCombo->findData(playbackAudioWarpModeToString(normalizedWarpMode));
        if (index >= 0 && m_playbackAudioWarpModeCombo->currentIndex() != index) {
            QSignalBlocker blocker(m_playbackAudioWarpModeCombo);
            m_playbackAudioWarpModeCombo->setCurrentIndex(index);
        }
    }

    const bool activePlaybackReconfigured =
        playbackActive() && (speedChanged || clockChanged || warpChanged);
    if (activePlaybackReconfigured && m_timeline) {
        m_timelineAdvanceCarrySamples = 0.0;
        m_lastTimelineAdvanceTickMs = nowMs();
        m_playbackAudioFeedbackAnchorTimelineSample = m_transportTimelineSample;
        m_playbackAudioFeedbackAnchorFeedbackSample = m_transportTimelineSample;
    }

    if (m_audioEngine) {
        m_audioEngine->setPlaybackWarpMode(normalizedWarpMode);
        m_audioEngine->setPlaybackRate(effectiveAudioWarpRate());
        m_audioEngine->setPlaybackDriftRetimeRate(m_audioDriftRetimeMultiplier);
        m_audioEngine->setTranscriptNormalizeEnabled(anyClipTranscriptNormalizeEnabled());
        m_audioEngine->setAudioDynamicsSettings({});
    }
    updatePlaybackTimerInterval();
    reconcileActivePlaybackAudioState(activePlaybackReconfigured);
    updateTransportLabels();
    if (!m_loadingState) {
        scheduleSaveState();
    }
}

void EditorWindow::setPlaybackSpeed(qreal speed)
{
    const bool wasPlaying = playbackActive();
    PlaybackRuntimeConfig config = playbackRuntimeConfig();
    config.speed = speed;
    applyPlaybackRuntimeConfig(config);
    if (pitchPreservingPlaybackRequiresAudioGate(config.audioWarpMode,
                                                normalizedPlaybackSpeed(speed),
                                                true)) {
        if (wasPlaying || !m_playbackAudioWarmupPending) {
            requestPlaybackAudioWarmup();
        }
    } else if (m_playbackAudioWarmupPending) {
        ++m_playbackAudioWarmupRequestId;
        m_playbackAudioWarmupPending = false;
        m_retimingAudioForPlayback = false;
        updateTransportLabels();
    }
}

void EditorWindow::setPlaybackClockSource(PlaybackClockSource source)
{
    PlaybackRuntimeConfig config = playbackRuntimeConfig();
    config.clockSource = source;
    applyPlaybackRuntimeConfig(config);
}

void EditorWindow::setPlaybackAudioWarpMode(PlaybackAudioWarpMode mode)
{
    const bool wasPlaying = playbackActive();
    PlaybackRuntimeConfig config = playbackRuntimeConfig();
    config.audioWarpMode = mode;
    applyPlaybackRuntimeConfig(config);
    if (pitchPreservingPlaybackRequiresAudioGate(mode, m_playbackSpeed, true)) {
        if (wasPlaying || !m_playbackAudioWarmupPending) {
            requestPlaybackAudioWarmup();
        }
    } else if (m_playbackAudioWarmupPending) {
        ++m_playbackAudioWarmupRequestId;
        m_playbackAudioWarmupPending = false;
        m_retimingAudioForPlayback = false;
        updateTransportLabels();
    }
}

qreal EditorWindow::effectiveAudioWarpRate() const
{
    return effectivePlaybackAudioWarpRate(m_playbackSpeed, m_playbackAudioWarpMode);
}

void EditorWindow::publishFastPlaybackSyncTelemetry()
{
    bool audioClockAvailable = false;
    bool hasPlayableAudio = false;
    int64_t projectedAudioSample = -1;
    bool audioPlaybackBlocked = false;
    bool pitchPreservingAudioBlocked = false;
    qint64 timeStretchCacheMissCount = 0;
    int audioUnderrunCount = 0;
    if (m_audioEngine) {
        const AudioEngine::AudioFollowerSnapshot audioFollower =
            m_audioEngine->audioFollowerSnapshot();
        if (audioFollower.outputStartRevision != 0 &&
            audioFollower.outputStartRevision !=
                m_lastAudioOutputStartRevision) {
            m_playbackAudioFeedbackAnchorTimelineSample =
                audioFollower.outputStartTimelineSample;
            m_playbackAudioFeedbackAnchorFeedbackSample =
                audioFollower.outputStartFeedbackSample;
            m_lastAudioOutputStartRevision =
                audioFollower.outputStartRevision;
        }
        audioClockAvailable = audioFollower.available;
        hasPlayableAudio = m_audioEngine->hasPlayableAudio();
        projectedAudioSample =
            audioClockAvailable
                ? timelineSampleForAudioFeedbackSample(
                      qMax<int64_t>(0, audioFollower.feedbackSample))
                : -1;
        audioPlaybackBlocked = m_audioEngine->playbackAudioBlocked();
        pitchPreservingAudioBlocked =
            m_audioEngine->pitchPreservingAudioBlocked();
        timeStretchCacheMissCount =
            m_audioEngine->timeStretchCacheMissCount();
        audioUnderrunCount = m_audioEngine->underrunCount();
    }

    m_fastPlaybackSyncTelemetryRevision.fetch_add(1, std::memory_order_acq_rel);
    m_fastTransportTimelineSample.store(m_transportTimelineSample);
    m_fastProjectedAudioFeedbackTimelineSample.store(projectedAudioSample);
    m_fastAudioClockAvailable.store(audioClockAvailable);
    m_fastHasPlayableAudio.store(hasPlayableAudio);
    m_fastAudioPlaybackBlocked.store(audioPlaybackBlocked);
    m_fastPitchPreservingAudioBlocked.store(pitchPreservingAudioBlocked);
    m_fastTimeStretchCacheMissCount.store(timeStretchCacheMissCount);
    m_fastAudioUnderrunCount.store(audioUnderrunCount);
    m_fastPlaybackSyncTelemetryRevision.fetch_add(
        1, std::memory_order_release);
}

void EditorWindow::updateAudioDriftRetime(bool reset)
{
    constexpr int64_t kAudioDriftHardResyncSamples = 24000; // fifteen 30 fps frames at 48 kHz.
    constexpr int64_t kAudioDriftHardResyncCooldownMs = 2000;
    if (!m_audioEngine) {
        m_audioDriftRetimeMultiplier = 1.0;
        return;
    }

    qreal nextMultiplier = 1.0;
    if (!reset &&
        playbackActive() &&
        m_audioEngine->playbackStarted() &&
        m_fastAudioClockAvailable.load() &&
        m_fastHasPlayableAudio.load()) {
        const int64_t audioSample =
            m_fastProjectedAudioFeedbackTimelineSample.load();
        const int64_t driftSamples = m_transportTimelineSample - audioSample;
        const int64_t tickNowMs = nowMs();
        if (qAbs(driftSamples) > kAudioDriftHardResyncSamples &&
            tickNowMs - m_lastAudioDriftHardResyncMs >= kAudioDriftHardResyncCooldownMs) {
            const int64_t currentFrame = qMax<int64_t>(
                0,
                static_cast<int64_t>(std::floor(samplesToFramePosition(m_transportTimelineSample))));
            m_lastAudioDriftHardResyncMs = tickNowMs;
            m_audioDriftRetimeMultiplier = 1.0;
            m_audioEngine->setPlaybackDriftRetimeRate(m_audioDriftRetimeMultiplier);
            m_audioEngine->seekToTimelineSample(m_transportTimelineSample);
            m_playbackAudioFeedbackAnchorTimelineSample =
                m_transportTimelineSample;
            m_playbackAudioFeedbackAnchorFeedbackSample =
                m_transportTimelineSample;
            return;
        }
        nextMultiplier = editor::evaluatePlaybackDriftRetimeMultiplier(
            editor::PlaybackDriftRetimeInput{
                true,
                driftSamples,
                m_audioDriftRetimeMultiplier,
            });
    } else {
        nextMultiplier = editor::evaluatePlaybackDriftRetimeMultiplier(
            editor::PlaybackDriftRetimeInput{
                false,
                0,
                m_audioDriftRetimeMultiplier,
            });
    }

    if (qAbs(nextMultiplier - m_audioDriftRetimeMultiplier) >= 0.0001) {
        m_audioDriftRetimeMultiplier = nextMultiplier;
        m_audioEngine->setPlaybackDriftRetimeRate(m_audioDriftRetimeMultiplier);
    }
}

bool EditorWindow::needsPitchPreservingPlaybackAudio() const
{
    return m_audioEngine &&
           pitchPreservingPlaybackRequiresAudioGate(m_playbackAudioWarpMode,
                                                   m_playbackSpeed,
                                                   m_audioEngine->hasPlayableAudio());
}

void EditorWindow::reconcileActivePlaybackAudioState(bool alignRunningAudioToPlayhead)
{
    if (!playbackActive() || !m_audioEngine || !m_timeline) {
        return;
    }
    const PlaybackAudioWarpMode runtimeWarpMode =
        normalizedPlaybackAudioWarpMode(m_playbackSpeed, m_playbackAudioWarpMode);
    const bool canRunAudioAtRequestedSpeed =
        qAbs(m_playbackSpeed - 1.0) < 0.0001 ||
        runtimeWarpMode != PlaybackAudioWarpMode::Disabled;
    const bool shouldRunAudio =
        m_audioEngine->hasPlayableAudio() && canRunAudioAtRequestedSpeed;
    const bool audioStarted = m_audioEngine->playbackStarted();
    if (shouldRunAudio) {
        m_audioEngine->setPlaybackWarpMode(runtimeWarpMode);
        m_audioEngine->setPlaybackRate(effectiveAudioWarpRate());
        m_audioEngine->setPlaybackDriftRetimeRate(m_audioDriftRetimeMultiplier);
        m_audioEngine->setTranscriptNormalizeEnabled(anyClipTranscriptNormalizeEnabled());
        m_audioEngine->setAudioDynamicsSettings({});
        if (audioStarted && alignRunningAudioToPlayhead) {
            const int64_t currentFrame = m_timeline->currentFrame();
            const bool needsPitchPreservingAudio = needsPitchPreservingPlaybackAudio();
            if (needsPitchPreservingAudio &&
                !m_audioEngine->playbackAudioReadyForFrame(currentFrame)) {
                m_audioEngine->stop();
                updateAudioDriftRetime(true);
                requestPlaybackAudioWarmup();
                return;
            }
            m_audioEngine->seekToTimelineSample(m_transportTimelineSample);
            m_playbackAudioFeedbackAnchorTimelineSample =
                m_transportTimelineSample;
            m_playbackAudioFeedbackAnchorFeedbackSample =
                m_transportTimelineSample;
        } else if (!audioStarted) {
            const bool needsPitchPreservingAudio = needsPitchPreservingPlaybackAudio();
            if (needsPitchPreservingAudio &&
                !m_audioEngine->playbackAudioReadyForFrame(m_timeline->currentFrame())) {
                requestPlaybackAudioWarmup();
                return;
            }
            m_audioEngine->startAtTimelineSample(m_transportTimelineSample);
            m_playbackAudioFeedbackAnchorTimelineSample =
                m_transportTimelineSample;
            m_playbackAudioFeedbackAnchorFeedbackSample =
                m_transportTimelineSample;
        }
    } else if (audioStarted) {
        updateAudioDriftRetime(true);
        m_audioEngine->stop();
    }
}

void EditorWindow::requestPlaybackAudioWarmup()
{
    if (!m_audioEngine || !m_timeline) {
        return;
    }

    if (!needsPitchPreservingPlaybackAudio()) {
        ++m_playbackAudioWarmupRequestId;
        m_playbackAudioWarmupPending = false;
        m_retimingAudioForPlayback = false;
        updateTransportLabels();
        updatePlaybackStatusOverlay();
        return;
    }

    const int64_t frame = m_timeline->currentFrame();
    if (m_audioEngine->playbackAudioReadyForFrame(frame)) {
        m_playbackAudioWarmupPending = false;
        m_retimingAudioForPlayback = false;
        updateTransportLabels();
        updatePlaybackStatusOverlay();
        if (playbackActive()) {
            reconcileActivePlaybackAudioState(true);
        }
        return;
    }

    if (m_playbackAudioWarmupPending) {
        updateTransportLabels();
        updatePlaybackStatusOverlay();
        return;
    }

    const bool sidecarMissing = m_audioEngine->playbackAudioNeedsRetimingForFrame(frame);
    m_playbackAudioWarmupPending = true;
    m_retimingAudioForPlayback = sidecarMissing;
    const int requestId = ++m_playbackAudioWarmupRequestId;
    updateTransportLabels();
    updatePlaybackStatusOverlay();

    AudioEngine* audioEngine = m_audioEngine.get();
    const int timeoutMs = sidecarMissing
        ? 30 * 60 * 1000
        : qMax(5000, m_playbackStartLookaheadTimeoutMs);
    auto* watcher = new QFutureWatcher<bool>(this);
    connect(watcher, &QFutureWatcher<bool>::finished, this,
            [this, watcher, requestId, frame]() {
                const bool ready = watcher->result();
                watcher->deleteLater();
                if (requestId != m_playbackAudioWarmupRequestId) {
                    return;
                }

                m_playbackAudioWarmupPending = false;
                m_retimingAudioForPlayback = false;
                updateTransportLabels();
                updatePlaybackStatusOverlay();

                if (!ready) {
                    qWarning().noquote()
                        << QStringLiteral("[PLAYBACK WARN] audio follower could not warm re-timed audio at frame %1; system-clock transport continues")
                               .arg(frame);
                    updateTransportLabels();
                    updatePlaybackStatusOverlay();
                    return;
                }

                if (playbackActive()) {
                    reconcileActivePlaybackAudioState(true);
                }
            });
    watcher->setFuture(QtConcurrent::run([audioEngine, frame, timeoutMs]() {
        return audioEngine->warmPlaybackAudio(frame, timeoutMs);
    }));
}

void EditorWindow::updatePlaybackStatusOverlay()
{
    const AudioEngine::TimeStretchProgressSnapshot rubberBandProgress =
        m_audioEngine ? m_audioEngine->timeStretchProgressSnapshot()
                      : AudioEngine::TimeStretchProgressSnapshot{};
    if (!m_preview) {
        updateRubberBandProgressDialog(rubberBandProgress, QString());
        return;
    }

    QString text;
    qreal progress = -1.0;
    if (needsPitchPreservingPlaybackAudio()) {
        const int percent = qRound(m_playbackSpeed * 100.0);
        const bool audioReady =
            m_audioEngine && m_timeline &&
            m_audioEngine->playbackAudioReadyForFrame(m_timeline->currentFrame());
        if (m_retimingAudioForPlayback || rubberBandProgress.visible) {
            progress = rubberBandProgress.overallProgress >= 0.0
                           ? rubberBandProgress.overallProgress
                           : rubberBandProgress.currentProgress;
            const int generationPercent = progress >= 0.0 ? qRound(progress * 100.0) : 0;
            text = progress >= 0.0
                ? QStringLiteral("Audio being generated: Rubber Band tempo shift (%1%) %2% overall")
                      .arg(percent)
                      .arg(generationPercent)
                : QStringLiteral("Audio being generated: Rubber Band tempo shift (%1%)").arg(percent);
        } else if (m_playbackAudioWarmupPending) {
            text = QStringLiteral("Loading re-timed audio (%1%)").arg(percent);
        } else if (!audioReady) {
            text = QStringLiteral("Audio pending: loading precomputed %1% audio").arg(percent);
        }
    }
    if (text.isEmpty()) {
        if (playbackActive() && m_audioEngine &&
            m_audioEngine->audioOutputUnavailableForPlayback()) {
            text = m_audioEngine->audioOutputStatusText();
        }
    }
    m_preview->setPlaybackStatusOverlayText(text);
    m_preview->setPlaybackStatusOverlayProgress(progress);
    updateRubberBandProgressDialog(rubberBandProgress, text);
}

void EditorWindow::updateRubberBandProgressDialog(
    const AudioEngine::TimeStretchProgressSnapshot& progress,
    const QString& statusText)
{
    if (!progress.visible) {
        if (m_rubberBandProgressDialog) {
            m_rubberBandProgressDialog->hide();
            m_rubberBandProgressDialog->deleteLater();
            m_rubberBandProgressDialog.clear();
        }
        return;
    }

    bool createdDialog = false;
    if (!m_rubberBandProgressDialog) {
        auto* dialog = new QProgressDialog(this);
        dialog->setWindowTitle(QStringLiteral("Rubber Band Audio Retiming"));
        dialog->setCancelButton(nullptr);
        dialog->setMinimumDuration(0);
        dialog->setAutoClose(false);
        dialog->setAutoReset(false);
        dialog->setWindowModality(Qt::NonModal);
        dialog->setRange(0, 100);
        m_rubberBandProgressDialog = dialog;
        createdDialog = true;
    }

    const QString currentClip = progress.currentPath.trimmed().isEmpty()
        ? QStringLiteral("Queued")
        : QFileInfo(editor::audio::pathFromSourceKey(progress.currentPath)).fileName();
    const QString title = statusText.trimmed().isEmpty()
        ? QStringLiteral("Audio being generated: Rubber Band tempo shift")
        : statusText.trimmed();
    const QString stage = progress.phase.trimmed().isEmpty()
        ? QStringLiteral("preparing")
        : progress.phase;
    const QString clipSummary = progress.totalClips > 0
        ? QStringLiteral("%1 of %2 complete, %3 remaining")
              .arg(progress.completedClips)
              .arg(progress.totalClips)
              .arg(progress.remainingClips)
        : QStringLiteral("Preparing audio retiming queue");
    const QString currentProgressText = progress.currentProgress >= 0.0
        ? QStringLiteral("Current clip: %1%")
              .arg(qRound(progress.currentProgress * 100.0))
        : QStringLiteral("Current clip: pending");
    const QString labelText = QStringLiteral(
                                  "%1\nCurrent: %2\nClips: %3\nStage: %4\n%5")
                                  .arg(title, currentClip, clipSummary, stage,
                                       currentProgressText);
    m_rubberBandProgressDialog->setLabelText(labelText);
    if (progress.overallProgress >= 0.0) {
        m_rubberBandProgressDialog->setRange(0, 100);
        m_rubberBandProgressDialog->setValue(
            qBound(0, qRound(progress.overallProgress * 100.0), 100));
    } else {
        m_rubberBandProgressDialog->setRange(0, 0);
    }
    if (!m_rubberBandProgressDialog->isVisible()) {
        m_rubberBandProgressDialog->show();
        createdDialog = true;
    }
    if (createdDialog) {
        m_rubberBandProgressDialog->raise();
        m_rubberBandProgressDialog->activateWindow();
    }
}

void EditorWindow::updatePlaybackTimerInterval()
{
    const qreal speed = qBound<qreal>(0.1, m_playbackSpeed, 3.0);
    if (!m_timeline) {
        const int intervalMs = qMax(1, qRound(1000.0 / (kTimelineFps * speed)));
        m_playbackTimer.setInterval(intervalMs);
        return;
    }

    // Determine effective FPS for playback timer. Audio can remain the clock
    // source, but video scheduling still needs to tick at the active clip cadence.
    qreal effectiveFps = kTimelineFps;
    for (const TimelineClip& clip : m_timeline->clips()) {
        const int64_t currentFrame = m_timeline->currentFrame();
        if (currentFrame >= clip.startFrame && currentFrame < clip.startFrame + clip.durationFrames) {
            const qreal clipFps = effectiveFpsForClip(clip);
            if (clipFps > 0) {
                effectiveFps = qMax(effectiveFps, clipFps);
                break;
            }
        }
    }

    const int intervalMs = qMax(1, qRound(1000.0 / (effectiveFps * speed)));
    m_playbackTimer.setInterval(intervalMs);
}

void EditorWindow::setPlaybackActive(bool playing)
{
    if (playing == playbackActive() && (playing || !m_playbackTimer.isActive())) {
        updateTransportLabels();
        return;
    }

    QElapsedTimer transitionTimer;
    transitionTimer.start();
    qint64 lastPhaseMs = 0;
    const auto logPlaybackTransitionPhase = [&](const QString& phase) {
        if (!debugPlaybackWarnEnabled()) {
            return;
        }
        const qint64 elapsedMs = transitionTimer.elapsed();
        const qint64 deltaMs = elapsedMs - lastPhaseMs;
        lastPhaseMs = elapsedMs;
        if (deltaMs >= 25 || elapsedMs >= m_slowSeekWarnThresholdMs) {
            qWarning().noquote()
                << QStringLiteral("[PLAYBACK WARN] %1 transition phase=%2 delta_ms=%3 elapsed_ms=%4")
                       .arg(playing ? QStringLiteral("start") : QStringLiteral("pause"))
                       .arg(phase)
                       .arg(deltaMs)
                       .arg(elapsedMs);
        }
    };

    if (playing) {
        m_lastPlaybackStopReason = QStringLiteral("none");
        m_audioDriftRetimeMultiplier = 1.0;
        m_timelineAdvanceCarrySamples = 0.0;
        m_lastTimelineAdvanceTickMs = nowMs();
        m_lastPlaybackChromeSyncMs = 0;
        const auto ranges = effectivePlaybackRanges();
        int64_t playbackStartSample = m_transportTimelineSample;
        if (!ranges.isEmpty()) {
            bool reachedEnd = false;
            playbackStartSample = playableSampleAtOrAfter(playbackStartSample, ranges, &reachedEnd);
            if (reachedEnd && m_playbackLoopEnabled) {
                playbackStartSample = frameToSamples(ranges.constFirst().startFrame);
            }
        }
        playbackStartSample =
            qBound<int64_t>(0, playbackStartSample, frameToSamples(lastPlayableFrame()));
        int64_t playbackStartFrame = qBound<int64_t>(
            0,
            static_cast<int64_t>(std::floor(samplesToFramePosition(playbackStartSample))),
            lastPlayableFrame());
        if (!m_playbackLoopEnabled && playbackStartFrame >= lastPlayableFrame()) {
            playbackStartSample = ranges.isEmpty()
                ? 0
                : frameToSamples(qMax<int64_t>(0, ranges.constFirst().startFrame));
            playbackStartFrame = qBound<int64_t>(
                0,
                static_cast<int64_t>(std::floor(samplesToFramePosition(playbackStartSample))),
                lastPlayableFrame());
        }
        m_transportTimelineSample = playbackStartSample;
        if (m_audioEngine) {
            m_audioEngine->setAuthoritativeTransportSample(
                playbackStartSample);
        }
        m_playbackSessionStartWallMs = m_lastTimelineAdvanceTickMs;
        m_playbackSessionStartTimelineSample = playbackStartSample;
        m_filteredPlaybackSample = filteredPlaybackSampleForAbsoluteSample(playbackStartSample);
        m_playbackAudioFeedbackAnchorTimelineSample = playbackStartSample;
        m_playbackAudioFeedbackAnchorFeedbackSample = playbackStartSample;
        if (m_timeline->currentFrame() != playbackStartFrame) {
            m_timeline->setCurrentFrame(playbackStartFrame);
            m_fastCurrentFrame.store(playbackStartFrame);
        }
        if (m_preview) {
            m_preview->setCurrentPlaybackSample(playbackStartSample);
        }
        if (m_audioEngine) {
            m_audioEngine->setExportRanges(ranges);
            m_audioEngine->setTranscriptNormalizeRanges(
                anyClipTranscriptNormalizeEnabled() ? effectiveTranscriptNormalizeRanges() : QVector<ExportRangeSegment>{});
            m_audioEngine->setSpeechFilterFadeSamples(m_speechFilterFadeSamples);
            m_audioEngine->setSpeechFilterFadeMode(m_speechFilterFadeMode);
            m_audioEngine->setSpeechFilterCurveStrength(m_speechFilterCurveStrength);
            m_audioEngine->setPlaybackWarpMode(
                normalizedPlaybackAudioWarpMode(m_playbackSpeed, m_playbackAudioWarpMode));
            m_audioEngine->setPlaybackRate(effectiveAudioWarpRate());
            m_audioEngine->setPlaybackDriftRetimeRate(m_audioDriftRetimeMultiplier);
            m_audioEngine->setTranscriptNormalizeEnabled(anyClipTranscriptNormalizeEnabled());
            m_audioEngine->setAudioDynamicsSettings({});
        }
        const PlaybackAudioWarpMode runtimeWarpMode =
            normalizedPlaybackAudioWarpMode(m_playbackSpeed, m_playbackAudioWarpMode);
        const bool canRunAudioAtRequestedSpeed =
            qAbs(m_playbackSpeed - 1.0) < 0.0001 ||
            runtimeWarpMode != PlaybackAudioWarpMode::Disabled;
        if (m_audioEngine && m_audioEngine->hasPlayableAudio() && canRunAudioAtRequestedSpeed) {
            const bool needsPitchPreservingAudio = needsPitchPreservingPlaybackAudio();
            if (needsPitchPreservingAudio &&
                !m_audioEngine->playbackAudioReadyForFrame(playbackStartFrame)) {
                requestPlaybackAudioWarmup();
                qWarning().noquote()
                    << QStringLiteral("[PLAYBACK WARN] audio follower waiting for re-timed audio at frame %1; system-clock transport starts now")
                           .arg(playbackStartFrame);
            } else {
                m_audioEngine->startAtTimelineSample(playbackStartSample);
                m_playbackAudioFeedbackAnchorTimelineSample =
                    playbackStartSample;
                m_playbackAudioFeedbackAnchorFeedbackSample =
                    playbackStartSample;
                if (!m_startupReadinessAudioStarted.exchange(true)) {
                    startupReadinessMark(QStringLiteral("audio.start.invoked"),
                                         QJsonObject{{QStringLiteral("frame"),
                                                      static_cast<qint64>(playbackStartFrame)},
                                                     {QStringLiteral("warp_mode"),
                                                      playbackAudioWarpModeToString(runtimeWarpMode)},
                                                     {QStringLiteral("speed"), m_playbackSpeed}});
                }
            }
        }
        if (m_preview) {
            m_preview->setPlaybackTimingContext(speechFilterPlaybackTimingContext(ranges));
            m_preview->setExportRanges(ranges);
            m_preview->setPlaybackState(true);
        }
        m_fastPlaybackActive.store(true);
        advanceFrame();
        if (!playbackActive()) {
            return;
        }
        if (!m_startupReadinessFirstPlaybackTick.exchange(true)) {
            startupReadinessMark(QStringLiteral("playback.first_tick"));
        }
        m_playbackTimer.start();
    } else {
        m_timelineAdvanceCarrySamples = 0.0;
        m_lastTimelineAdvanceTickMs = 0;
        m_lastPlaybackChromeSyncMs = 0;
        logPlaybackTransitionPhase(QStringLiteral("state_reset"));
        if (m_audioEngine) {
            updateAudioDriftRetime(true);
            m_audioEngine->stop();
        }
        logPlaybackTransitionPhase(QStringLiteral("audio_stop"));
        m_playbackTimer.stop();
        m_fastPlaybackActive.store(false);
        m_preview->setPlaybackState(false);
        logPlaybackTransitionPhase(QStringLiteral("preview_stop"));
        if (m_speakersTab) {
            m_speakersTab->flushDeferredPlaybackRefreshes();
        }
        if (m_timeline) {
            const int64_t stoppedFrame =
                qBound<int64_t>(
                    0,
                    static_cast<int64_t>(std::floor(samplesToFramePosition(m_transportTimelineSample))),
                    lastPlayableFrame());
            if (m_timeline->currentFrame() != stoppedFrame) {
                m_timeline->setCurrentFrame(stoppedFrame);
            }
        }
        logPlaybackTransitionPhase(QStringLiteral("speaker_deferred_refresh_queued"));
    }
    updateTransportLabels();
    logPlaybackTransitionPhase(QStringLiteral("transport_labels"));
    if (playing) {
        refreshCurrentInspectorTab();
    } else {
        scheduleDeferredInspectorRefresh(75);
    }
    logPlaybackTransitionPhase(playing ? QStringLiteral("inspector_refresh")
                                       : QStringLiteral("inspector_refresh_queued"));
    scheduleSaveState();
    logPlaybackTransitionPhase(QStringLiteral("save_queued"));
}

void EditorWindow::stopPlaybackWithReason(const QString& reason)
{
    m_lastPlaybackStopReason = reason.isEmpty() ? QStringLiteral("unknown") : reason;
    setPlaybackActive(false);
}

void EditorWindow::togglePlayback()
{
    if (playbackActive()) {
        stopPlaybackWithReason(QStringLiteral("manual_pause"));
    } else {
        setPlaybackActive(true);
    }
}

void EditorWindow::onRestartDecodersRequested()
{
    qDebug() << "Restart All Decoders requested";
    // TODO: Implement actual decoder restart
    // For now, just log and refresh the preview
    if (m_preview) {
        m_preview->asWidget()->update();
    }
}

bool EditorWindow::playbackActive() const
{
    return m_fastPlaybackActive.load();
}

} // namespace editor
