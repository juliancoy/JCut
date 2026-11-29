#include "editor_shared_transcript.h"
#include "audio_sidecar_core.h"
#include "audio_source_key.h"
#include "transcript_runtime_cache.h"
#include "transcript_engine.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHash>
#include <QRegularExpression>
#include <QMutex>
#include <QMutexLocker>
#include <QDateTime>
#include <QElapsedTimer>
#include <QCryptographicHash>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>

namespace {

constexpr qint64 kTranscriptFilesystemRefreshMs = 1000;

qint64 monotonicNowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

struct PathExistenceCacheEntry {
    bool exists = false;
    qint64 nextValidationMs = 0;
};

QMutex& pathExistenceCacheMutex()
{
    static QMutex mutex;
    return mutex;
}

QHash<QString, PathExistenceCacheEntry>& pathExistenceCache()
{
    static QHash<QString, PathExistenceCacheEntry> cache;
    return cache;
}

bool pathExistsWithBoundedRefresh(const QString& path)
{
    const QString trimmedPath = path.trimmed();
    if (trimmedPath.isEmpty()) {
        return false;
    }
    const qint64 nowMs = monotonicNowMs();
    {
        QMutexLocker locker(&pathExistenceCacheMutex());
        const auto cached = pathExistenceCache().constFind(trimmedPath);
        if (cached != pathExistenceCache().cend() &&
            nowMs < cached->nextValidationMs) {
            return cached->exists;
        }
    }

    const bool exists = QFileInfo::exists(trimmedPath);
    {
        QMutexLocker locker(&pathExistenceCacheMutex());
        pathExistenceCache().insert(
            trimmedPath,
            PathExistenceCacheEntry{exists, nowMs + kTranscriptFilesystemRefreshMs});
    }
    return exists;
}

void clearTranscriptPathDiscoveryCache()
{
    QMutexLocker locker(&pathExistenceCacheMutex());
    pathExistenceCache().clear();
}

QMutex& transcriptSourceRootMutex()
{
    static QMutex mutex;
    return mutex;
}

QString& transcriptSourceRootStorage()
{
    static QString rootPath;
    return rootPath;
}

QString resolveTranscriptSourcePath(const QString& path)
{
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty() || QFileInfo(trimmed).isAbsolute()) {
        return QFileInfo(trimmed).absoluteFilePath();
    }

    QMutexLocker locker(&transcriptSourceRootMutex());
    const QString rootPath = transcriptSourceRootStorage();
    if (!rootPath.trimmed().isEmpty() && QDir(rootPath).exists()) {
        return QFileInfo(QDir(rootPath).filePath(trimmed)).absoluteFilePath();
    }
    return QFileInfo(trimmed).absoluteFilePath();
}

QString transcriptSourcePathForClip(const TimelineClip& clip)
{
    const QString audioSource = clip.audioSourcePath.trimmed();
    if (!audioSource.isEmpty() &&
        (clip.audioSourceStatus == QStringLiteral("ok") ||
         clip.audioSourceMode == QStringLiteral("explicit_file") ||
         clip.audioSourceMode == QStringLiteral("embedded"))) {
        const QString resolvedAudio = resolveTranscriptSourcePath(audioSource);
        if (!clip.filePath.trimmed().isEmpty()) {
            const QString original = resolveTranscriptSourcePath(clip.filePath);
            if (jcut::audio::isWavSidecarForSource(
                    original.toStdString(), resolvedAudio.toStdString())) {
                return original;
            }
        }
        return resolvedAudio;
    }
    return resolveTranscriptSourcePath(clip.filePath);
}

} // namespace

void setTranscriptSourceRootPath(const QString& rootPath)
{
    {
        QMutexLocker locker(&transcriptSourceRootMutex());
        transcriptSourceRootStorage() = rootPath.trimmed().isEmpty()
            ? QString()
            : QFileInfo(rootPath).absoluteFilePath();
    }
    clearTranscriptPathDiscoveryCache();
}

QString transcriptSourceRootPath()
{
    QMutexLocker locker(&transcriptSourceRootMutex());
    return transcriptSourceRootStorage();
}

bool TranscriptSourceKey::isValid() const
{
    return !sourcePath.trimmed().isEmpty();
}

bool TranscriptSourceKey::usesAudioStream() const
{
    return audioStreamIndex >= 0;
}

QString TranscriptSourceKey::canonicalKey() const
{
    if (!isValid()) {
        return QString();
    }
    return editor::audio::makeSourceKey(QFileInfo(sourcePath).absoluteFilePath(), audioStreamIndex);
}

QString TranscriptSourceKey::fileStem() const
{
    if (!isValid()) {
        return QString();
    }
    const QString canonical = canonicalKey();
    const QFileInfo info(editor::audio::pathFromSourceKey(canonical));
    QString stem = info.completeBaseName();
    if (stem.trimmed().isEmpty()) {
        stem = QStringLiteral("transcript_%1").arg(QString::fromLatin1(
            QCryptographicHash::hash(canonical.toUtf8(), QCryptographicHash::Sha1).toHex().left(12)));
    }
    if (usesAudioStream()) {
        stem += QStringLiteral("_audio_stream_%1").arg(audioStreamIndex);
    }
    return stem;
}

QString TranscriptSourceKey::displayName() const
{
    const QString fileName = QFileInfo(sourcePath).fileName();
    if (usesAudioStream()) {
        return QStringLiteral("%1 audio stream %2").arg(fileName, QString::number(audioStreamIndex));
    }
    return fileName;
}

QJsonObject TranscriptSourceKey::toJson() const
{
    QJsonObject object;
    object[QStringLiteral("source_path")] = QDir::toNativeSeparators(QFileInfo(sourcePath).absoluteFilePath());
    object[QStringLiteral("audio_stream_index")] = audioStreamIndex;
    object[QStringLiteral("canonical_key")] = canonicalKey();
    object[QStringLiteral("display_name")] = displayName();
    object[QStringLiteral("uses_audio_stream")] = usesAudioStream();
    return object;
}

TranscriptSourceKey transcriptSourceKeyFromClip(const TimelineClip& clip)
{
    return TranscriptSourceKey{transcriptSourcePathForClip(clip), clip.audioStreamIndex};
}

TranscriptSourceKey transcriptSourceKeyFromLegacyFilePath(const QString& filePath)
{
    return TranscriptSourceKey{resolveTranscriptSourcePath(filePath), -1};
}

QString transcriptPathForClipFile(const QString& filePath) {
    return transcriptPathForSource(transcriptSourceKeyFromLegacyFilePath(filePath));
}

QString transcriptSourceKeyForClip(const TimelineClip& clip)
{
    return transcriptSourceKeyFromClip(clip).canonicalKey();
}

QString transcriptPathForSource(const TranscriptSourceKey& source)
{
    if (!source.isValid()) {
        return QString();
    }
    const QFileInfo info(editor::audio::pathFromSourceKey(source.canonicalKey()));
    return info.dir().filePath(source.fileStem() + QStringLiteral(".json"));
}

QString transcriptPathForClip(const TimelineClip& clip)
{
    return transcriptPathForSource(transcriptSourceKeyFromClip(clip));
}

SpeakerProfile speakerProfileFromJson(const QString& speakerId, const QJsonObject& profileObj)
{
    SpeakerProfile profile;
    profile.speakerId = speakerId.trimmed();
    profile.name = profileObj.value(QStringLiteral("name")).toString().trimmed();
    profile.organization = profileObj.value(QStringLiteral("organization")).toString().trimmed();
    profile.description = profileObj.value(QStringLiteral("brief_description")).toString().trimmed();
    if (profile.description.isEmpty()) {
        profile.description = profileObj.value(QStringLiteral("description")).toString().trimmed();
    }
    profile.avatarPath = profileObj.value(QStringLiteral("avatar_path")).toString().trimmed();
    if (profile.avatarPath.isEmpty()) {
        profile.avatarPath = profileObj.value(QStringLiteral("avatarPath")).toString().trimmed();
    }
    profile.logoPath = profileObj.value(QStringLiteral("logo_path")).toString().trimmed();
    if (profile.logoPath.isEmpty()) {
        profile.logoPath = profileObj.value(QStringLiteral("logoPath")).toString().trimmed();
    }
    if (profile.logoPath.isEmpty()) {
        profile.logoPath = profileObj.value(QStringLiteral("logo")).toString().trimmed();
    }
    profile.primaryColor = QColor(profileObj.value(QStringLiteral("primary_color")).toString().trimmed());
    profile.secondaryColor = QColor(profileObj.value(QStringLiteral("secondary_color")).toString().trimmed());
    profile.accentColor = QColor(profileObj.value(QStringLiteral("accent_color")).toString().trimmed());
    return profile;
}

QJsonObject speakerProfileToJson(const SpeakerProfile& profile, const QJsonObject& base)
{
    QJsonObject out = base;
    const QString name = profile.name.trimmed();
    const QString organization = profile.organization.trimmed();
    const QString description = profile.description.trimmed();
    const QString avatarPath = profile.avatarPath.trimmed();
    const QString logoPath = profile.logoPath.trimmed();

    if (!name.isEmpty()) {
        out[QStringLiteral("name")] = name;
    }
    if (!organization.isEmpty()) {
        out[QStringLiteral("organization")] = organization;
    }
    if (!description.isEmpty()) {
        out[QStringLiteral("brief_description")] = description;
        out[QStringLiteral("description")] = description;
    }
    if (!avatarPath.isEmpty()) {
        out[QStringLiteral("avatar_path")] = avatarPath;
    }
    if (!logoPath.isEmpty()) {
        out[QStringLiteral("logo_path")] = logoPath;
    }
    if (profile.primaryColor.isValid()) {
        out[QStringLiteral("primary_color")] = profile.primaryColor.name(QColor::HexRgb);
    }
    if (profile.secondaryColor.isValid()) {
        out[QStringLiteral("secondary_color")] = profile.secondaryColor.name(QColor::HexRgb);
    }
    if (profile.accentColor.isValid()) {
        out[QStringLiteral("accent_color")] = profile.accentColor.name(QColor::HexRgb);
    }
    return out;
}

