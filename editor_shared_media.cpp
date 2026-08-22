#include "editor_shared_media.h"
#include "editor_shared_timing.h"
#include "debug_controls.h"
#include "image_sequence_directory.h"
#include "video_decode_capabilities_core.h"

#include <QFile>

#include <algorithm>

bool zeroCopyInteropEnvironmentDetected()
{
#if defined(Q_OS_LINUX)
    for (const jcut::VideoDecodeBackendCapability& capability :
         jcut::detectedVideoDecodeCapabilities()) {
        if (capability.available &&
            (capability.deviceType == AV_HWDEVICE_TYPE_CUDA ||
             capability.deviceType == AV_HWDEVICE_TYPE_VAAPI)) {
            return true;
        }
    }
    return false;
#else
    return false;
#endif
}

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>
#include <QPainterPath>
#include <QSet>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/pixdesc.h>
}

namespace {
QStringList collectSequenceFrames(const QString& path);
bool cachedIsImageSequencePathImpl(const QString& path);

int64_t streamDeclaredFrameCount(const AVStream* stream)
{
    return stream && stream->nb_frames > 0 ? static_cast<int64_t>(stream->nb_frames) : 0;
}

double streamDurationSeconds(const AVFormatContext* formatCtx, const AVStream* stream)
{
    if (stream && stream->duration != AV_NOPTS_VALUE) {
        const double seconds = stream->duration * av_q2d(stream->time_base);
        if (seconds > 0.0) {
            return seconds;
        }
    }
    if (formatCtx && formatCtx->duration > 0) {
        return formatCtx->duration / static_cast<double>(AV_TIME_BASE);
    }
    return 0.0;
}

bool isImageSuffix(const QString& suffix) {
    static const QSet<QString> kImageSuffixes = {
        QStringLiteral("png"),
        QStringLiteral("jpg"),
        QStringLiteral("jpeg"),
        QStringLiteral("webp"),
        QStringLiteral("tga"),
        QStringLiteral("tif"),
        QStringLiteral("tiff"),
        QStringLiteral("exr"),
        QStringLiteral("bmp"),
        QStringLiteral("gif"),
    };
    return kImageSuffixes.contains(suffix);
}

bool isVideoSuffix(const QString& suffix) {
    static const QSet<QString> kVideoSuffixes = {
        QStringLiteral("mp4"),
        QStringLiteral("mov"),
        QStringLiteral("mkv"),
        QStringLiteral("webm"),
        QStringLiteral("avi"),
        QStringLiteral("m4v"),
        QStringLiteral("mpg"),
        QStringLiteral("mpeg"),
        QStringLiteral("mxf"),
    };
    return kVideoSuffixes.contains(suffix.toLower());
}

bool isValidMediaFile(const QString& path) {
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
        return false;
    }
    const QString suffix = info.suffix().toLower();
    return isImageSuffix(suffix) || isVideoSuffix(suffix);
}

int clampChannel(int value) {
    return qBound(0, value, 255);
}

bool detectVariableFrameRate(const QString& path) {
    AVFormatContext* formatCtx = nullptr;
    const QByteArray pathBytes = QFile::encodeName(path);
    if (avformat_open_input(&formatCtx, pathBytes.constData(), nullptr, nullptr) < 0) {
        return false;
    }

    bool isVfr = false;
    if (avformat_find_stream_info(formatCtx, nullptr) >= 0) {
        for (unsigned i = 0; i < formatCtx->nb_streams; ++i) {
            AVStream* stream = formatCtx->streams[i];
            if (!stream || !stream->codecpar) continue;
            if (stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
                const AVRational& avgFrameRate = stream->avg_frame_rate;
                const AVRational& rFrameRate = stream->r_frame_rate;
                // VFR if avg and real frame rates differ significantly
                if (avgFrameRate.num > 0 && avgFrameRate.den > 0 &&
                    rFrameRate.num > 0 && rFrameRate.den > 0) {
                    const double avgFps = av_q2d(avgFrameRate);
                    const double realFps = av_q2d(rFrameRate);
                    // If they differ by more than 1%, consider it VFR
                    if (qAbs(avgFps - realFps) > 0.01 * qMax(avgFps, realFps)) {
                        isVfr = true;
                    }
                }
                break;
            }
        }
    }
    avformat_close_input(&formatCtx);
    return isVfr;
}

struct ProxyResolutionInput {
    bool useProxy = false;
    bool hasVisuals = false;
    QString filePath;
    QString proxyPath;
    QString sourceAbsPath;
};

ProxyResolutionInput proxyResolutionInputForClip(const TimelineClip& clip) {
    ProxyResolutionInput input;
    input.useProxy = clip.useProxy;
    input.hasVisuals = clipHasVisuals(clip);
    input.filePath = clip.filePath;
    input.proxyPath = clip.proxyPath;

    const QFileInfo sourceInfo(clip.filePath);
    input.sourceAbsPath = sourceInfo.absoluteFilePath();
    return input;
}

QString proxyResolutionKey(const ProxyResolutionInput& input) {
    return QStringLiteral("use=%1|vis=%2|src=%3|stored=%4")
        .arg(input.useProxy ? 1 : 0)
        .arg(input.hasVisuals ? 1 : 0)
        .arg(input.sourceAbsPath)
        .arg(input.proxyPath);
}