namespace {
QMutex& activeTranscriptPathMutex() {
    static QMutex mutex;
    return mutex;
}

QHash<QString, QString>& activeTranscriptPathByClipFile() {
    static QHash<QString, QString> paths;
    return paths;
}

bool transcriptSidecarExistsForTranscriptPath(const QString& transcriptPath) {
    if (transcriptPath.trimmed().isEmpty()) {
        return false;
    }
    const QFileInfo info(transcriptPath);
    const QStringList candidates{
        info.dir().filePath(info.completeBaseName() + QStringLiteral("_facestream.bin")),
        info.dir().filePath(info.completeBaseName() + QStringLiteral("_facedetections.bin")),
        info.dir().filePath(info.completeBaseName() + QStringLiteral("_facedetections_processed.bin")),
        info.dir().filePath(info.completeBaseName() + QStringLiteral("_identity.bin")),
    };
    for (const QString& candidatePath : candidates) {
        if (pathExistsWithBoundedRefresh(candidatePath)) {
            return true;
        }
    }
    return false;
}

bool continuitySidecarHasUsablePayloadForTranscriptPath(const QString& transcriptPath)
{
    const QString trimmedPath = transcriptPath.trimmed();
    if (trimmedPath.isEmpty()) {
        return false;
    }

    // Runtime transform evaluation can resolve this path several times per frame.
    // Parsing multi-megabyte continuity artifacts just to choose a path is both
    // redundant and particularly harmful on the GUI thread. Cache the answer by
    // artifact metadata, with bounded revalidation so playback never polls the
    // filesystem at frame rate.
    const QFileInfo transcriptInfo(trimmedPath);
    const QString cacheKey = transcriptInfo.absoluteFilePath();
    const qint64 nowMs = monotonicNowMs();
    struct PayloadCacheEntry {
        QString metadataSignature;
        bool hasUsablePayload = false;
        qint64 nextValidationMs = 0;
    };
    static QMutex payloadCacheMutex;
    static QHash<QString, PayloadCacheEntry> payloadCache;
    {
        QMutexLocker locker(&payloadCacheMutex);
        const auto cached = payloadCache.constFind(cacheKey);
        if (cached != payloadCache.cend() &&
            nowMs < cached->nextValidationMs) {
            return cached->hasUsablePayload;
        }
    }

    const QString artifactBase = transcriptInfo.dir().filePath(transcriptInfo.completeBaseName());
    const QStringList artifactPaths{
        artifactBase + QStringLiteral("_facestream.bin"),
        artifactBase + QStringLiteral("_facedetections.bin"),
        artifactBase + QStringLiteral("_facedetections_processed.bin"),
        artifactBase + QStringLiteral("_identity.bin"),
    };
    QString metadataSignature;
    metadataSignature.reserve(192);
    for (const QString& artifactPath : artifactPaths) {
        const QFileInfo artifactInfo(artifactPath);
        const bool exists = artifactInfo.exists();
        metadataSignature += QStringLiteral("%1:%2:%3|")
                                 .arg(exists ? 1 : 0)
                                 .arg(exists ? artifactInfo.size() : -1)
                                 .arg(exists
                                          ? artifactInfo.lastModified().toMSecsSinceEpoch()
                                          : -1);
    }

    {
        QMutexLocker locker(&payloadCacheMutex);
        auto cached = payloadCache.find(cacheKey);
        if (cached != payloadCache.end() &&
            cached->metadataSignature == metadataSignature) {
            cached->nextValidationMs = nowMs + kTranscriptFilesystemRefreshMs;
            return cached->hasUsablePayload;
        }
    }

    editor::TranscriptEngine engine;
    auto hasByClipPayload = [](const QJsonObject& root) {
        const QJsonObject byClip =
            root.value(QStringLiteral("continuity_facedetections_by_clip")).toObject();
        if (!byClip.isEmpty()) {
            return true;
        }
        return !root.value(QStringLiteral("continuity_facestreams_by_clip")).toObject().isEmpty();
    };

    bool hasUsablePayload = false;
    QJsonObject artifactRoot;
    if (engine.loadFacestreamProcessedArtifact(trimmedPath, &artifactRoot) &&
        hasByClipPayload(artifactRoot)) {
        hasUsablePayload = true;
    } else {
        artifactRoot = QJsonObject{};
        hasUsablePayload = engine.loadFacestreamArtifact(trimmedPath, &artifactRoot) &&
                           hasByClipPayload(artifactRoot);
    }
    {
        QMutexLocker locker(&payloadCacheMutex);
        payloadCache.insert(
            cacheKey,
            PayloadCacheEntry{metadataSignature,
                              hasUsablePayload,
                              nowMs + kTranscriptFilesystemRefreshMs});
    }
    return hasUsablePayload;
}

struct SpeakerTrackingKeyframe {
    int64_t frame = 0;
    qreal x = 0.5;
    qreal y = 0.85;
    qreal boxSize = -1.0;
    qreal confidence = 1.0;
};

struct SpeakerProfileRuntime {
    bool trackingEnabled = false;
    qreal defaultX = 0.5;
    qreal defaultY = 0.85;
    QVector<SpeakerTrackingKeyframe> keyframes;
};

struct SpeakerProfileCacheEntry {
    qint64 mtimeMs = -1;
    QHash<QString, SpeakerProfileRuntime> profilesBySpeaker;
};

struct SpeakerIdentityCacheEntry {
    qint64 mtimeMs = -1;
    QHash<QString, QString> titleBySpeaker;
};

struct TranscriptJsonCacheEntry {
    qint64 mtimeMs = -1;
    qint64 fileSize = -1;
    qint64 nextValidationMs = 0;
    QJsonDocument document;
};

struct TranscriptRuntimeCacheEntry {
    qint64 mtimeMs = -1;
    qint64 fileSize = -1;
    qint64 nextValidationMs = 0;
    std::shared_ptr<const TranscriptRuntimeDocument> document;
};

QMutex& speakerProfileCacheMutex() {
    static QMutex mutex;
    return mutex;
}

QHash<QString, SpeakerProfileCacheEntry>& speakerProfileCacheByPath() {
    static QHash<QString, SpeakerProfileCacheEntry> cache;
    return cache;
}

QHash<QString, SpeakerIdentityCacheEntry>& speakerIdentityCacheByPath() {
    static QHash<QString, SpeakerIdentityCacheEntry> cache;
    return cache;
}

QMutex& transcriptJsonCacheMutex() {
    static QMutex mutex;
    return mutex;
}

QHash<QString, TranscriptJsonCacheEntry>& transcriptJsonCacheByPath() {
    static QHash<QString, TranscriptJsonCacheEntry> cache;
    return cache;
}

QMutex& transcriptRuntimeCacheMutex() {
    static QMutex mutex;
    return mutex;
}

QHash<QString, TranscriptRuntimeCacheEntry>& transcriptRuntimeCacheByPath() {
    static QHash<QString, TranscriptRuntimeCacheEntry> cache;
    return cache;
}

bool transcriptWordTimingLooksUsable(double startSeconds,
                                     double endSeconds)
{
    constexpr double kMaxSingleWordSeconds = 30.0;
    if (!std::isfinite(startSeconds) ||
        !std::isfinite(endSeconds) ||
        startSeconds < 0.0 ||
        endSeconds < startSeconds ||
        (endSeconds - startSeconds) > kMaxSingleWordSeconds) {
        return false;
    }
    return true;
}

QVector<TranscriptSection> buildTranscriptSectionsFromDocument(const QJsonDocument& transcriptDoc)
{
    QVector<TranscriptWord> words;
    const QJsonArray segments = transcriptDoc.object().value(QStringLiteral("segments")).toArray();
    for (const QJsonValue& segmentValue : segments) {
        const QJsonObject segmentObj = segmentValue.toObject();
        const QString segmentSpeaker = segmentObj.value(QStringLiteral("speaker")).toString().trimmed();
        const QJsonArray segmentWords = segmentObj.value(QStringLiteral("words")).toArray();
        for (const QJsonValue& wordValue : segmentWords) {
            const QJsonObject wordObj = wordValue.toObject();
            const QString text = wordObj.value(QStringLiteral("word")).toString().trimmed();
            if (text.isEmpty() || wordObj.value(QStringLiteral("skipped")).toBool(false)) {
                continue;
            }
            const double startSeconds = wordObj.value(QStringLiteral("start")).toDouble(-1.0);
            const double endSeconds = wordObj.value(QStringLiteral("end")).toDouble(-1.0);
            if (!transcriptWordTimingLooksUsable(startSeconds, endSeconds)) {
                continue;
            }
            const int64_t startFrame =
                qMax<int64_t>(0, static_cast<int64_t>(std::floor(startSeconds * kTimelineFps)));
            const int64_t endFrame =
                qMax<int64_t>(startFrame, static_cast<int64_t>(std::ceil(endSeconds * kTimelineFps)) - 1);
            QString speaker = wordObj.value(QStringLiteral("speaker")).toString().trimmed();
            if (speaker.isEmpty()) {
                speaker = segmentSpeaker;
            }
            words.push_back({startFrame, endFrame, speaker, text, false});
        }
    }

    std::sort(words.begin(), words.end(), [](const TranscriptWord& a, const TranscriptWord& b) {
        if (a.startFrame == b.startFrame) {
            return a.endFrame < b.endFrame;
        }
        return a.startFrame < b.startFrame;
    });

    QVector<TranscriptSection> sections;
    sections.reserve(words.size());
    TranscriptSection current;
    const QRegularExpression punctuationPattern(QStringLiteral("[\\.!\\?;:]$"));
    for (const TranscriptWord& word : std::as_const(words)) {
        if (current.text.isEmpty()) {
            current.startFrame = word.startFrame;
            current.endFrame = word.endFrame;
            current.text = word.text;
            current.words.push_back(word);
        } else {
            current.endFrame = word.endFrame;
            current.text += QStringLiteral(" ") + word.text;
            current.words.push_back(word);
        }
        if (punctuationPattern.match(word.text).hasMatch()) {
            sections.push_back(current);
            current = TranscriptSection();
        }
    }
    if (!current.text.isEmpty()) {
        sections.push_back(current);
    }
    return sections;
}

QHash<QString, QVector<TranscriptSentenceRun>> buildSpeakerSentenceRunsFromDocument(
    const QJsonDocument& transcriptDoc)
{
    QHash<QString, QVector<TranscriptSentenceRun>> sentenceRunsBySpeaker;
    const QJsonArray segments = transcriptDoc.object().value(QStringLiteral("segments")).toArray();
    for (const QJsonValue& segValue : segments) {
        const QJsonObject segmentObj = segValue.toObject();
        const QString segmentSpeaker = segmentObj.value(QStringLiteral("speaker")).toString().trimmed();
        const QJsonArray words = segmentObj.value(QStringLiteral("words")).toArray();

        bool runActive = false;
        QString runSpeakerId;
        TranscriptSentenceRun run;
        QStringList runWords;
        auto flushRun = [&sentenceRunsBySpeaker, &runActive, &runSpeakerId, &run, &runWords]() {
            if (!runActive || runSpeakerId.isEmpty() || runWords.isEmpty()) {
                runActive = false;
                runSpeakerId.clear();
                runWords.clear();
                return;
            }
            run.text = runWords.join(QStringLiteral(" "));
            sentenceRunsBySpeaker[runSpeakerId].push_back(run);
            runActive = false;
            runSpeakerId.clear();
            runWords.clear();
        };

        for (const QJsonValue& wordValue : words) {
            const QJsonObject wordObj = wordValue.toObject();
            if (wordObj.value(QStringLiteral("skipped")).toBool(false)) {
                flushRun();
                continue;
            }

            QString wordSpeaker = wordObj.value(QStringLiteral("speaker")).toString().trimmed();
            if (wordSpeaker.isEmpty()) {
                wordSpeaker = segmentSpeaker;
            }
            const QString wordText = wordObj.value(QStringLiteral("word")).toString().trimmed();
            const double startSeconds = wordObj.value(QStringLiteral("start")).toDouble(-1.0);
            const double endSeconds = wordObj.value(QStringLiteral("end")).toDouble(-1.0);
            if (wordSpeaker.isEmpty() ||
                wordText.isEmpty() ||
                !transcriptWordTimingLooksUsable(startSeconds, endSeconds)) {
                flushRun();
                continue;
            }

            const int64_t wordStartFrame =
                qMax<int64_t>(0, static_cast<int64_t>(std::floor(startSeconds * kTimelineFps)));
            const int64_t wordEndFrame =
                qMax<int64_t>(wordStartFrame, static_cast<int64_t>(std::ceil(endSeconds * kTimelineFps)) - 1);
            if (!runActive || runSpeakerId != wordSpeaker) {
                flushRun();
                run = TranscriptSentenceRun{};
                run.startFrame = wordStartFrame;
                run.endFrame = wordEndFrame;
                runSpeakerId = wordSpeaker;
                runWords.push_back(wordText);
                runActive = true;
                continue;
            }

            run.endFrame = qMax<int64_t>(run.endFrame, wordEndFrame);
            runWords.push_back(wordText);
        }
        flushRun();
    }
    return sentenceRunsBySpeaker;
}

bool loadTranscriptJsonWithCache(const QString& transcriptPath, QJsonDocument* documentOut)
{
    if (!documentOut || transcriptPath.trimmed().isEmpty()) {
        return false;
    }
    const qint64 nowMs = monotonicNowMs();
    {
        QMutexLocker locker(&transcriptJsonCacheMutex());
        const auto cached = transcriptJsonCacheByPath().constFind(transcriptPath);
        if (cached != transcriptJsonCacheByPath().cend() &&
            nowMs < cached->nextValidationMs) {
            if (cached->document.isObject()) {
                *documentOut = cached->document;
                return true;
            }
            return false;
        }
    }

    const QFileInfo info(transcriptPath);
    if (!info.exists() || !info.isFile()) {
        QMutexLocker locker(&transcriptJsonCacheMutex());
        transcriptJsonCacheByPath().insert(
            transcriptPath,
            TranscriptJsonCacheEntry{-1,
                                     -1,
                                     nowMs + kTranscriptFilesystemRefreshMs,
                                     QJsonDocument{}});
        return false;
    }
    const qint64 mtimeMs = info.lastModified().toMSecsSinceEpoch();
    const qint64 fileSize = info.size();
    {
        QMutexLocker locker(&transcriptJsonCacheMutex());
        auto it = transcriptJsonCacheByPath().find(transcriptPath);
        if (it != transcriptJsonCacheByPath().end() &&
            it->mtimeMs == mtimeMs &&
            it->fileSize == fileSize &&
            it->document.isObject()) {
            it->nextValidationMs = nowMs + kTranscriptFilesystemRefreshMs;
            *documentOut = it->document;
            return true;
        }
    }

    editor::TranscriptEngine engine;
    QJsonDocument transcriptDoc;
    if (!engine.loadTranscriptJson(transcriptPath, &transcriptDoc) || !transcriptDoc.isObject()) {
        QMutexLocker locker(&transcriptJsonCacheMutex());
        transcriptJsonCacheByPath().insert(
            transcriptPath,
            TranscriptJsonCacheEntry{mtimeMs,
                                     fileSize,
                                     nowMs + kTranscriptFilesystemRefreshMs,
                                     QJsonDocument{}});
        return false;
    }

    {
        QMutexLocker locker(&transcriptJsonCacheMutex());
        TranscriptJsonCacheEntry& entry = transcriptJsonCacheByPath()[transcriptPath];
        entry.mtimeMs = mtimeMs;
        entry.fileSize = fileSize;
        entry.nextValidationMs = nowMs + kTranscriptFilesystemRefreshMs;
        entry.document = transcriptDoc;
    }
    *documentOut = transcriptDoc;
    return true;
}

qint64 transcriptJsonRevisionWithBoundedRefresh(const QString& transcriptPath)
{
    QJsonDocument document;
    if (!loadTranscriptJsonWithCache(transcriptPath, &document)) {
        return -1;
    }
    QMutexLocker locker(&transcriptJsonCacheMutex());
    const auto cached = transcriptJsonCacheByPath().constFind(transcriptPath);
    return cached == transcriptJsonCacheByPath().cend() ? -1 : cached->mtimeMs;
}

std::atomic<qint64>& speakerTrackingLookupCount() {
    static std::atomic<qint64> value{0};
    return value;
}

std::atomic<qint64>& speakerTrackingResolvedCount() {
    static std::atomic<qint64> value{0};
    return value;
}

std::atomic<qint64>& speakerTrackingCacheHitCount() {
    static std::atomic<qint64> value{0};
    return value;
}

std::atomic<qint64>& speakerTrackingCacheMissCount() {
    static std::atomic<qint64> value{0};
    return value;
}

std::atomic<qint64>& speakerTrackingLookupNsTotal() {
    static std::atomic<qint64> value{0};
    return value;
}

std::atomic<int>& speakerTrackingMaxSpeedPermillePerFrame() {
    static std::atomic<int> value{40};
    return value;
}

std::atomic<int>& speakerTrackingSmoothingPermille() {
    static std::atomic<int> value{800};
    return value;
}

std::atomic<int>& speakerTrackingKalmanEnabled() {
    static std::atomic<int> value{0};
    return value;
}

std::atomic<int>& speakerTrackingKalmanProcessNoisePermille() {
    static std::atomic<int> value{120};
    return value;
}

std::atomic<int>& speakerTrackingKalmanMeasurementNoisePermille() {
    static std::atomic<int> value{350};
    return value;
}

std::atomic<int>& speakerTrackingAutoTrackStepFrames() {
    static std::atomic<int> value{6};
    return value;
}

QVector<SpeakerTrackingKeyframe> applyKalmanSmoothingToKeyframes(
    const QVector<SpeakerTrackingKeyframe>& keyframes) {
    if (keyframes.size() <= 2 || speakerTrackingKalmanEnabled().load() == 0) {
        return keyframes;
    }

    struct AxisState {
        qreal pos = 0.0;
        qreal vel = 0.0;
        qreal p00 = 1.0;
        qreal p01 = 0.0;
        qreal p10 = 0.0;
        qreal p11 = 1.0;
    };

    auto updateAxis = [](AxisState& s, qreal measurement, qreal dt, qreal qProcess, qreal rMeasure) {
        // Predict
        s.pos += s.vel * dt;
        const qreal p00Pred = s.p00 + dt * (s.p10 + s.p01 + (dt * s.p11)) + (qProcess * qProcess * dt);
        const qreal p01Pred = s.p01 + (dt * s.p11);
        const qreal p10Pred = s.p10 + (dt * s.p11);
        const qreal p11Pred = s.p11 + (qProcess * qProcess);

        // Update
        const qreal innovation = measurement - s.pos;
        const qreal sInnovation = qMax<qreal>(1e-9, p00Pred + (rMeasure * rMeasure));
        const qreal k0 = p00Pred / sInnovation;
        const qreal k1 = p10Pred / sInnovation;
        s.pos += k0 * innovation;
        s.vel += k1 * innovation;
        s.p00 = (1.0 - k0) * p00Pred;
        s.p01 = (1.0 - k0) * p01Pred;
        s.p10 = p10Pred - (k1 * p00Pred);
        s.p11 = p11Pred - (k1 * p01Pred);
    };

    const qreal qProcess = qBound<qreal>(
        0.001, static_cast<qreal>(speakerTrackingKalmanProcessNoisePermille().load()) / 1000.0, 10.0);
    const qreal rMeasure = qBound<qreal>(
        0.001, static_cast<qreal>(speakerTrackingKalmanMeasurementNoisePermille().load()) / 1000.0, 10.0);

    QVector<SpeakerTrackingKeyframe> smoothed = keyframes;
    AxisState xAxis;
    AxisState yAxis;
    xAxis.pos = smoothed.constFirst().x;
    yAxis.pos = smoothed.constFirst().y;

    for (int i = 0; i < smoothed.size(); ++i) {
        const qreal dt = (i == 0)
            ? 1.0
            : qMax<qreal>(1.0, static_cast<qreal>(smoothed.at(i).frame - smoothed.at(i - 1).frame));
        updateAxis(xAxis, smoothed.at(i).x, dt, qProcess, rMeasure);
        updateAxis(yAxis, smoothed.at(i).y, dt, qProcess, rMeasure);
        smoothed[i].x = qBound<qreal>(0.0, xAxis.pos, 1.0);
        smoothed[i].y = qBound<qreal>(0.0, yAxis.pos, 1.0);
    }

    // Preserve exact anchors.
    smoothed[0].x = keyframes.constFirst().x;
    smoothed[0].y = keyframes.constFirst().y;
    smoothed[smoothed.size() - 1].x = keyframes.constLast().x;
    smoothed[smoothed.size() - 1].y = keyframes.constLast().y;
    return smoothed;
}

QVector<SpeakerTrackingKeyframe> sanitizeTrackingKeyframes(const QVector<SpeakerTrackingKeyframe>& keyframes) {
    if (keyframes.size() <= 2) {
        return keyframes;
    }
    QVector<SpeakerTrackingKeyframe> sanitized;
    sanitized.reserve(keyframes.size());
    sanitized.push_back(keyframes.constFirst());
    const qreal maxSpeedPerFrame = qMax<qreal>(
        0.001, static_cast<qreal>(speakerTrackingMaxSpeedPermillePerFrame().load()) / 1000.0);
    for (int i = 1; i < keyframes.size() - 1; ++i) {
        const SpeakerTrackingKeyframe& prev = sanitized.constLast();
        const SpeakerTrackingKeyframe& current = keyframes.at(i);
        const int64_t dt = qMax<int64_t>(1, current.frame - prev.frame);
        const qreal dx = current.x - prev.x;
        const qreal dy = current.y - prev.y;
        const qreal dist = std::sqrt((dx * dx) + (dy * dy));
        const qreal speed = dist / static_cast<qreal>(dt);
        if (speed <= maxSpeedPerFrame) {
            sanitized.push_back(current);
        }
    }
    sanitized.push_back(keyframes.constLast());
    return applyKalmanSmoothingToKeyframes(sanitized);
}

QHash<QString, SpeakerProfileRuntime> parseSpeakerProfiles(const QString& transcriptPath) {
    QJsonDocument transcriptDoc;
    if (!loadTranscriptJsonWithCache(transcriptPath, &transcriptDoc)) {
        return {};
    }

    const QJsonObject profilesObj =
        transcriptDoc.object().value(QStringLiteral("speaker_profiles")).toObject();
    QHash<QString, SpeakerProfileRuntime> parsed;
    for (auto it = profilesObj.constBegin(); it != profilesObj.constEnd(); ++it) {
        const QString speakerId = it.key().trimmed();
        if (speakerId.isEmpty()) {
            continue;
        }
        const QJsonObject profileObj = it.value().toObject();
        SpeakerProfileRuntime runtime;

        const QJsonObject locationObj = profileObj.value(QStringLiteral("location")).toObject();
        runtime.defaultX = qBound<qreal>(0.0, locationObj.value(QStringLiteral("x")).toDouble(0.5), 1.0);
        runtime.defaultY = qBound<qreal>(0.0, locationObj.value(QStringLiteral("y")).toDouble(0.85), 1.0);

        QJsonObject trackingObj = profileObj.value(QStringLiteral("framing")).toObject();
        if (trackingObj.isEmpty()) {
            // Backward compatibility with older transcripts.
            trackingObj = profileObj.value(QStringLiteral("tracking")).toObject();
        }
        const QJsonArray keyframes = trackingObj.value(QStringLiteral("keyframes")).toArray();
        const QString trackingMode = trackingObj.value(QStringLiteral("mode")).toString().trimmed().toLower();
        const bool explicitEnabled = trackingObj.contains(QStringLiteral("enabled"))
            ? trackingObj.value(QStringLiteral("enabled")).toBool(false)
            : true;
        const bool modeDisablesTracking =
            trackingMode == QStringLiteral("manual") ||
            trackingMode == QStringLiteral("referencepoints");
        runtime.trackingEnabled = explicitEnabled && !modeDisablesTracking;
        runtime.keyframes.reserve(keyframes.size());
        for (const QJsonValue& keyframeValue : keyframes) {
            const QJsonObject keyframeObj = keyframeValue.toObject();
            if (!keyframeObj.contains(QStringLiteral("frame"))) {
                continue;
            }
            SpeakerTrackingKeyframe keyframe;
            keyframe.frame = keyframeObj.value(QStringLiteral("frame")).toVariant().toLongLong();
            keyframe.x = qBound<qreal>(0.0, keyframeObj.value(QStringLiteral("x")).toDouble(runtime.defaultX), 1.0);
            keyframe.y = qBound<qreal>(0.0, keyframeObj.value(QStringLiteral("y")).toDouble(runtime.defaultY), 1.0);
            keyframe.boxSize = qBound<qreal>(
                -1.0, keyframeObj.value(QStringLiteral("box_size")).toDouble(-1.0), 1.0);
            keyframe.confidence = qBound<qreal>(
                0.0, keyframeObj.value(QStringLiteral("confidence")).toDouble(1.0), 1.0);
            runtime.keyframes.push_back(keyframe);
        }
        std::sort(runtime.keyframes.begin(),
                  runtime.keyframes.end(),
                  [](const SpeakerTrackingKeyframe& a, const SpeakerTrackingKeyframe& b) {
                      return a.frame < b.frame;
                  });
        runtime.keyframes = sanitizeTrackingKeyframes(runtime.keyframes);

        parsed.insert(speakerId, runtime);
    }
    return parsed;
}

QHash<QString, QString> parseSpeakerTitles(const QString& transcriptPath) {
    QJsonDocument transcriptDoc;
    if (!loadTranscriptJsonWithCache(transcriptPath, &transcriptDoc)) {
        return {};
    }

    QHash<QString, QString> parsed;
    const QJsonObject profilesObj =
        transcriptDoc.object().value(QStringLiteral("speaker_profiles")).toObject();
    for (auto it = profilesObj.constBegin(); it != profilesObj.constEnd(); ++it) {
        const QString speakerId = it.key().trimmed();
        if (speakerId.isEmpty()) {
            continue;
        }
        const QJsonObject profileObj = it.value().toObject();
        const QString name = profileObj.value(QStringLiteral("name")).toString().trimmed();
        const QString organization = profileObj.value(QStringLiteral("organization")).toString().trimmed();
        QString title = name.isEmpty() ? speakerId : name;
        if (!organization.isEmpty()) {
            title += QStringLiteral(" - ") + organization;
        }
        parsed.insert(speakerId, title);
    }
    return parsed;
}

QString activeSpeakerForSourceFrame(const QVector<TranscriptSection>& sections, int64_t sourceFrame) {
    for (const TranscriptSection& section : sections) {
        if (sourceFrame < section.startFrame) {
            return QString();
        }
        if (sourceFrame > section.endFrame) {
            continue;
        }
        int bestIndex = -1;
        for (int i = 0; i < section.words.size(); ++i) {
            const TranscriptWord& word = section.words.at(i);
            if (sourceFrame >= word.startFrame && sourceFrame <= word.endFrame) {
                bestIndex = i;
                break;
            }
            if (sourceFrame > word.endFrame) {
                bestIndex = i;
            }
        }
        if (bestIndex < 0 && !section.words.isEmpty()) {
            bestIndex = 0;
        }
        if (bestIndex >= 0 && bestIndex < section.words.size()) {
            return section.words.at(bestIndex).speaker.trimmed();
        }
        return QString();
    }
    return QString();
}

QPointF evaluateSpeakerLocation(const SpeakerProfileRuntime& runtime, int64_t sourceFrame) {
    if (!runtime.trackingEnabled) {
        return QPointF();
    }
    if (runtime.keyframes.isEmpty()) {
        return QPointF(runtime.defaultX, runtime.defaultY);
    }
    if (runtime.keyframes.size() == 1 || sourceFrame <= runtime.keyframes.constFirst().frame) {
        return QPointF(runtime.keyframes.constFirst().x, runtime.keyframes.constFirst().y);
    }
    if (sourceFrame >= runtime.keyframes.constLast().frame) {
        return QPointF(runtime.keyframes.constLast().x, runtime.keyframes.constLast().y);
    }

    for (int i = 1; i < runtime.keyframes.size(); ++i) {
        const SpeakerTrackingKeyframe& prev = runtime.keyframes.at(i - 1);
        const SpeakerTrackingKeyframe& next = runtime.keyframes.at(i);
        if (sourceFrame > next.frame) {
            continue;
        }
        const int64_t span = qMax<int64_t>(1, next.frame - prev.frame);
        qreal t = qBound<qreal>(
            0.0, static_cast<qreal>(sourceFrame - prev.frame) / static_cast<qreal>(span), 1.0);
        const qreal smoothMix =
            qBound<qreal>(0.0, static_cast<qreal>(speakerTrackingSmoothingPermille().load()) / 1000.0, 1.0);
        const qreal smoothT = t * t * (3.0 - (2.0 * t));
        t = (t * (1.0 - smoothMix)) + (smoothT * smoothMix);
        const qreal x = prev.x + ((next.x - prev.x) * t);
        const qreal y = prev.y + ((next.y - prev.y) * t);
        return QPointF(x, y);
    }
    return QPointF(runtime.defaultX, runtime.defaultY);
}

bool evaluateSpeakerTrackingSample(const SpeakerProfileRuntime& runtime,
                                   int64_t sourceFrame,
                                   qreal minConfidence,
                                   QPointF* locationOut,
                                   qreal* boxSizeOut) {
    if (!runtime.trackingEnabled || runtime.keyframes.isEmpty()) {
        return false;
    }
    const qreal confidenceFloor = qBound<qreal>(0.0, minConfidence, 1.0);
    auto assign = [&](const SpeakerTrackingKeyframe& kf) -> bool {
        if (kf.confidence < confidenceFloor) {
            return false;
        }
        if (locationOut) {
            *locationOut = QPointF(kf.x, kf.y);
        }
        if (boxSizeOut) {
            *boxSizeOut = kf.boxSize;
        }
        return true;
    };
    if (runtime.keyframes.size() == 1 || sourceFrame <= runtime.keyframes.constFirst().frame) {
        return assign(runtime.keyframes.constFirst());
    }
    if (sourceFrame >= runtime.keyframes.constLast().frame) {
        return assign(runtime.keyframes.constLast());
    }
    for (int i = 1; i < runtime.keyframes.size(); ++i) {
        const SpeakerTrackingKeyframe& prev = runtime.keyframes.at(i - 1);
        const SpeakerTrackingKeyframe& next = runtime.keyframes.at(i);
        if (sourceFrame > next.frame) {
            continue;
        }
        if (prev.confidence < confidenceFloor || next.confidence < confidenceFloor) {
            return false;
        }
        const int64_t span = qMax<int64_t>(1, next.frame - prev.frame);
        const qreal t = qBound<qreal>(
            0.0, static_cast<qreal>(sourceFrame - prev.frame) / static_cast<qreal>(span), 1.0);
        if (locationOut) {
            *locationOut = QPointF(prev.x + ((next.x - prev.x) * t),
                                   prev.y + ((next.y - prev.y) * t));
        }
        if (boxSizeOut) {
            const qreal prevBox = prev.boxSize;
            const qreal nextBox = next.boxSize;
            *boxSizeOut = (prevBox > 0.0 && nextBox > 0.0)
                ? (prevBox + ((nextBox - prevBox) * t))
                : (nextBox > 0.0 ? nextBox : prevBox);
        }
        return true;
    }
    return false;
}
}