bool interactivePreviewPathAllowedCachedImpl(const QString& path, int durationFrames) {
    if (path.isEmpty()) {
        return false;
    }
    if (cachedIsImageSequencePathImpl(path)) {
        return true;
    }

    static QMutex cacheMutex;
    struct CacheEntry {
        bool allowed = false;
        bool pathExists = false;
        qint64 pathMtime = -1;
        qint64 parentMtime = -1;
        std::chrono::steady_clock::time_point nextValidation;
    };
    static QHash<QString, CacheEntry> cachedResultByKey;
    constexpr auto kValidationInterval = std::chrono::seconds(1);

    const QString stableKey =
        QFileInfo(path).absoluteFilePath() + QLatin1Char('|') +
        QString::number(durationFrames);
    const auto now = std::chrono::steady_clock::now();
    {
        QMutexLocker locker(&cacheMutex);
        const auto it = cachedResultByKey.constFind(stableKey);
        if (it != cachedResultByKey.cend() && now < it->nextValidation) {
            return it->allowed;
        }
    }
    const QFileInfo info(path);
    const QFileInfo parentInfo(info.absolutePath());
    const bool pathExists = info.exists() && info.isFile();
    const qint64 pathMtime = pathExists ? info.lastModified().toMSecsSinceEpoch() : -1;
    const qint64 parentMtime =
        parentInfo.exists() ? parentInfo.lastModified().toMSecsSinceEpoch() : -1;

    {
        QMutexLocker locker(&cacheMutex);
        auto it = cachedResultByKey.find(stableKey);
        if (it != cachedResultByKey.end() &&
            it->pathExists == pathExists &&
            it->pathMtime == pathMtime &&
            it->parentMtime == parentMtime) {
            it->nextValidation = now + kValidationInterval;
            return it->allowed;
        }
    }

    const MediaProbeResult probe = probeMediaFile(path, durationFrames / kTimelineFps);
    const QString suffix = info.suffix().toLower();
    const bool disallowAlphaProresMov =
        probe.mediaType == ClipMediaType::Video &&
        probe.hasAlpha &&
        probe.codecName == QStringLiteral("prores") &&
        suffix == QStringLiteral("mov");
    const bool allowed = !disallowAlphaProresMov;

    {
        QMutexLocker locker(&cacheMutex);
        cachedResultByKey.insert(
            stableKey,
            CacheEntry{
                allowed,
                pathExists,
                pathMtime,
                parentMtime,
                now + kValidationInterval,
            });
    }
    return allowed;
}

bool cachedIsImageSequencePathImpl(const QString& path) {
    const QByteArray encodedPath = QFile::encodeName(QFileInfo(path).absoluteFilePath());
    return jcut::isImageSequenceDirectory(
        std::filesystem::path(encodedPath.constData()));
}

QStringList collectSequenceFrames(const QString& path) {
    const QByteArray encodedPath = QFile::encodeName(QFileInfo(path).absoluteFilePath());
    const jcut::ImageSequenceDirectoryInfo sequence =
        jcut::probeImageSequenceDirectory(std::filesystem::path(encodedPath.constData()));
    QStringList frames;
    frames.reserve(static_cast<qsizetype>(sequence.framePaths.size()));
    for (const std::filesystem::path& framePath : sequence.framePaths) {
        frames.push_back(QFile::decodeName(
            QByteArray::fromStdString(framePath.string())));
    }
    return frames;
}
}

bool isVariableFrameRate(const QString& path) {
    return detectVariableFrameRate(path);
}

QString clipMediaTypeToString(ClipMediaType type) {
    switch (type) {
    case ClipMediaType::Image:
        return QStringLiteral("image");
    case ClipMediaType::Video:
        return QStringLiteral("video");
    case ClipMediaType::Audio:
        return QStringLiteral("audio");
    case ClipMediaType::Title:
        return QStringLiteral("title");
    case ClipMediaType::Unknown:
    default:
        return QStringLiteral("unknown");
    }
}

ClipMediaType clipMediaTypeFromString(const QString& value) {
    if (value == QStringLiteral("image")) return ClipMediaType::Image;
    if (value == QStringLiteral("video")) return ClipMediaType::Video;
    if (value == QStringLiteral("audio")) return ClipMediaType::Audio;
    if (value == QStringLiteral("title")) return ClipMediaType::Title;
    return ClipMediaType::Unknown;
}

QString clipMediaTypeLabel(ClipMediaType type) {
    switch (type) {
    case ClipMediaType::Image:
        return QStringLiteral("Image");
    case ClipMediaType::Video:
        return QStringLiteral("Video");
    case ClipMediaType::Audio:
        return QStringLiteral("Audio");
    case ClipMediaType::Title:
        return QStringLiteral("Title");
    case ClipMediaType::Unknown:
    default:
        return QStringLiteral("Unknown");
    }
}

QString mediaSourceKindToString(MediaSourceKind kind) {
    switch (kind) {
    case MediaSourceKind::ImageSequence:
        return QStringLiteral("image_sequence");
    case MediaSourceKind::File:
    default:
        return QStringLiteral("file");
    }
}

MediaSourceKind mediaSourceKindFromString(const QString& value) {
    if (value == QStringLiteral("image_sequence")) return MediaSourceKind::ImageSequence;
    return MediaSourceKind::File;
}

QString mediaSourceKindLabel(MediaSourceKind kind) {
    switch (kind) {
    case MediaSourceKind::ImageSequence:
        return QStringLiteral("Image Sequence");
    case MediaSourceKind::File:
    default:
        return QStringLiteral("File");
    }
}

QString trackVisualModeToString(TrackVisualMode mode) {
    switch (mode) {
    case TrackVisualMode::Enabled:
        return QStringLiteral("enabled");
    case TrackVisualMode::ForceOpaque:
        return QStringLiteral("force_opaque");
    case TrackVisualMode::Hidden:
        return QStringLiteral("hidden");
    default:
        return QStringLiteral("enabled");
    }
}

TrackVisualMode trackVisualModeFromString(const QString& value) {
    const QString normalized = value.trimmed().toLower();
    if (normalized == QStringLiteral("force_opaque")) {
        return TrackVisualMode::ForceOpaque;
    }
    if (normalized == QStringLiteral("hidden")) {
        return TrackVisualMode::Hidden;
    }
    return TrackVisualMode::Enabled;
}

QString trackVisualModeLabel(TrackVisualMode mode) {
    switch (mode) {
    case TrackVisualMode::Enabled:
        return QStringLiteral("Visible");
    case TrackVisualMode::ForceOpaque:
        return QStringLiteral("Force Opaque");
    case TrackVisualMode::Hidden:
        return QStringLiteral("Hidden");
    default:
        return QStringLiteral("Visible");
    }
}

QString renderSyncActionToString(RenderSyncAction action) {
    switch (action) {
    case RenderSyncAction::DuplicateFrame:
        return QStringLiteral("duplicate");
    case RenderSyncAction::SkipFrame:
        return QStringLiteral("skip");
    default:
        return QStringLiteral("duplicate");
    }
}

RenderSyncAction renderSyncActionFromString(const QString& value) {
    if (value == QStringLiteral("skip")) {
        return RenderSyncAction::SkipFrame;
    }
    return RenderSyncAction::DuplicateFrame;
}