QString transcriptEditablePathForClipFile(const QString& filePath) {
    return transcriptEditablePathForSource(transcriptSourceKeyFromLegacyFilePath(filePath));
}

QString transcriptEditablePathForSource(const TranscriptSourceKey& source) {
    if (!source.isValid()) {
        return QString();
    }
    const QFileInfo info(editor::audio::pathFromSourceKey(source.canonicalKey()));
    return info.dir().filePath(source.fileStem() + QStringLiteral("_editable.json"));
}

QString transcriptEditablePathForClip(const TimelineClip& clip) {
    return transcriptEditablePathForSource(transcriptSourceKeyFromClip(clip));
}

QString transcriptWorkingPathForClipFile(const QString& filePath) {
    return transcriptWorkingPathForSource(transcriptSourceKeyFromLegacyFilePath(filePath));
}

QString transcriptWorkingPathForSource(const TranscriptSourceKey& source) {
    const QString editablePath = transcriptEditablePathForSource(source);
    if (pathExistsWithBoundedRefresh(editablePath)) {
        return editablePath;
    }
    return transcriptPathForSource(source);
}

QString transcriptWorkingPathForClip(const TimelineClip& clip) {
    return transcriptWorkingPathForSource(transcriptSourceKeyFromClip(clip));
}

bool transcriptPathExistsWithBoundedRefresh(const QString& transcriptPath) {
    return pathExistsWithBoundedRefresh(transcriptPath);
}