QString renderSyncActionLabel(RenderSyncAction action) {
    switch (action) {
    case RenderSyncAction::DuplicateFrame:
        return QStringLiteral("Duplicate");
    case RenderSyncAction::SkipFrame:
        return QStringLiteral("Skip");
    default:
        return QStringLiteral("Duplicate");
    }
}

QString playbackClockSourceToString(PlaybackClockSource source) {
    (void)source;
    return QStringLiteral("auto");
}

PlaybackClockSource playbackClockSourceFromString(const QString& value) {
    (void)value;
    return PlaybackClockSource::Auto;
}

QString playbackClockSourceLabel(PlaybackClockSource source) {
    (void)source;
    return QStringLiteral("System Clock");
}

QString playbackAudioWarpModeToString(PlaybackAudioWarpMode mode) {
    switch (mode) {
    case PlaybackAudioWarpMode::Varispeed:
        return QStringLiteral("varispeed");
    case PlaybackAudioWarpMode::TimeStretch:
        return QStringLiteral("time_stretch");
    case PlaybackAudioWarpMode::RubberBand:
        return QStringLiteral("rubber_band");
    case PlaybackAudioWarpMode::RubberBandPassThroughFrequency:
        return QStringLiteral("rubber_band_pass_through_frequency");
    case PlaybackAudioWarpMode::Disabled:
    default:
        return QStringLiteral("disabled");
    }
}

PlaybackAudioWarpMode playbackAudioWarpModeFromString(const QString& value) {
    const QString normalized = value.trimmed().toLower();
    if (normalized == QStringLiteral("varispeed")) {
        return PlaybackAudioWarpMode::Varispeed;
    }
    if (normalized == QStringLiteral("time_stretch") || normalized == QStringLiteral("time-stretch")) {
        return PlaybackAudioWarpMode::TimeStretch;
    }
    if (normalized == QStringLiteral("rubber_band") ||
        normalized == QStringLiteral("rubber-band") ||
        normalized == QStringLiteral("rubberband") ||
        normalized == QStringLiteral("rubber_band_100") ||
        normalized == QStringLiteral("rubberband_100") ||
        normalized == QStringLiteral("rubber-band-100")) {
        return PlaybackAudioWarpMode::RubberBand;
    }
    if (normalized == QStringLiteral("rubber_band_pass_through_frequency") ||
        normalized == QStringLiteral("rubber-band-pass-through-frequency") ||
        normalized == QStringLiteral("rubberband_pass_through_frequency") ||
        // Kept for projects saved before this mode was renamed.
        normalized == QStringLiteral("rubber_band_50") ||
        normalized == QStringLiteral("rubber-band-50") ||
        normalized == QStringLiteral("rubberband_50")) {
        return PlaybackAudioWarpMode::RubberBandPassThroughFrequency;
    }
    return PlaybackAudioWarpMode::Disabled;
}

QString playbackAudioWarpModeLabel(PlaybackAudioWarpMode mode) {
    switch (mode) {
    case PlaybackAudioWarpMode::Varispeed:
        return QStringLiteral("Follow Speed (Changes Pitch)");
    case PlaybackAudioWarpMode::TimeStretch:
        return QStringLiteral("Preserve Pitch");
    case PlaybackAudioWarpMode::RubberBand:
        return QStringLiteral("Rubber Band at Any Speed");
    case PlaybackAudioWarpMode::RubberBandPassThroughFrequency:
        return QStringLiteral("Harmonic Speech Isolation");
    case PlaybackAudioWarpMode::Disabled:
    default:
        return QStringLiteral("Off");
    }
}

bool playbackAudioWarpModeUsesTimeStretch(PlaybackAudioWarpMode mode) {
    return mode == PlaybackAudioWarpMode::TimeStretch ||
           mode == PlaybackAudioWarpMode::RubberBand ||
           mode == PlaybackAudioWarpMode::RubberBandPassThroughFrequency;
}

bool playbackAudioWarpModeForcesUnityTimeStretch(PlaybackAudioWarpMode mode) {
    return mode == PlaybackAudioWarpMode::RubberBand;
}

qreal normalizedPlaybackSpeed(qreal speed) {
    return qBound<qreal>(0.1, speed, 3.0);
}

PlaybackAudioWarpMode normalizedPlaybackAudioWarpMode(qreal playbackSpeed, PlaybackAudioWarpMode mode) {
    const qreal normalizedSpeed = normalizedPlaybackSpeed(playbackSpeed);
    const bool speedIsUnity = qAbs(normalizedSpeed - 1.0) < 0.0001;
    if (speedIsUnity) {
        return mode;
    }

    if (mode == PlaybackAudioWarpMode::Disabled ||
        mode == PlaybackAudioWarpMode::Varispeed) {
        return PlaybackAudioWarpMode::TimeStretch;
    }
    return mode;
}

qreal effectivePlaybackAudioWarpRate(qreal playbackSpeed, PlaybackAudioWarpMode mode) {
    const PlaybackAudioWarpMode effectiveMode =
        normalizedPlaybackAudioWarpMode(playbackSpeed, mode);
    if (effectiveMode == PlaybackAudioWarpMode::Disabled) {
        return 1.0;
    }
    return normalizedPlaybackSpeed(playbackSpeed);
}

bool pitchPreservingPlaybackRequiresAudioGate(PlaybackAudioWarpMode mode,
                                              qreal playbackSpeed,
                                              bool hasPlayableAudio) {
    if (!hasPlayableAudio) {
        return false;
    }
    const PlaybackAudioWarpMode effectiveMode =
        normalizedPlaybackAudioWarpMode(playbackSpeed, mode);
    return playbackAudioWarpModeUsesTimeStretch(effectiveMode) &&
           (playbackAudioWarpModeForcesUnityTimeStretch(effectiveMode) ||
            qAbs(effectivePlaybackAudioWarpRate(playbackSpeed, mode) - 1.0) >= 0.0001);
}

bool clipHasVisuals(const TimelineClip& clip) {
    return clip.clipRole == ClipRole::TranscriptSubtitle ||
           clip.mediaType == ClipMediaType::Image ||
           clip.mediaType == ClipMediaType::Video ||
           clip.mediaType == ClipMediaType::Title ||
           clip.sourceKind == MediaSourceKind::ImageSequence;
}

bool clipHasAlpha(const TimelineClip& clip) {
    if (!clipHasVisuals(clip)) {
        return false;
    }

    // Title clips always support alpha
    if (clip.mediaType == ClipMediaType::Title) {
        return true;
    }

    // For image sequences, check the first frame's extension
    if (clip.sourceKind == MediaSourceKind::ImageSequence) {
        const QStringList frames = imageSequenceFramePaths(clip.filePath);
        if (!frames.isEmpty()) {
            const QString frameSuffix = QFileInfo(frames.constFirst()).suffix().toLower();
            const QStringList alphaImageFormats = {
                QStringLiteral("png"), QStringLiteral("tga"), QStringLiteral("tiff"),
                QStringLiteral("tif"), QStringLiteral("exr"), QStringLiteral("webp")
            };
            if (alphaImageFormats.contains(frameSuffix)) {
                return true;
            }
        }
        // Fall through to probe
    }

    const QString suffix = QFileInfo(clip.filePath).suffix().toLower();
    const QStringList alphaFormats = {
        QStringLiteral("png"),
        QStringLiteral("tga"),
        QStringLiteral("tiff"),
        QStringLiteral("tif"),
        QStringLiteral("exr"),
        QStringLiteral("webp"),
        QStringLiteral("mov"),  // QuickTime can have alpha
        QStringLiteral("prores"),
    };

    if (alphaFormats.contains(suffix)) {
        return true;
    }

    // Fast-path formats that are effectively non-alpha in this editor context.
    static const QSet<QString> kNoAlphaProbeFormats = {
        QStringLiteral("mp4"),
        QStringLiteral("m4v"),
        QStringLiteral("avi"),
        QStringLiteral("mpg"),
        QStringLiteral("mpeg"),
        QStringLiteral("mts"),
        QStringLiteral("m2ts"),
        QStringLiteral("ts"),
    };
    if (kNoAlphaProbeFormats.contains(suffix)) {
        return false;
    }

    // Cache probe results to avoid repeated expensive FFmpeg opens on playhead/UI refresh.
    struct AlphaProbeCacheEntry {
        qint64 size = -1;
        qint64 modifiedMs = -1;
        bool hasAlpha = false;
    };
    static QMutex cacheMutex;
    static QHash<QString, AlphaProbeCacheEntry> cacheByPath;

    const QFileInfo info(clip.filePath);
    const QString cacheKey = info.absoluteFilePath();
    const qint64 size = info.size();
    const qint64 modifiedMs = info.lastModified().toMSecsSinceEpoch();

    {
        QMutexLocker locker(&cacheMutex);
        const auto it = cacheByPath.constFind(cacheKey);
        if (it != cacheByPath.cend() &&
            it->size == size &&
            it->modifiedMs == modifiedMs) {
            return it->hasAlpha;
        }
    }

    const MediaProbeResult probe = probeMediaFile(clip.filePath);
    const bool hasAlpha = probe.hasAlpha;

    {
        QMutexLocker locker(&cacheMutex);
        cacheByPath.insert(cacheKey, AlphaProbeCacheEntry{size, modifiedMs, hasAlpha});
    }
    return hasAlpha;
}

bool clipIsAudioOnly(const TimelineClip& clip) {
    return clip.mediaType == ClipMediaType::Audio;
}

bool clipHasCorrections(const TimelineClip& clip) {
    for (const TimelineClip::CorrectionPolygon& polygon : clip.correctionPolygons) {
        if (polygon.enabled && polygon.pointsNormalized.size() >= 3) {
            return true;
        }
    }
    return false;
}

bool correctionPolygonActiveAtTimelineFrame(const TimelineClip& clip,
                                            const TimelineClip::CorrectionPolygon& polygon,
                                            int64_t timelineFrame) {
    if (!polygon.enabled || polygon.pointsNormalized.size() < 3) {
        return false;
    }
    const int64_t localFrame = qMax<int64_t>(0, timelineFrame - clip.startFrame);
    const int64_t start = qMax<int64_t>(0, polygon.startFrame);
    if (localFrame < start) {
        return false;
    }
    return polygon.endFrame < 0 || localFrame <= polygon.endFrame;
}

bool correctionPolygonActiveAtTimelinePosition(const TimelineClip& clip,
                                               const TimelineClip::CorrectionPolygon& polygon,
                                               qreal timelineFramePosition) {
    return correctionPolygonActiveAtTimelineFrame(
        clip,
        polygon,
        static_cast<int64_t>(std::floor(timelineFramePosition)));
}

bool clipVisualPlaybackEnabled(const TimelineClip& clip) {
    if (clip.clipRole == ClipRole::EffectSynth) {
        return false;
    }
    return clipHasVisuals(clip) && clip.videoEnabled;
}

TrackVisualMode trackVisualModeForClip(const TimelineClip& clip, const QVector<TimelineTrack>& tracks) {
    if (clip.trackIndex >= 0 && clip.trackIndex < tracks.size()) {
        return tracks[clip.trackIndex].visualMode;
    }
    return TrackVisualMode::Enabled;
}

bool clipVisualPlaybackEnabled(const TimelineClip& clip, const QVector<TimelineTrack>& tracks) {
    if (!clipVisualPlaybackEnabled(clip)) {
        return false;
    }
    return trackVisualModeForClip(clip, tracks) != TrackVisualMode::Hidden;
}

bool clipProvidesMediaForVisibleMaskMatte(const TimelineClip& source,
                                          const QVector<TimelineClip>& clips,
                                          const QVector<TimelineTrack>& tracks) {
    for (const TimelineClip& child : clips) {
        if (child.clipRole == ClipRole::MaskMatte &&
            clipIsChildOf(child, source) &&
            clipChildPlaybackEnabled(child, tracks)) {
            return true;
        }
    }
    return false;
}

bool clipIsChildOf(const TimelineClip& child, const TimelineClip& parent) {
    return child.clipRole != ClipRole::Media &&
           !parent.id.trimmed().isEmpty() &&
           child.linkedSourceClipId.trimmed() == parent.id.trimmed();
}