QStringList transcriptCutPathsForClipFile(const QString& filePath) {
    return transcriptCutPathsForSource(transcriptSourceKeyFromLegacyFilePath(filePath));
}

QStringList transcriptCutPathsForSource(const TranscriptSourceKey& source) {
    if (!source.isValid()) {
        return {};
    }

    QStringList paths;
    const QFileInfo sourceInfo(editor::audio::pathFromSourceKey(source.canonicalKey()));
    const QString originalPath = QFileInfo(transcriptPathForSource(source)).absoluteFilePath();
    const QString editablePath = QFileInfo(transcriptEditablePathForSource(source)).absoluteFilePath();
    const QString activePath = QFileInfo(activeTranscriptPathForSource(source)).absoluteFilePath();

    paths << originalPath << editablePath;
    if (!activePath.isEmpty()) {
        paths << activePath;
    }

    const QDir dir = sourceInfo.dir();
    const QStringList versionFiles = dir.entryList(
        QStringList{source.fileStem() + QStringLiteral("_editable_v*.json")},
        QDir::Files,
        QDir::Name);
    for (const QString& versionFile : versionFiles) {
        paths.push_back(QFileInfo(dir.filePath(versionFile)).absoluteFilePath());
    }

    paths.removeDuplicates();
    paths.erase(std::remove_if(paths.begin(),
                               paths.end(),
                               [](const QString& path) { return path.isEmpty(); }),
                paths.end());
    return paths;
}

QStringList transcriptCutPathsForClip(const TimelineClip& clip) {
    return transcriptCutPathsForSource(transcriptSourceKeyFromClip(clip));
}

QString activeTranscriptPathForClipFile(const QString& filePath) {
    return activeTranscriptPathForSource(transcriptSourceKeyFromLegacyFilePath(filePath));
}

QString activeTranscriptPathForSource(const TranscriptSourceKey& source) {
    const QString registeredPath = registeredActiveTranscriptPathForSource(source);
    if (!registeredPath.isEmpty()) {
        return registeredPath;
    }
    return transcriptWorkingPathForSource(source);
}

QString registeredActiveTranscriptPathForSource(const TranscriptSourceKey& source) {
    const QString sourceKey = source.canonicalKey();
    QMutexLocker locker(&activeTranscriptPathMutex());
    const auto it = activeTranscriptPathByClipFile().constFind(sourceKey);
    if (it != activeTranscriptPathByClipFile().cend() &&
        !it.value().isEmpty()) {
        return it.value();
    }
    return QString();
}

QString activeTranscriptPathForClip(const TimelineClip& clip) {
    return activeTranscriptPathForSource(transcriptSourceKeyFromClip(clip));
}

QString registeredActiveTranscriptPathForClip(const TimelineClip& clip) {
    return registeredActiveTranscriptPathForSource(transcriptSourceKeyFromClip(clip));
}

QString transcriptPathForRuntimeSidecarForClipFile(const QString& filePath,
                                                   const QString& preferredTranscriptPath) {
    return transcriptPathForRuntimeSidecarForSource(transcriptSourceKeyFromLegacyFilePath(filePath),
                                                   preferredTranscriptPath);
}

QString transcriptPathForRuntimeSidecarForSource(const TranscriptSourceKey& source,
                                                 const QString& preferredTranscriptPath) {
    const QString activePath = activeTranscriptPathForSource(source);
    const QString editablePath = transcriptEditablePathForSource(source);
    const QString workingPath = transcriptWorkingPathForSource(source);
    const QString originalPath = transcriptPathForSource(source);
    QStringList candidates{
        preferredTranscriptPath,
        activePath,
        editablePath,
        workingPath,
        originalPath,
    };
    candidates.removeAll(QString());
    candidates.removeDuplicates();
    for (const QString& candidatePath : candidates) {
        if (continuitySidecarHasUsablePayloadForTranscriptPath(candidatePath)) {
            return candidatePath;
        }
    }
    for (const QString& candidatePath : candidates) {
        if (transcriptSidecarExistsForTranscriptPath(candidatePath)) {
            return candidatePath;
        }
    }
    for (const QString& candidatePath : candidates) {
        if (pathExistsWithBoundedRefresh(candidatePath)) {
            return candidatePath;
        }
    }
    return activePath;
}