bool clipHasTranscriptSubtitleChild(
    const TimelineClip& parent,
    const QVector<TimelineClip>& clips) {
    if (parent.clipRole != ClipRole::Media ||
        parent.id.trimmed().isEmpty()) {
        return false;
    }
    return std::any_of(
        clips.cbegin(), clips.cend(),
        [&](const TimelineClip& child) {
            return child.clipRole ==
                    ClipRole::TranscriptSubtitle &&
                clipIsChildOf(child, parent);
        });
}

const TimelineClip* clipParent(const TimelineClip& child,
                                      const QVector<TimelineClip>& clips) {
    if (child.clipRole == ClipRole::Media) {
        return nullptr;
    }
    const QString parentId = child.linkedSourceClipId.trimmed();
    if (parentId.isEmpty()) {
        return nullptr;
    }
    const auto it = std::find_if(clips.cbegin(), clips.cend(),
                                 [&parentId](const TimelineClip& candidate) {
        return candidate.id.trimmed() == parentId;
    });
    return it == clips.cend() ? nullptr : &*it;
}

ClipSelectionContext clipSelectionContext(const TimelineClip* selected,
                                          const QVector<TimelineClip>& clips) {
    ClipSelectionContext context;
    context.selected = selected;
    if (selected) {
        context.parent = clipParent(*selected, clips);
    }
    return context;
}

bool clipChildPlaybackEnabled(const TimelineClip& child,
                                     const QVector<TimelineTrack>& tracks) {
    return child.clipRole != ClipRole::Media &&
           (child.clipRole != ClipRole::MaskMatte ||
            (child.maskEnabled && child.maskSidecarAvailable)) &&
           child.videoEnabled &&
           trackVisualModeForClip(child, tracks) != TrackVisualMode::Hidden;
}

bool clipHasVisibleChild(const TimelineClip& parent,
                                const QVector<TimelineClip>& clips,
                                const QVector<TimelineTrack>& tracks) {
    return std::any_of(clips.cbegin(), clips.cend(),
                       [&parent, &tracks](const TimelineClip& child) {
        return clipIsChildOf(child, parent) &&
               clipChildPlaybackEnabled(child, tracks);
    });
}

void ClipParentChildIndex::rebuild(const QVector<TimelineClip>& clips,
                                           quint64 timelineRevision) {
    m_childIndicesByParentId.clear();
    for (int index = 0; index < clips.size(); ++index) {
        const TimelineClip& child = clips.at(index);
        const QString parentId = child.linkedSourceClipId.trimmed();
        if (child.clipRole != ClipRole::Media && !parentId.isEmpty()) {
            m_childIndicesByParentId[parentId].push_back(index);
        }
    }
    m_timelineRevision = timelineRevision;
}

bool ClipParentChildIndex::hasVisibleChild(
    const TimelineClip& parent,
    const QVector<TimelineClip>& clips,
    const QVector<TimelineTrack>& tracks) const {
    const auto it = m_childIndicesByParentId.constFind(parent.id.trimmed());
    if (it == m_childIndicesByParentId.cend()) {
        return false;
    }
    for (const int index : it.value()) {
        if (index >= 0 && index < clips.size() &&
            clipChildPlaybackEnabled(clips.at(index), tracks)) {
            return true;
        }
    }
    return false;
}

bool clipContributesVisualMedia(const TimelineClip& clip,
                                const QVector<TimelineClip>& clips,
                                const QVector<TimelineTrack>& tracks,
                                const ClipParentChildIndex* relationships) {
    return clipVisualPlaybackEnabled(clip, tracks) ||
           (relationships
                ? relationships->hasVisibleChild(clip, clips, tracks)
                : clipHasVisibleChild(clip, clips, tracks));
}

int effectiveClipZLevel(const TimelineClip& clip)
{
    if (clip.zLevel != TimelineClip::kAutomaticZLevel) {
        return clip.zLevel;
    }
    // Legacy timelines used lower track indices as foreground layers.
    return -qMax(0, clip.trackIndex) * 100;
}

int automaticSpeakerTitleForegroundZLevel(
    const QVector<TimelineClip>& clips,
    const QString& sourceClipId)
{
    const QString sourceId = sourceClipId.trimmed();
    int highestZ = 0;
    bool foundVisual = false;
    for (const TimelineClip& clip : clips) {
        if (clip.clipRole == ClipRole::SpeakerTitle) {
            const bool sameSource =
                clip.linkedSourceClipId.trimmed() == sourceId;
            if (sameSource || !clip.zLevelUserSet) {
                continue;
            }
        }
        const bool visibleStackMember = clip.videoEnabled &&
            (clip.mediaType == ClipMediaType::Video ||
             clip.mediaType == ClipMediaType::Image ||
             clip.mediaType == ClipMediaType::Title ||
             clip.clipRole == ClipRole::MaskMatte ||
             clip.clipRole == ClipRole::EffectSynth);
        if (!visibleStackMember) {
            continue;
        }
        const int z = effectiveClipZLevel(clip);
        highestZ = foundVisual ? qMax(highestZ, z) : z;
        foundVisual = true;
    }
    return (foundVisual ? highestZ : 0) + 1;
}

bool clipCompositingOrderLess(const TimelineClip& left, const TimelineClip& right)
{
    const int leftZ = effectiveClipZLevel(left);
    const int rightZ = effectiveClipZLevel(right);
    if (leftZ != rightZ) {
        return leftZ < rightZ;
    }
    if (left.trackIndex != right.trackIndex) {
        return left.trackIndex > right.trackIndex;
    }
    const int64_t leftStart = clipTimelineStartSamples(left);
    const int64_t rightStart = clipTimelineStartSamples(right);
    if (leftStart != rightStart) {
        return leftStart < rightStart;
    }
    return left.id < right.id;
}

QVector<TimelineClip> clipsInCompositingOrder(const QVector<TimelineClip>& clips)
{
    QVector<TimelineClip> ordered = clips;
    std::stable_sort(ordered.begin(), ordered.end(), clipCompositingOrderLess);
    return ordered;
}

bool clipAudioPlaybackEnabled(const TimelineClip& clip) {
    return clip.hasAudio && clip.audioEnabled;
}

bool clipBypassesRubberBand(const TimelineClip& clip) {
    return clip.audioSourceMode.trimmed().compare(
               QStringLiteral("generated"), Qt::CaseInsensitive) == 0;
}