QString transcriptPathForRuntimeSidecarForClip(const TimelineClip& clip,
                                               const QString& preferredTranscriptPath) {
    return transcriptPathForRuntimeSidecarForSource(transcriptSourceKeyFromClip(clip),
                                                   preferredTranscriptPath);
}

bool facedetectionsSidecarExistsForClipFile(const QString& filePath) {
    return facedetectionsSidecarExistsForSource(transcriptSourceKeyFromLegacyFilePath(filePath));
}

bool facedetectionsSidecarExistsForSource(const TranscriptSourceKey& source) {
    const QString activePath = transcriptPathForRuntimeSidecarForSource(source);
    if (transcriptSidecarExistsForTranscriptPath(activePath)) {
        return true;
    }
    const QString workingPath = transcriptWorkingPathForSource(source);
    if (workingPath != activePath && transcriptSidecarExistsForTranscriptPath(workingPath)) {
        return true;
    }
    return false;
}

bool facedetectionsSidecarExistsForClip(const TimelineClip& clip) {
    return facedetectionsSidecarExistsForSource(transcriptSourceKeyFromClip(clip));
}

void setActiveTranscriptPathForClipFile(const QString& filePath, const QString& transcriptPath) {
    setActiveTranscriptPathForSource(transcriptSourceKeyFromLegacyFilePath(filePath), transcriptPath);
}

void setActiveTranscriptPathForSource(const TranscriptSourceKey& source, const QString& transcriptPath) {
    const QString sourceKey = source.canonicalKey();
    if (sourceKey.isEmpty()) {
        return;
    }
    {
        QMutexLocker locker(&activeTranscriptPathMutex());
        if (transcriptPath.isEmpty()) {
            activeTranscriptPathByClipFile().remove(sourceKey);
        } else {
            activeTranscriptPathByClipFile().insert(sourceKey, transcriptPath);
        }
    }
    clearTranscriptPathDiscoveryCache();
}

void setActiveTranscriptPathForClip(const TimelineClip& clip, const QString& transcriptPath) {
    setActiveTranscriptPathForSource(transcriptSourceKeyFromClip(clip), transcriptPath);
}

void clearActiveTranscriptPathForClipFile(const QString& filePath) {
    clearActiveTranscriptPathForSource(transcriptSourceKeyFromLegacyFilePath(filePath));
}

void clearActiveTranscriptPathForSource(const TranscriptSourceKey& source) {
    const QString sourceKey = source.canonicalKey();
    if (sourceKey.isEmpty()) {
        return;
    }
    {
        QMutexLocker locker(&activeTranscriptPathMutex());
        activeTranscriptPathByClipFile().remove(sourceKey);
    }
    clearTranscriptPathDiscoveryCache();
}

void clearActiveTranscriptPathForClip(const TimelineClip& clip) {
    clearActiveTranscriptPathForSource(transcriptSourceKeyFromClip(clip));
}

void clearAllActiveTranscriptPaths() {
    {
        QMutexLocker locker(&activeTranscriptPathMutex());
        activeTranscriptPathByClipFile().clear();
    }
    clearTranscriptPathDiscoveryCache();
}

bool ensureEditableTranscriptForClipFile(const QString& filePath, QString* editablePathOut) {
    return ensureEditableTranscriptForSource(transcriptSourceKeyFromLegacyFilePath(filePath), editablePathOut);
}

bool ensureEditableTranscriptForSource(const TranscriptSourceKey& source, QString* editablePathOut) {
    const QString editablePath = transcriptEditablePathForSource(source);
    if (editablePathOut) {
        *editablePathOut = editablePath;
    }
    if (QFileInfo::exists(editablePath)) {
        return true;
    }

    const QString originalPath = transcriptPathForSource(source);
    if (!QFileInfo::exists(originalPath)) {
        return false;
    }
    QDir().mkpath(QFileInfo(editablePath).absolutePath());
    QFile::remove(editablePath);
    return QFile::copy(originalPath, editablePath);
}

bool ensureEditableTranscriptForClip(const TimelineClip& clip, QString* editablePathOut) {
    return ensureEditableTranscriptForSource(transcriptSourceKeyFromClip(clip), editablePathOut);
}

bool loadTranscriptJsonCached(const QString& transcriptPath, QJsonDocument* documentOut)
{
    return loadTranscriptJsonWithCache(transcriptPath, documentOut);
}

bool publishTranscriptDocumentToRuntimeCaches(const QString& transcriptPath,
                                              const QJsonDocument& document)
{
    const QString absolutePath = QFileInfo(transcriptPath).absoluteFilePath();
    if (transcriptPath.trimmed().isEmpty() || !document.isObject()) {
        return false;
    }

    const QFileInfo info(absolutePath);
    const qint64 mtimeMs =
        info.exists() ? info.lastModified().toMSecsSinceEpoch() : -1;
    const qint64 fileSize = info.exists() ? info.size() : -1;
    const qint64 nextValidationMs =
        monotonicNowMs() + kTranscriptFilesystemRefreshMs;

    auto runtimeDocument = std::make_shared<TranscriptRuntimeDocument>();
    runtimeDocument->mtimeMs = mtimeMs;
    runtimeDocument->fileSize = fileSize;
    runtimeDocument->sections = buildTranscriptSectionsFromDocument(document);
    runtimeDocument->sentenceRunsBySpeaker =
        buildSpeakerSentenceRunsFromDocument(document);

    {
        QMutexLocker locker(&transcriptJsonCacheMutex());
        transcriptJsonCacheByPath().insert(
            absolutePath,
            TranscriptJsonCacheEntry{
                mtimeMs, fileSize, nextValidationMs, document});
    }
    {
        QMutexLocker locker(&transcriptRuntimeCacheMutex());
        transcriptRuntimeCacheByPath().insert(
            absolutePath,
            TranscriptRuntimeCacheEntry{
                mtimeMs, fileSize, nextValidationMs, runtimeDocument});
    }
    invalidateTranscriptSpeakerProfileCache(absolutePath);
    return true;
}

std::shared_ptr<const TranscriptRuntimeDocument> loadTranscriptRuntimeDocument(const QString& transcriptPath)
{
    if (transcriptPath.trimmed().isEmpty()) {
        return {};
    }

    const qint64 nowMs = monotonicNowMs();
    {
        QMutexLocker locker(&transcriptRuntimeCacheMutex());
        const auto cached = transcriptRuntimeCacheByPath().constFind(transcriptPath);
        if (cached != transcriptRuntimeCacheByPath().cend() &&
            nowMs < cached->nextValidationMs) {
            return cached->document;
        }
    }

    const QFileInfo info(transcriptPath);
    if (!info.exists() || !info.isFile()) {
        QMutexLocker locker(&transcriptRuntimeCacheMutex());
        transcriptRuntimeCacheByPath().insert(
            transcriptPath,
            TranscriptRuntimeCacheEntry{-1,
                                        -1,
                                        nowMs + kTranscriptFilesystemRefreshMs,
                                        {}});
        return {};
    }
    const qint64 mtimeMs = info.lastModified().toMSecsSinceEpoch();
    const qint64 fileSize = info.size();
    {
        QMutexLocker locker(&transcriptRuntimeCacheMutex());
        auto it = transcriptRuntimeCacheByPath().find(transcriptPath);
        if (it != transcriptRuntimeCacheByPath().end() &&
            it->mtimeMs == mtimeMs &&
            it->fileSize == fileSize &&
            it->document) {
            it->nextValidationMs = nowMs + kTranscriptFilesystemRefreshMs;
            return it->document;
        }
    }

    auto runtimeDocument = std::make_shared<TranscriptRuntimeDocument>();
    if (!editor::loadTranscriptRuntimeSidecar(transcriptPath, mtimeMs, fileSize, runtimeDocument.get())) {
        QJsonDocument transcriptDoc;
        if (!loadTranscriptJsonWithCache(transcriptPath, &transcriptDoc) || !transcriptDoc.isObject()) {
            QMutexLocker locker(&transcriptRuntimeCacheMutex());
            transcriptRuntimeCacheByPath().insert(
                transcriptPath,
                TranscriptRuntimeCacheEntry{mtimeMs,
                                            fileSize,
                                            nowMs + kTranscriptFilesystemRefreshMs,
                                            {}});
            return {};
        }

        runtimeDocument->mtimeMs = mtimeMs;
        runtimeDocument->fileSize = fileSize;
        runtimeDocument->sections = buildTranscriptSectionsFromDocument(transcriptDoc);
        runtimeDocument->sentenceRunsBySpeaker = buildSpeakerSentenceRunsFromDocument(transcriptDoc);
        editor::writeTranscriptRuntimeSidecar(transcriptPath, *runtimeDocument);
    }

    {
        QMutexLocker locker(&transcriptRuntimeCacheMutex());
        TranscriptRuntimeCacheEntry& entry = transcriptRuntimeCacheByPath()[transcriptPath];
        entry.mtimeMs = mtimeMs;
        entry.fileSize = fileSize;
        entry.nextValidationMs = nowMs + kTranscriptFilesystemRefreshMs;
        entry.document = runtimeDocument;
    }
    return runtimeDocument;
}

std::shared_ptr<const TranscriptRuntimeDocument> cachedTranscriptRuntimeDocumentMemoryOnly(
    const QString& transcriptPath)
{
    const QString trimmedPath = transcriptPath.trimmed();
    if (trimmedPath.isEmpty()) {
        return {};
    }
    QMutexLocker locker(&transcriptRuntimeCacheMutex());
    const auto it = transcriptRuntimeCacheByPath().constFind(trimmedPath);
    if (it == transcriptRuntimeCacheByPath().cend()) {
        return {};
    }
    return it->document;
}

QVector<TranscriptSection> loadTranscriptSections(const QString& transcriptPath) {
    const std::shared_ptr<const TranscriptRuntimeDocument> runtimeDocument =
        loadTranscriptRuntimeDocument(transcriptPath);
    if (!runtimeDocument) {
        return {};
    }
    return runtimeDocument->sections;
}

QVector<TranscriptSection> transcriptSectionsFromDocument(const QJsonDocument& document) {
    if (!document.isObject()) {
        return {};
    }
    return buildTranscriptSectionsFromDocument(document);
}

QPointF transcriptSpeakerLocationForSourceFrame(const QString& transcriptPath,
                                                const QVector<TranscriptSection>& sections,
                                                int64_t sourceFrame,
                                                bool* okOut) {
    QElapsedTimer lookupTimer;
    lookupTimer.start();
    speakerTrackingLookupCount().fetch_add(1);
    if (okOut) {
        *okOut = false;
    }
    if (transcriptPath.isEmpty() || sections.isEmpty()) {
        return {};
    }

    const QString speakerId = activeSpeakerForSourceFrame(sections, sourceFrame);
    if (speakerId.isEmpty()) {
        return {};
    }

    const qint64 mtimeMs = transcriptJsonRevisionWithBoundedRefresh(transcriptPath);
    SpeakerProfileRuntime runtime;
    bool found = false;
    {
        QMutexLocker locker(&speakerProfileCacheMutex());
        SpeakerProfileCacheEntry& entry = speakerProfileCacheByPath()[transcriptPath];
        if (entry.mtimeMs != mtimeMs) {
            speakerTrackingCacheMissCount().fetch_add(1);
            entry.mtimeMs = mtimeMs;
            entry.profilesBySpeaker = parseSpeakerProfiles(transcriptPath);
        } else {
            speakerTrackingCacheHitCount().fetch_add(1);
        }
        auto profileIt = entry.profilesBySpeaker.constFind(speakerId);
        if (profileIt != entry.profilesBySpeaker.constEnd()) {
            runtime = profileIt.value();
            found = true;
        }
    }

    if (!found) {
        return {};
    }

    if (!runtime.trackingEnabled) {
        speakerTrackingLookupNsTotal().fetch_add(qMax<qint64>(0, lookupTimer.nsecsElapsed()));
        return QPointF();
    }
    const QPointF location = evaluateSpeakerLocation(runtime, sourceFrame);
    speakerTrackingResolvedCount().fetch_add(1);
    if (okOut) {
        *okOut = true;
    }
    speakerTrackingLookupNsTotal().fetch_add(qMax<qint64>(0, lookupTimer.nsecsElapsed()));
    return location;
}

bool transcriptSpeakerTrackingSampleForClipFileAtSourceFrame(const QString& clipFilePath,
                                                             const QString& speakerId,
                                                             int64_t sourceFrame,
                                                             qreal minConfidence,
                                                             QPointF* locationOut,
                                                             qreal* boxSizeOut) {
    if (locationOut) {
        *locationOut = QPointF();
    }
    if (boxSizeOut) {
        *boxSizeOut = -1.0;
    }
    const QString normalizedSpeakerId = speakerId.trimmed();
    if (clipFilePath.isEmpty() || normalizedSpeakerId.isEmpty() || sourceFrame < 0) {
        return false;
    }
    const QString transcriptPath = activeTranscriptPathForClipFile(clipFilePath);
    if (transcriptPath.isEmpty()) {
        return false;
    }
    const qint64 mtimeMs = transcriptJsonRevisionWithBoundedRefresh(transcriptPath);
    SpeakerProfileRuntime runtime;
    bool found = false;
    {
        QMutexLocker locker(&speakerProfileCacheMutex());
        SpeakerProfileCacheEntry& entry = speakerProfileCacheByPath()[transcriptPath];
        if (entry.mtimeMs != mtimeMs) {
            entry.mtimeMs = mtimeMs;
            entry.profilesBySpeaker = parseSpeakerProfiles(transcriptPath);
        }
        auto profileIt = entry.profilesBySpeaker.constFind(normalizedSpeakerId);
        if (profileIt != entry.profilesBySpeaker.constEnd()) {
            runtime = profileIt.value();
            found = true;
        }
    }
    if (!found) {
        return false;
    }
    return evaluateSpeakerTrackingSample(
        runtime, sourceFrame, minConfidence, locationOut, boxSizeOut);
}

bool transcriptSpeakerTrackingSampleForClipFileAtSourceFrameMemoryOnly(
    const QString& clipFilePath,
    const QString& speakerId,
    int64_t sourceFrame,
    qreal minConfidence,
    QPointF* locationOut,
    qreal* boxSizeOut)
{
    if (locationOut) {
        *locationOut = QPointF();
    }
    if (boxSizeOut) {
        *boxSizeOut = -1.0;
    }
    const QString normalizedSpeakerId = speakerId.trimmed();
    if (clipFilePath.isEmpty() || normalizedSpeakerId.isEmpty() || sourceFrame < 0) {
        return false;
    }
    const QString transcriptPath = activeTranscriptPathForClipFile(clipFilePath);
    if (transcriptPath.isEmpty()) {
        return false;
    }

    SpeakerProfileRuntime runtime;
    bool found = false;
    {
        QMutexLocker locker(&speakerProfileCacheMutex());
        const auto entryIt = speakerProfileCacheByPath().constFind(transcriptPath);
        if (entryIt != speakerProfileCacheByPath().constEnd()) {
            const auto profileIt = entryIt->profilesBySpeaker.constFind(normalizedSpeakerId);
            if (profileIt != entryIt->profilesBySpeaker.constEnd()) {
                runtime = profileIt.value();
                found = true;
            }
        }
    }
    if (!found) {
        return false;
    }
    return evaluateSpeakerTrackingSample(
        runtime, sourceFrame, minConfidence, locationOut, boxSizeOut);
}

QString transcriptActiveSpeakerForClipFileAtSourceFrame(const QString& clipFilePath,
                                                        int64_t sourceFrame)
{
    if (clipFilePath.isEmpty() || sourceFrame < 0) {
        return QString();
    }
    const QString transcriptPath = activeTranscriptPathForClipFile(clipFilePath);
    if (transcriptPath.isEmpty()) {
        return QString();
    }
    const std::shared_ptr<const TranscriptRuntimeDocument> runtimeDocument =
        loadTranscriptRuntimeDocument(transcriptPath);
    if (!runtimeDocument) {
        return QString();
    }
    return activeSpeakerForSourceFrame(runtimeDocument->sections, sourceFrame).trimmed();
}

QString transcriptActiveSpeakerForClipFileAtSourceFrameMemoryOnly(const QString& clipFilePath,
                                                                  int64_t sourceFrame)
{
    if (clipFilePath.isEmpty() || sourceFrame < 0) {
        return QString();
    }
    const QString transcriptPath = activeTranscriptPathForClipFile(clipFilePath);
    if (transcriptPath.isEmpty()) {
        return QString();
    }
    const std::shared_ptr<const TranscriptRuntimeDocument> runtimeDocument =
        cachedTranscriptRuntimeDocumentMemoryOnly(transcriptPath);
    if (!runtimeDocument) {
        return QString();
    }
    return activeSpeakerForSourceFrame(runtimeDocument->sections, sourceFrame).trimmed();
}

bool transcriptSpeakerGradingForClipFileAtSourceFrame(
    const QString& clipFilePath,
    int64_t sourceFrame,
    TimelineClip::GradingKeyframe* gradingOut)
{
    if (!gradingOut) return false;
    const QString transcriptPath = activeTranscriptPathForClipFile(clipFilePath);
    QJsonDocument document;
    const std::shared_ptr<const TranscriptRuntimeDocument> runtimeDocument =
        loadTranscriptRuntimeDocument(transcriptPath);
    if (transcriptPath.isEmpty() || !runtimeDocument ||
        !loadTranscriptJsonCached(transcriptPath, &document) || !document.isObject()) {
        return false;
    }
    const QString speakerId = activeSpeakerForSourceFrame(runtimeDocument->sections, sourceFrame).trimmed();
    const QJsonObject grading = document.object()
        .value(QStringLiteral("speaker_profiles")).toObject()
        .value(speakerId).toObject()
        .value(QStringLiteral("grading")).toObject();
    if (speakerId.isEmpty() || !grading.value(QStringLiteral("enabled")).toBool(false)) return false;
    TimelineClip::GradingKeyframe result;
    result.brightness = qBound(-2.0, grading.value(QStringLiteral("brightness")).toDouble(0.0), 2.0);
    result.contrast = qBound(0.0, grading.value(QStringLiteral("contrast")).toDouble(1.0), 4.0);
    result.saturation = qBound(0.0, grading.value(QStringLiteral("saturation")).toDouble(1.0), 4.0);
    *gradingOut = result;
    return true;
}