QVector<TimelineClip> audibleTimelineClips(const QVector<TimelineClip>& clips,
                                           const QVector<TimelineTrack>& tracks) {
    bool soloActive = false;
    for (const TimelineClip& clip : clips) {
        soloActive = soloActive || (clipAudioPlaybackEnabled(clip) && clip.audioSolo);
    }
    for (const TimelineTrack& track : tracks) {
        soloActive = soloActive || track.audioSolo;
    }

    QVector<TimelineClip> audible;
    audible.reserve(clips.size());
    for (const TimelineClip& clip : clips) {
        if (!clipAudioPlaybackEnabled(clip) || clip.audioGain <= 0.0) {
            continue;
        }
        bool clipOrTrackSolo = clip.audioSolo;
        if (clip.trackIndex >= 0 && clip.trackIndex < tracks.size()) {
            const TimelineTrack& track = tracks.at(clip.trackIndex);
            if (!track.audioEnabled || track.audioMuted || track.audioGain <= 0.0) {
                continue;
            }
            clipOrTrackSolo = clipOrTrackSolo || track.audioSolo;
        }
        if (!soloActive || clipOrTrackSolo) {
            audible.push_back(clip);
        }
    }
    return audible;
}

MediaProbeResult probeMediaFile(const QString& filePath, qreal fallbackSeconds) {
    QElapsedTimer probeTimer;
    probeTimer.start();
    MediaProbeResult result;
    // result.durationFrames will be set later based on fallbackSeconds and detected fps

    if (filePath.trimmed().isEmpty()) {
        // For empty path, set default
        result.durationFrames = qRound64(fallbackSeconds * static_cast<double>(kTimelineFps));
        return result;
    }

    const QFileInfo info(filePath);
    if (!info.exists()) {
        result.durationFrames = qRound64(fallbackSeconds * static_cast<double>(kTimelineFps));
        return result;
    }
    if (info.exists() && info.isDir()) {
        const QStringList sequenceFrames = collectSequenceFrames(filePath);
        if (!sequenceFrames.isEmpty()) {
            result.mediaType = ClipMediaType::Video;
            result.sourceKind = MediaSourceKind::ImageSequence;
            result.hasVideo = true;
            result.durationFrames = sequenceFrames.size();
            result.codecName = QStringLiteral("image_sequence");
            QImage firstImage(sequenceFrames.constFirst());
            result.hasAlpha = !firstImage.isNull() && firstImage.hasAlphaChannel();
            if (!firstImage.isNull()) {
                result.frameSize = firstImage.size();
            }
        } else {
            result.durationFrames = qRound64(fallbackSeconds * static_cast<double>(kTimelineFps));
        }
        return result;
    }
    const QString suffix = info.suffix().toLower();
    if (isImageSuffix(suffix)) {
        result.mediaType = ClipMediaType::Image;
        result.durationFrames = qRound64(fallbackSeconds * static_cast<double>(kTimelineFps));
        const QSize imageSize = QImageReader(filePath).size();
        if (imageSize.isValid()) {
            result.frameSize = imageSize;
        }
        return result;
    }

    AVFormatContext* formatCtx = nullptr;
    const QByteArray pathBytes = QFile::encodeName(filePath);
    if (avformat_open_input(&formatCtx, pathBytes.constData(), nullptr, nullptr) < 0) {
        result.durationFrames = qRound64(fallbackSeconds * static_cast<double>(kTimelineFps));
        return result;
    }

    double sourceFps = static_cast<double>(kTimelineFps);
    int64_t sourceFrameCount = 0;
    bool durationFound = false;

    if (avformat_find_stream_info(formatCtx, nullptr) >= 0) {
        double durationSeconds = 0.0;
        if (formatCtx->duration > 0) {
            durationSeconds = formatCtx->duration / static_cast<double>(AV_TIME_BASE);
        }

        for (unsigned i = 0; i < formatCtx->nb_streams; ++i) {
            const AVStream* stream = formatCtx->streams[i];
            if (!stream || !stream->codecpar) {
                continue;
            }
            if (stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
                result.hasVideo = true;
                if (result.frameSize.isEmpty() &&
                    stream->codecpar->width > 0 && stream->codecpar->height > 0) {
                    result.frameSize = QSize(stream->codecpar->width, stream->codecpar->height);
                }
                if (result.codecName.isEmpty()) {
                    result.codecName = QString::fromUtf8(avcodec_get_name(stream->codecpar->codec_id));
                }
                const AVPixFmtDescriptor* descriptor =
                    av_pix_fmt_desc_get(static_cast<AVPixelFormat>(stream->codecpar->format));
                if (descriptor && (descriptor->flags & AV_PIX_FMT_FLAG_ALPHA)) {
                    result.hasAlpha = true;
                }
                // Calculate source FPS from the video stream
                const AVRational framerate = av_guess_frame_rate(formatCtx, const_cast<AVStream*>(stream), nullptr);
                if (framerate.num > 0 && framerate.den > 0) {
                    sourceFps = av_q2d(framerate);
                }
                const int64_t declaredFrames = streamDeclaredFrameCount(stream);
                const double videoDurationSeconds = streamDurationSeconds(formatCtx, stream);
                if (declaredFrames > 0) {
                    sourceFrameCount = declaredFrames;
                    if (videoDurationSeconds > 0.0) {
                        sourceFps = static_cast<double>(declaredFrames) / videoDurationSeconds;
                    }
                }
            } else if (stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
                result.hasAudio = true;
            }
            if (durationSeconds <= 0.0 && stream->duration != AV_NOPTS_VALUE) {
                const double streamSeconds = stream->duration * av_q2d(stream->time_base);
                if (streamSeconds > durationSeconds) {
                    durationSeconds = streamSeconds;
                }
            }
        }

        if (sourceFrameCount > 0) {
            result.durationFrames = sourceFrameCount;
            result.fps = sourceFps;
            durationFound = true;
        } else if (durationSeconds > 0.0) {
            result.durationFrames = qMax<int64_t>(1, qRound64(durationSeconds * sourceFps));
            result.fps = sourceFps;
            durationFound = true;
        }
    }

    avformat_close_input(&formatCtx);

    if (!durationFound) {
        result.durationFrames = qRound64(fallbackSeconds * sourceFps);
        result.fps = sourceFps;
    }

    if (result.hasVideo) {
        result.mediaType = ClipMediaType::Video;
    } else if (result.hasAudio) {
        result.mediaType = ClipMediaType::Audio;
    }

    if (result.hasVideo) {
        result.mediaType = ClipMediaType::Video;
    } else if (result.hasAudio) {
        result.mediaType = ClipMediaType::Audio;
    }

    const qint64 elapsedMs = probeTimer.elapsed();
    if (editor::debugDecodeWarnEnabled() && elapsedMs >= 80) {
        qWarning().noquote()
            << QStringLiteral("[DECODE WARN] slow probeMediaFile: %1 ms | path=%2 hasVideo=%3 hasAudio=%4 codec=%5")
                   .arg(elapsedMs)
                   .arg(filePath)
                   .arg(result.hasVideo)
                   .arg(result.hasAudio)
                   .arg(result.codecName.isEmpty() ? QStringLiteral("unknown") : result.codecName);
    } else if (editor::debugDecodeLevel() >= editor::DebugLogLevel::Info &&
               (editor::debugDecodeVerboseEnabled() || elapsedMs >= 20)) {
        qDebug().noquote()
            << QStringLiteral("[DECODE] probeMediaFile: %1 ms | path=%2 hasVideo=%3 hasAudio=%4 codec=%5 fps=%6")
                   .arg(elapsedMs)
                   .arg(filePath)
                   .arg(result.hasVideo)
                   .arg(result.hasAudio)
                   .arg(result.codecName.isEmpty() ? QStringLiteral("unknown") : result.codecName)
                   .arg(result.fps, 0, 'f', 3);
    }

    return result;
}


qreal effectiveFpsForClip(const TimelineClip& clip) {
    // If clip has explicit source FPS, use that (considering proxy if available)
    if (clip.sourceFps > 0) {
        return clip.sourceFps;
    }
    // Otherwise probe the media file
    const QString mediaPath = playbackMediaPathForClip(clip);
    if (!mediaPath.isEmpty()) {
        const MediaProbeResult probe = probeMediaFile(mediaPath, clip.durationFrames / kTimelineFps);
        return probe.fps;
    }
    return kTimelineFps;
}

QString playbackProxyPathForClip(const TimelineClip& clip) {
    static QMutex cacheMutex;
    struct CacheEntry {
        QString path;
        std::chrono::steady_clock::time_point nextValidation;
    };
    static QHash<QString, CacheEntry> cachedProxyPathByKey;
    constexpr auto kValidationInterval = std::chrono::seconds(1);

    const ProxyResolutionInput input = proxyResolutionInputForClip(clip);
    const QString cacheKey = proxyResolutionKey(input);
    const auto now = std::chrono::steady_clock::now();
    {
        QMutexLocker locker(&cacheMutex);
        const auto it = cachedProxyPathByKey.constFind(cacheKey);
        if (it != cachedProxyPathByKey.cend() && now < it->nextValidation) {
            return it->path;
        }
    }

    QString resolvedProxyPath;
    if (input.useProxy &&
        input.hasVisuals &&
        !input.filePath.isEmpty()) {
        // Validate stored proxy path - must be a valid media file
        if (!input.proxyPath.isEmpty() &&
            (isValidMediaFile(input.proxyPath) || cachedIsImageSequencePathImpl(input.proxyPath))) {
            resolvedProxyPath = input.proxyPath;
        } else {
            const QFileInfo sourceInfo(input.filePath);
            if (sourceInfo.exists()) {
                const QString baseName = sourceInfo.completeBaseName();
                const QDir sourceDir = sourceInfo.dir();

                // Check for image sequence proxy directory first (preferred format)
                const QStringList seqDirCandidates = {
                    baseName + QStringLiteral(".proxy"),
                    baseName + QStringLiteral("_proxy"),
                    baseName + QStringLiteral("-proxy"),
                };
                for (const QString& dirName : seqDirCandidates) {
                    const QString dirPath = sourceDir.filePath(dirName);
                    if (cachedIsImageSequencePathImpl(dirPath)) {
                        resolvedProxyPath = dirPath;
                        break;
                    }
                }

                if (resolvedProxyPath.isEmpty()) {
                    const QStringList candidateNames = {
                        baseName + QStringLiteral(".proxy.mov"),
                        baseName + QStringLiteral(".proxy.mp4"),
                        baseName + QStringLiteral(".proxy.mkv"),
                        baseName + QStringLiteral(".proxy.webm"),
                        baseName + QStringLiteral("_proxy.mov"),
                        baseName + QStringLiteral("_proxy.mp4"),
                        baseName + QStringLiteral("_proxy.mkv"),
                        baseName + QStringLiteral("_proxy.webm"),
                        baseName + QStringLiteral("-proxy.mov"),
                        baseName + QStringLiteral("-proxy.mp4"),
                        baseName + QStringLiteral("-proxy.mkv"),
                        baseName + QStringLiteral("-proxy.webm"),
                    };

                    for (const QString& candidateName : candidateNames) {
                        const QString candidatePath = sourceDir.filePath(candidateName);
                        const QFileInfo candidateInfo(candidatePath);
                        if (candidateInfo.exists() && isValidMediaFile(candidatePath)) {
                            resolvedProxyPath = candidatePath;
                            break;
                        }
                    }
                }

                if (resolvedProxyPath.isEmpty()) {
                    const QDir proxiesDir(sourceDir.filePath(QStringLiteral("proxies")));
                    if (proxiesDir.exists()) {
                        const QStringList proxySuffixes = {
                            QStringLiteral(".mov"),
                            QStringLiteral(".mp4"),
                            QStringLiteral(".mkv"),
                            QStringLiteral(".webm")
                        };
                        for (const QString& suffix : proxySuffixes) {
                            const QString candidatePath = proxiesDir.filePath(baseName + suffix);
                            const QFileInfo candidateInfo(candidatePath);
                            if (candidateInfo.exists() && isValidMediaFile(candidatePath)) {
                                resolvedProxyPath = candidatePath;
                                break;
                            }
                        }
                    }
                }
            }
        }
    }

    {
        QMutexLocker locker(&cacheMutex);
        cachedProxyPathByKey.insert(
            cacheKey,
            CacheEntry{resolvedProxyPath, now + kValidationInterval});
    }
    return resolvedProxyPath;
}