bool transcriptActiveSpeakerTrackingSampleForClipFileAtSourceFrame(const QString& clipFilePath,
                                                                   int64_t sourceFrame,
                                                                   qreal minConfidence,
                                                                   QPointF* locationOut,
                                                                   qreal* boxSizeOut,
                                                                   QString* speakerIdOut)
{
    if (speakerIdOut) {
        speakerIdOut->clear();
    }
    const QString speakerId =
        transcriptActiveSpeakerForClipFileAtSourceFrame(clipFilePath, sourceFrame);
    if (speakerId.isEmpty()) {
        if (locationOut) {
            *locationOut = QPointF();
        }
        if (boxSizeOut) {
            *boxSizeOut = -1.0;
        }
        return false;
    }
    if (speakerIdOut) {
        *speakerIdOut = speakerId;
    }
    return transcriptSpeakerTrackingSampleForClipFileAtSourceFrame(
        clipFilePath, speakerId, sourceFrame, minConfidence, locationOut, boxSizeOut);
}

void invalidateTranscriptSpeakerProfileCache(const QString& transcriptPath) {
    QMutexLocker locker(&speakerProfileCacheMutex());
    if (transcriptPath.isEmpty()) {
        speakerProfileCacheByPath().clear();
        speakerIdentityCacheByPath().clear();
    } else {
        speakerProfileCacheByPath().remove(transcriptPath);
        speakerIdentityCacheByPath().remove(transcriptPath);
    }
}

void invalidateTranscriptJsonCache(const QString& transcriptPath)
{
    {
        QMutexLocker locker(&transcriptJsonCacheMutex());
        if (transcriptPath.isEmpty()) {
            transcriptJsonCacheByPath().clear();
        } else {
            transcriptJsonCacheByPath().remove(transcriptPath);
        }
    }
    {
        QMutexLocker locker(&transcriptRuntimeCacheMutex());
        if (transcriptPath.isEmpty()) {
            transcriptRuntimeCacheByPath().clear();
        } else {
            transcriptRuntimeCacheByPath().remove(transcriptPath);
        }
    }
    clearTranscriptPathDiscoveryCache();
}

QString transcriptSpeakerTitleForSourceFrame(const QString& transcriptPath,
                                             const QVector<TranscriptSection>& sections,
                                             int64_t sourceFrame,
                                             const TranscriptOverlayTiming& timing) {
    const QString speakerId = transcriptOverlaySpeakerAtSourceFrame(sections, sourceFrame, nullptr, timing);
    if (speakerId.isEmpty() || transcriptPath.isEmpty()) {
        return QString();
    }

    const qint64 mtimeMs = transcriptJsonRevisionWithBoundedRefresh(transcriptPath);
    QMutexLocker locker(&speakerProfileCacheMutex());
    SpeakerIdentityCacheEntry& entry = speakerIdentityCacheByPath()[transcriptPath];
    if (entry.mtimeMs != mtimeMs) {
        entry.mtimeMs = mtimeMs;
        entry.titleBySpeaker = parseSpeakerTitles(transcriptPath);
    }
    const QString title = entry.titleBySpeaker.value(speakerId).trimmed();
    if (!title.isEmpty()) {
        return title;
    }
    return speakerId;
}

QString transcriptSpeakerSentenceForSourceFrame(const TranscriptRuntimeDocument& runtimeDocument,
                                                const QString& speakerId,
                                                int64_t sourceFrame)
{
    const QString normalizedSpeakerId = speakerId.trimmed();
    if (normalizedSpeakerId.isEmpty()) {
        return QStringLiteral("No sentence available.");
    }

    const QVector<TranscriptSentenceRun> runs =
        runtimeDocument.sentenceRunsBySpeaker.value(normalizedSpeakerId);
    if (runs.isEmpty()) {
        return QStringLiteral("No sentence found for this speaker.");
    }

    int bestIndex = -1;
    int64_t bestDistance = std::numeric_limits<int64_t>::max();
    for (int i = 0; i < runs.size(); ++i) {
        const TranscriptSentenceRun& run = runs.at(i);
        if (sourceFrame >= run.startFrame && sourceFrame <= run.endFrame) {
            bestIndex = i;
            break;
        }
        const int64_t distance =
            (sourceFrame < run.startFrame)
                ? (run.startFrame - sourceFrame)
                : (sourceFrame - run.endFrame);
        if (distance < bestDistance) {
            bestDistance = distance;
            bestIndex = i;
        }
    }

    if (bestIndex < 0 || bestIndex >= runs.size()) {
        return QStringLiteral("No sentence found for this speaker.");
    }
    return runs.at(bestIndex).text;
}

SpeakerProfile transcriptSpeakerProfileForSourceFrame(const QString& transcriptPath,
                                                      const QVector<TranscriptSection>& sections,
                                                      int64_t sourceFrame,
                                                      const TranscriptOverlayTiming& timing) {
    const QString speakerId = transcriptOverlaySpeakerAtSourceFrame(sections, sourceFrame, nullptr, timing);
    if (speakerId.isEmpty() || transcriptPath.isEmpty()) {
        return {};
    }

    QJsonDocument transcriptDoc;
    if (!loadTranscriptJsonWithCache(transcriptPath, &transcriptDoc) || !transcriptDoc.isObject()) {
        return {};
    }

    const QJsonObject profilesObj =
        transcriptDoc.object().value(QStringLiteral("speaker_profiles")).toObject();
    return speakerProfileFromJson(speakerId, profilesObj.value(speakerId).toObject());
}

QJsonObject transcriptSpeakerTrackingConfigSnapshot() {
    return QJsonObject{
        {QStringLiteral("max_speed_permille_per_frame"), speakerTrackingMaxSpeedPermillePerFrame().load()},
        {QStringLiteral("smoothing_permille"), speakerTrackingSmoothingPermille().load()},
        {QStringLiteral("kalman_enabled"), speakerTrackingKalmanEnabled().load() != 0},
        {QStringLiteral("kalman_process_noise_permille"), speakerTrackingKalmanProcessNoisePermille().load()},
        {QStringLiteral("kalman_measurement_noise_permille"),
         speakerTrackingKalmanMeasurementNoisePermille().load()},
        {QStringLiteral("auto_track_step_frames"),
         speakerTrackingAutoTrackStepFrames().load()}
    };
}

bool applyTranscriptSpeakerTrackingConfigPatch(const QJsonObject& patch, QString* errorOut) {
    auto parseBoundedInt = [&](const QString& key, int minValue, int maxValue, std::atomic<int>* target) -> bool {
        if (!patch.contains(key)) {
            return true;
        }
        bool ok = false;
        const int value = patch.value(key).toVariant().toInt(&ok);
        if (!ok || value < minValue || value > maxValue) {
            if (errorOut) {
                *errorOut = QStringLiteral("%1 must be between %2 and %3").arg(key).arg(minValue).arg(maxValue);
            }
            return false;
        }
        target->store(value);
        return true;
    };
    auto parseBool = [&](const QString& key, std::atomic<int>* target) -> bool {
        if (!patch.contains(key)) {
            return true;
        }
        if (!patch.value(key).isBool()) {
            if (errorOut) {
                *errorOut = QStringLiteral("%1 must be a boolean").arg(key);
            }
            return false;
        }
        target->store(patch.value(key).toBool(false) ? 1 : 0);
        return true;
    };
    if (!parseBoundedInt(QStringLiteral("max_speed_permille_per_frame"), 1, 1000,
                         &speakerTrackingMaxSpeedPermillePerFrame()) ||
        !parseBoundedInt(QStringLiteral("smoothing_permille"), 0, 1000,
                         &speakerTrackingSmoothingPermille()) ||
        !parseBool(QStringLiteral("kalman_enabled"), &speakerTrackingKalmanEnabled()) ||
        !parseBoundedInt(QStringLiteral("kalman_process_noise_permille"), 1, 10000,
                         &speakerTrackingKalmanProcessNoisePermille()) ||
        !parseBoundedInt(QStringLiteral("kalman_measurement_noise_permille"), 1, 10000,
                         &speakerTrackingKalmanMeasurementNoisePermille()) ||
        !parseBoundedInt(QStringLiteral("auto_track_step_frames"), 1, 120,
                         &speakerTrackingAutoTrackStepFrames())) {
        return false;
    }
    return true;
}

QJsonObject transcriptSpeakerTrackingProfilingSnapshot() {
    const qint64 lookups = speakerTrackingLookupCount().load();
    const qint64 resolved = speakerTrackingResolvedCount().load();
    const qint64 hits = speakerTrackingCacheHitCount().load();
    const qint64 misses = speakerTrackingCacheMissCount().load();
    const qint64 totalNs = speakerTrackingLookupNsTotal().load();
    return QJsonObject{
        {QStringLiteral("lookup_count"), lookups},
        {QStringLiteral("resolved_count"), resolved},
        {QStringLiteral("cache_hit_count"), hits},
        {QStringLiteral("cache_miss_count"), misses},
        {QStringLiteral("cache_hit_rate"), (hits + misses) > 0 ? static_cast<double>(hits) / static_cast<double>(hits + misses) : 0.0},
        {QStringLiteral("avg_lookup_us"), lookups > 0 ? static_cast<double>(totalNs) / static_cast<double>(lookups) / 1000.0 : 0.0}
    };
}

void resetTranscriptSpeakerTrackingProfiling() {
    speakerTrackingLookupCount().store(0);
    speakerTrackingResolvedCount().store(0);
    speakerTrackingCacheHitCount().store(0);
    speakerTrackingCacheMissCount().store(0);
    speakerTrackingLookupNsTotal().store(0);
}