QString playbackMediaPathForClip(const TimelineClip& clip) {
    const QString proxyPath = playbackProxyPathForClip(clip);
    return proxyPath.isEmpty() ? clip.filePath : proxyPath;
}

void refreshClipAudioSource(TimelineClip& clip) {
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    clip.audioSourceLastVerifiedMs = nowMs;
    clip.audioSourceOriginalPath = QFileInfo(clip.filePath).absoluteFilePath();

    if (clip.hasAudio &&
        clip.audioSourceMode == QStringLiteral("generated") &&
        !clip.audioSourcePath.trimmed().isEmpty()) {
        const QFileInfo generatedInfo(clip.audioSourcePath);
        if (generatedInfo.exists() && generatedInfo.isFile()) {
            clip.audioSourcePath = generatedInfo.absoluteFilePath();
            clip.audioSourceStatus = QStringLiteral("ok");
            return;
        }
        clip.audioSourceStatus = QStringLiteral("missing");
        return;
    }

    if (!clip.hasAudio) {
        clip.audioSourceMode = QStringLiteral("embedded");
        clip.audioSourcePath = clip.filePath;
        clip.audioSourceStatus = QStringLiteral("disabled");
        return;
    }

    // Explicit external audio file chosen by user takes precedence when valid.
    if (clip.audioSourceMode == QStringLiteral("explicit_file") &&
        !clip.audioSourcePath.trimmed().isEmpty()) {
        const QFileInfo explicitInfo(clip.audioSourcePath);
        if (explicitInfo.exists() && explicitInfo.isFile()) {
            clip.audioSourcePath = explicitInfo.absoluteFilePath();
            clip.audioSourceStatus = QStringLiteral("ok");
            return;
        }
    }

    if (clip.filePath.isEmpty()) {
        clip.audioSourceMode = QStringLiteral("embedded");
        clip.audioSourcePath.clear();
        clip.audioSourceStatus = QStringLiteral("disabled");
        return;
    }

    const QFileInfo sourceInfo(clip.filePath);
    if (!sourceInfo.exists() || !sourceInfo.isFile()) {
        clip.audioSourceMode = QStringLiteral("embedded");
        clip.audioSourcePath = sourceInfo.absoluteFilePath();
        clip.audioSourceStatus = QStringLiteral("missing");
        return;
    }

    const QString sourceAbsolutePath = sourceInfo.absoluteFilePath();
    const bool sourceIsWav =
        sourceInfo.suffix().compare(QStringLiteral("wav"), Qt::CaseInsensitive) == 0;
    if (sourceIsWav) {
        clip.audioSourceMode = QStringLiteral("explicit_file");
        clip.audioSourcePath = sourceAbsolutePath;
        clip.audioSourceStatus = QStringLiteral("ok");
        return;
    }

    const QString sidecarPath =
        sourceInfo.dir().filePath(sourceInfo.completeBaseName() + QStringLiteral(".wav"));
    const QFileInfo sidecarInfo(sidecarPath);
    if (sidecarInfo.exists() && sidecarInfo.isFile()) {
        clip.audioSourceMode = QStringLiteral("sidecar");
        clip.audioSourcePath = sidecarInfo.absoluteFilePath();
        clip.audioSourceStatus = QStringLiteral("ok");
        return;
    }

    clip.audioSourceMode = QStringLiteral("embedded");
    clip.audioSourcePath = sourceAbsolutePath;
    clip.audioSourceStatus = QStringLiteral("ok");
}

QString playbackAudioPathForClip(const TimelineClip& clip) {
    if (!clipAudioPlaybackEnabled(clip)) {
        return QString();
    }

    if (!clip.audioSourcePath.trimmed().isEmpty() &&
        clip.audioSourceStatus == QStringLiteral("ok")) {
        // refreshClipAudioSource() owns filesystem validation. Playback and
        // timeline paint trust that canonical resolution instead of restatting
        // the same media file on every frame.
        return QFileInfo(clip.audioSourcePath).absoluteFilePath();
    }

    const QFileInfo sourceInfo(clip.filePath);
    if (!sourceInfo.exists() || !sourceInfo.isFile()) {
        return sourceInfo.absoluteFilePath();
    }
    if (sourceInfo.suffix().compare(QStringLiteral("wav"), Qt::CaseInsensitive) == 0) {
        return sourceInfo.absoluteFilePath();
    }

    const QString alternatePath =
        sourceInfo.dir().filePath(sourceInfo.completeBaseName() + QStringLiteral(".wav"));
    const QFileInfo alternateInfo(alternatePath);
    if (alternateInfo.exists() && alternateInfo.isFile()) {
        return alternateInfo.absoluteFilePath();
    }
    return clip.filePath;
}

bool playbackUsesAlternateAudioSource(const TimelineClip& clip) {
    if (!clipAudioPlaybackEnabled(clip)) {
        return false;
    }
    const QString resolvedAudioPath = playbackAudioPathForClip(clip);
    if (resolvedAudioPath.isEmpty()) {
        return false;
    }
    if (clip.filePath.isEmpty()) {
        return true;
    }
    return QFileInfo(resolvedAudioPath).absoluteFilePath() !=
           QFileInfo(clip.filePath).absoluteFilePath();
}

QString interactivePreviewMediaPathForClip(const TimelineClip& clip) {
    const QString proxyPath = playbackProxyPathForClip(clip);
    if (!proxyPath.isEmpty()) {
        return interactivePreviewPathAllowedCachedImpl(proxyPath, clip.durationFrames)
            ? proxyPath
            : QString();
    }
    if (!clipHasVisuals(clip) || clip.filePath.isEmpty()) {
        return QString();
    }

    return interactivePreviewPathAllowedCachedImpl(clip.filePath, clip.durationFrames)
        ? clip.filePath
        : QString();
}

bool isImageSequencePath(const QString& path) {
    return cachedIsImageSequencePathImpl(path);
}

QStringList imageSequenceFramePaths(const QString& path) {
    return collectSequenceFrames(path);
}

QString imageSequenceDisplayLabel(const QString& path) {
    return QFileInfo(path).fileName();
}
