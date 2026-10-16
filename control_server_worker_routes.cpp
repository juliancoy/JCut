#include "control_server_worker.h"
#include "capabilities_detector.h"

#include "build_info.h"
#include "clip_serialization.h"
#include "control_server_media_diag.h"
#include "control_server_ui_utils.h"
#include "debug_controls.h"
#include "editor_document_core_json.h"
#include "editor.h"
#include "editor_shared.h"
#include "editor_shared_render_sync.h"
#include "editor_shared_transcript.h"
#include "render_runtime_controls.h"
#include "speaker_track_assignment_service.h"
#include "transcript_engine.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProcess>
#include <QSpinBox>
#include <QTableWidget>
#include <QTcpSocket>
#include <QUrlQuery>

#include <algorithm>
#include <cmath>
#include <limits>

namespace control_server {
namespace {

bool stateSnapshotLooksCoherent(const QJsonObject& snapshot, const QJsonObject& fastSnapshot)
{
    if (snapshot.isEmpty()) {
        return false;
    }
    const bool playbackActive = fastSnapshot.value(QStringLiteral("playback_active")).toBool(false);
    const qint64 fastCurrentFrame = fastSnapshot.value(QStringLiteral("current_frame")).toInteger(0);
    const bool statePlaying = snapshot.value(QStringLiteral("playing")).toBool(false);
    const qint64 stateCurrentFrame = snapshot.value(QStringLiteral("currentFrame")).toInteger(0);
    const qint64 fastStateRevision = fastSnapshot.value(QStringLiteral("state_revision")).toInteger(-1);
    const qint64 snapshotStateRevision = snapshot.value(QStringLiteral("stateRevision")).toInteger(-2);
    const QJsonArray timeline = snapshot.value(QStringLiteral("timeline")).toArray();
    const QString selectedClipId = snapshot.value(QStringLiteral("selectedClipId")).toString().trimmed();
    if (fastStateRevision >= 0 && snapshotStateRevision != fastStateRevision) {
        return false;
    }
    if ((playbackActive || fastCurrentFrame > 0) && timeline.isEmpty()) {
        return false;
    }
    if (!timeline.isEmpty() && selectedClipId.isEmpty() && playbackActive) {
        return false;
    }
    if (playbackActive) {
        if (!statePlaying) {
            return false;
        }
        if (qAbs(stateCurrentFrame - fastCurrentFrame) > 2) {
            return false;
        }
    }
    return true;
}

QJsonObject selectedClipObjectFromState(const QJsonObject& state)
{
    QJsonObject selected = state.value(QStringLiteral("selectedClip")).toObject();
    if (!selected.isEmpty()) {
        return selected;
    }
    const QString selectedClipId = state.value(QStringLiteral("selectedClipId")).toString().trimmed();
    const QJsonArray timeline = state.value(QStringLiteral("timeline")).toArray();
    for (const QJsonValue& value : timeline) {
        const QJsonObject clip = value.toObject();
        if (clip.value(QStringLiteral("id")).toString().trimmed() == selectedClipId) {
            return clip;
        }
    }
    return {};
}

QString absoluteClipFilePathFromState(const QJsonObject& state, const QJsonObject& clip)
{
    const QString filePath = clip.value(QStringLiteral("filePath")).toString().trimmed();
    if (filePath.isEmpty()) {
        return {};
    }
    const QFileInfo fileInfo(filePath);
    if (fileInfo.isAbsolute()) {
        return fileInfo.absoluteFilePath();
    }
    const QString mediaRoot = state.value(QStringLiteral("mediaRoot")).toString().trimmed();
    if (!mediaRoot.isEmpty()) {
        return QFileInfo(QDir(mediaRoot).filePath(filePath)).absoluteFilePath();
    }
    return fileInfo.absoluteFilePath();
}

QVector<RenderSyncMarker> renderSyncMarkersFromState(const QJsonObject& state)
{
    QVector<RenderSyncMarker> markers;
    const QJsonArray markerArray = state.value(QStringLiteral("renderSyncMarkers")).toArray();
    markers.reserve(markerArray.size());
    for (const QJsonValue& value : markerArray) {
        const QJsonObject markerObject = value.toObject();
        RenderSyncMarker marker;
        marker.clipId = markerObject.value(QStringLiteral("clipId")).toString().trimmed();
        marker.frame = markerObject.value(QStringLiteral("frame")).toInteger(0);
        marker.action =
            renderSyncActionFromString(markerObject.value(QStringLiteral("action")).toString());
        marker.count = qMax(1, markerObject.value(QStringLiteral("count")).toInt(1));
        if (!marker.clipId.isEmpty()) {
            markers.push_back(marker);
        }
    }
    return markers;
}

QJsonObject speakerFlowClipPayloadForRoute(const QJsonObject& transcriptRoot, const QString& clipId)
{
    const QJsonObject speakerFlow = transcriptRoot.value(QStringLiteral("speaker_flow")).toObject();
    return speakerFlow.value(QStringLiteral("clips")).toObject().value(clipId.trimmed()).toObject();
}

QJsonObject speakerFlowClipSummaryForRoute(const QJsonObject& clipPayload)
{
    const QJsonObject resolved = clipPayload.value(QStringLiteral("resolved_current")).toObject();
    const QJsonObject trackMemory = clipPayload.value(QStringLiteral("track_memory")).toObject();
    return QJsonObject{
        {QStringLiteral("has_payload"), !clipPayload.isEmpty()},
        {QStringLiteral("updated_at_utc"), clipPayload.value(QStringLiteral("updated_at_utc")).toString()},
        {QStringLiteral("has_resolved_current"), !resolved.isEmpty()},
        {QStringLiteral("section_track_map_count"),
         resolved.value(QStringLiteral("section_track_map")).toArray().size()},
        {QStringLiteral("track_memory_count"), trackMemory.size()},
        {QStringLiteral("omitted_large_fields"),
         QJsonArray{QStringLiteral("track_memory"), QStringLiteral("resolved_current")}}
    };
}

QJsonArray sectionTrackMapForRoute(const QJsonObject& transcriptRoot, const QString& clipId)
{
    const QJsonObject clipPayload = speakerFlowClipPayloadForRoute(transcriptRoot, clipId);
    QJsonArray rows =
        clipPayload.value(QStringLiteral("resolved_current"))
            .toObject()
            .value(QStringLiteral("section_track_map"))
            .toArray();
    if (rows.isEmpty()) {
        rows = clipPayload.value(QStringLiteral("section_track_map")).toArray();
    }
    return rows;
}

QString speakerDisplayNameForRoute(const QJsonObject& transcriptRoot, const QString& speakerId)
{
    const QString trimmed = speakerId.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    const QJsonObject profiles = transcriptRoot.value(QStringLiteral("speaker_profiles")).toObject();
    const QJsonObject profile = profiles.value(trimmed).toObject();
    for (const QString& key : {QStringLiteral("display_name"),
                              QStringLiteral("name"),
                              QStringLiteral("label"),
                              QStringLiteral("speaker_name")}) {
        const QString value = profile.value(key).toString().trimmed();
        if (!value.isEmpty()) {
            return value;
        }
    }
    return trimmed;
}

QString canonicalTrackStreamIdForRoute(int trackId, const QString& streamId)
{
    const QString trimmed = streamId.trimmed();
    if (trackId >= 0 && (trimmed.isEmpty() || trimmed == QStringLiteral("raw_detection"))) {
        return QStringLiteral("T%1").arg(trackId);
    }
    return trimmed;
}

QJsonObject decorateTrackMapRowForRoute(QJsonObject row, const QJsonObject& transcriptRoot)
{
    QString speakerId = row.value(QStringLiteral("speaker_id")).toString().trimmed();
    if (speakerId.isEmpty()) {
        speakerId = row.value(QStringLiteral("identity_id")).toString().trimmed();
    }
    if (!speakerId.isEmpty()) {
        row[QStringLiteral("speaker_display_name")] =
            speakerDisplayNameForRoute(transcriptRoot, speakerId);
    }
    const int64_t startFrame = row.value(QStringLiteral("start_frame")).toInteger(-1);
    const int64_t endFrame = row.value(QStringLiteral("end_frame")).toInteger(-1);
    if (startFrame >= 0 && endFrame >= startFrame) {
        row[QStringLiteral("section_key_resolved")] =
            QStringLiteral("%1|%2|%3").arg(speakerId).arg(startFrame).arg(endFrame);
    }
    QJsonArray tracks = row.value(QStringLiteral("tracks")).toArray();
    if (tracks.isEmpty()) {
        const int trackId = row.value(QStringLiteral("track_id")).toInt(-1);
        const QString streamId =
            canonicalTrackStreamIdForRoute(trackId, row.value(QStringLiteral("stream_id")).toString());
        if (trackId >= 0 || !streamId.isEmpty()) {
            tracks.push_back(QJsonObject{
                {QStringLiteral("track_id"), trackId},
                {QStringLiteral("stream_id"), streamId},
                {QStringLiteral("source_frame"), row.value(QStringLiteral("source_frame")).toInteger(0)},
                {QStringLiteral("x"), row.value(QStringLiteral("x")).toDouble(0.5)},
                {QStringLiteral("y"), row.value(QStringLiteral("y")).toDouble(0.5)},
                {QStringLiteral("box"), row.value(QStringLiteral("box")).toDouble(0.2)}
            });
        }
    }
    QJsonArray trackIds;
    QJsonArray normalizedTracks;
    for (const QJsonValue& value : tracks) {
        QJsonObject track = value.toObject();
        const int trackId = track.value(QStringLiteral("track_id")).toInt(-1);
        track[QStringLiteral("stream_id")] =
            canonicalTrackStreamIdForRoute(trackId, track.value(QStringLiteral("stream_id")).toString());
        if (trackId >= 0) {
            trackIds.push_back(trackId);
        }
        normalizedTracks.push_back(track);
    }
    if (!normalizedTracks.isEmpty()) {
        tracks = normalizedTracks;
        row[QStringLiteral("tracks")] = tracks;
        row[QStringLiteral("track_ids")] = trackIds;
        const int rowTrackId = row.value(QStringLiteral("track_id")).toInt(-1);
        row[QStringLiteral("stream_id")] =
            canonicalTrackStreamIdForRoute(rowTrackId, row.value(QStringLiteral("stream_id")).toString());
    }
    return row;
}

QJsonArray decorateTrackMapRowsForRoute(const QJsonArray& rows, const QJsonObject& transcriptRoot)
{
    QJsonArray decorated;
    for (const QJsonValue& value : rows) {
        decorated.push_back(decorateTrackMapRowForRoute(value.toObject(), transcriptRoot));
    }
    return decorated;
}

QJsonObject sectionAssignmentForRoute(const QJsonArray& sectionMap,
                                      const QString& sectionKey,
                                      const QString& speakerId,
                                      int64_t startFrame,
                                      int64_t endFrame)
{
    for (const QJsonValue& value : sectionMap) {
        const QJsonObject row = value.toObject();
        const QString rowKey = row.value(QStringLiteral("section_key")).toString().trimmed();
        if (!rowKey.isEmpty() && rowKey == sectionKey) {
            return row;
        }
        if (row.value(QStringLiteral("speaker_id")).toString().trimmed() == speakerId &&
            row.value(QStringLiteral("start_frame")).toInteger(-1) == startFrame &&
            row.value(QStringLiteral("end_frame")).toInteger(-1) == endFrame) {
            return row;
        }
    }
    return {};
}

QJsonArray contiguousTranscriptSectionsForRoute(const QJsonObject& transcriptRoot,
                                                const QJsonArray& sectionMap)
{
    QJsonArray sections;
    QString activeSpeakerId;
    int64_t activeStart = -1;
    int64_t activeEnd = -1;
    int wordCount = 0;

    auto flush = [&]() {
        if (activeSpeakerId.isEmpty() || activeStart < 0 || activeEnd < activeStart) {
            activeSpeakerId.clear();
            activeStart = -1;
            activeEnd = -1;
            wordCount = 0;
            return;
        }
        const QString key =
            QStringLiteral("%1|%2|%3").arg(activeSpeakerId).arg(activeStart).arg(activeEnd);
        QJsonObject row{
            {QStringLiteral("section_key"), key},
            {QStringLiteral("speaker_id"), activeSpeakerId},
            {QStringLiteral("speaker_display_name"),
             speakerDisplayNameForRoute(transcriptRoot, activeSpeakerId)},
            {QStringLiteral("start_frame"), static_cast<qint64>(activeStart)},
            {QStringLiteral("end_frame"), static_cast<qint64>(activeEnd)},
            {QStringLiteral("word_count"), wordCount}
        };
        const QJsonObject assignment =
            sectionAssignmentForRoute(sectionMap, key, activeSpeakerId, activeStart, activeEnd);
        row[QStringLiteral("assigned")] = !assignment.isEmpty();
        if (!assignment.isEmpty()) {
            row[QStringLiteral("assignment")] =
                decorateTrackMapRowForRoute(assignment, transcriptRoot);
        }
        sections.push_back(row);
        activeSpeakerId.clear();
        activeStart = -1;
        activeEnd = -1;
        wordCount = 0;
    };

    const QJsonArray transcriptSections = transcriptRoot.value(QStringLiteral("segments")).toArray();
    for (const QJsonValue& sectionValue : transcriptSections) {
        const QJsonObject section = sectionValue.toObject();
        const QString sectionSpeaker = section.value(QStringLiteral("speaker")).toString().trimmed();
        const QJsonArray words = section.value(QStringLiteral("words")).toArray();
        for (const QJsonValue& wordValue : words) {
            const QJsonObject word = wordValue.toObject();
            if (word.value(QStringLiteral("skipped")).toBool(false)) {
                continue;
            }
            const QString speakerId =
                word.value(QStringLiteral("speaker")).toString(sectionSpeaker).trimmed();
            if (speakerId.isEmpty()) {
                flush();
                continue;
            }
            const int64_t startFrame = static_cast<int64_t>(
                std::floor(word.value(QStringLiteral("start")).toDouble(0.0) *
                           static_cast<double>(kTimelineFps)));
            const int64_t endFrame = static_cast<int64_t>(
                std::ceil(word.value(QStringLiteral("end")).toDouble(0.0) *
                          static_cast<double>(kTimelineFps)));
            if (activeSpeakerId != speakerId) {
                flush();
                activeSpeakerId = speakerId;
                activeStart = startFrame;
                activeEnd = qMax<int64_t>(startFrame, endFrame);
                wordCount = 1;
            } else {
                activeEnd = qMax<int64_t>(activeEnd, endFrame);
                ++wordCount;
            }
        }
        if (!words.isEmpty()) {
            continue;
        }
        if (sectionSpeaker.isEmpty()) {
            flush();
            continue;
        }
        const int64_t startFrame = static_cast<int64_t>(
            std::floor(section.value(QStringLiteral("start")).toDouble(0.0) *
                       static_cast<double>(kTimelineFps)));
        const int64_t endFrame = static_cast<int64_t>(
            std::ceil(section.value(QStringLiteral("end")).toDouble(0.0) *
                      static_cast<double>(kTimelineFps)));
        if (activeSpeakerId != sectionSpeaker) {
            flush();
            activeSpeakerId = sectionSpeaker;
            activeStart = startFrame;
            activeEnd = qMax<int64_t>(startFrame, endFrame);
            wordCount = 1;
        } else {
            activeEnd = qMax<int64_t>(activeEnd, endFrame);
            ++wordCount;
        }
    }
    flush();
    return sections;
}

QByteArray cachedControlServerRootHtml()
{
    static QByteArray cachedHtml;
    static qint64 cachedMtimeMs = std::numeric_limits<qint64>::min();
    const QFileInfo info(QStringLiteral("control_server_webpage.html"));
    const qint64 mtimeMs = info.exists() ? info.lastModified().toMSecsSinceEpoch() : -1;
    if (!cachedHtml.isEmpty() && cachedMtimeMs == mtimeMs) {
        return cachedHtml;
    }
    QFile htmlFile(QStringLiteral("control_server_webpage.html"));
    if (!htmlFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        cachedHtml.clear();
        cachedMtimeMs = mtimeMs;
        return {};
    }
    cachedHtml = htmlFile.readAll();
    cachedMtimeMs = mtimeMs;
    return cachedHtml;
}

void mergePlaybackConfigIntoState(const QJsonObject& playbackConfig, QJsonObject* state) {
    if (!state) {
        return;
    }
    if (!playbackConfig.value(QStringLiteral("ok")).toBool(true)) {
        return;
    }

    if (playbackConfig.contains(QStringLiteral("playback_speed"))) {
        (*state)[QStringLiteral("playbackSpeed")] =
            playbackConfig.value(QStringLiteral("playback_speed")).toDouble(
                state->value(QStringLiteral("playbackSpeed")).toDouble(1.0));
    }
    if (playbackConfig.contains(QStringLiteral("clock_source"))) {
        (*state)[QStringLiteral("playbackClockSource")] =
            playbackConfig.value(QStringLiteral("clock_source")).toString(
                state->value(QStringLiteral("playbackClockSource")).toString(QStringLiteral("auto")));
    }
    if (playbackConfig.contains(QStringLiteral("audio_warp_mode"))) {
        (*state)[QStringLiteral("playbackAudioWarpMode")] =
            playbackConfig.value(QStringLiteral("audio_warp_mode")).toString(
                state->value(QStringLiteral("playbackAudioWarpMode"))
                    .toString(QStringLiteral("disabled")));
    }
    if (playbackConfig.contains(QStringLiteral("playback_loop_enabled"))) {
        (*state)[QStringLiteral("playbackLoopEnabled")] =
            playbackConfig.value(QStringLiteral("playback_loop_enabled")).toBool(
                state->value(QStringLiteral("playbackLoopEnabled")).toBool(false));
    }
}

} // namespace

void ControlServerWorker::onReadyRead(QTcpSocket* socket) {
    m_buffers[socket].append(socket->readAll());
    std::optional<Request> request = tryParseRequest(m_buffers[socket]);
    if (!request.has_value()) {
        return;
    }
    handleRequest(socket, *request);
    m_buffers.remove(socket);
}

QJsonObject ControlServerWorker::fastSnapshot() const {
    return m_fastSnapshotCallback ? m_fastSnapshotCallback() : QJsonObject{};
}

bool ControlServerWorker::uiThreadResponsive(const QJsonObject& snapshot) const {
    if (qEnvironmentVariable("QT_QPA_PLATFORM").contains(QStringLiteral("offscreen"),
                                                         Qt::CaseInsensitive)) {
        return true;
    }
    const qint64 heartbeatAgeMs =
        snapshot.value(QStringLiteral("main_thread_heartbeat_age_ms")).toInteger(-1);
    return heartbeatAgeMs >= 0 && heartbeatAgeMs <= m_uiHeartbeatStaleMs;
}

void ControlServerWorker::writeResponse(QTcpSocket* socket, int statusCode, const QByteArray& body, const QByteArray& contentType) {
    const QByteArray header =
        "HTTP/1.1 " + QByteArray::number(statusCode) + ' ' + reasonPhrase(statusCode).toUtf8() + "\r\n"
        "Content-Type: " + contentType + "\r\n"
        "Content-Length: " + QByteArray::number(body.size()) + "\r\n"
        "Connection: close\r\n\r\n";
    socket->write(header);
    socket->write(body);
    socket->disconnectFromHost();
}

void ControlServerWorker::writeJson(QTcpSocket* socket, int statusCode, const QJsonObject& object) {
    writeResponse(socket, statusCode, jsonBytes(object), "application/json");
}

void ControlServerWorker::writeError(QTcpSocket* socket, int statusCode, const QString& error) {
    writeJson(socket, statusCode, QJsonObject{
        {QStringLiteral("ok"), false},
        {QStringLiteral("error"), error}
    });
}

void ControlServerWorker::noteDemand(const Request& request) {
    const QString path = request.url.path();
    if (request.method == QStringLiteral("GET") && path == QStringLiteral("/project")) {
        markProjectDemand();
    }
    if (request.method == QStringLiteral("GET") && path == QStringLiteral("/history")) {
        markHistoryDemand();
    }
    if (request.method == QStringLiteral("GET") &&
        (path == QStringLiteral("/ui") || path == QStringLiteral("/ui/") ||
         path == QStringLiteral("/menu"))) {
        markUiTreeDemand();
    }
}

bool ControlServerWorker::handleUiBoundRouteGuard(QTcpSocket* socket, const Request& request) {
    const QString path = request.url.path();
    const bool uiBoundRoute =
        (request.method == QStringLiteral("POST") && path == QStringLiteral("/playhead")) ||
        (request.method == QStringLiteral("POST") && path == QStringLiteral("/playback")) ||
        (request.method == QStringLiteral("POST") &&
         (path == QStringLiteral("/ui") ||
          path == QStringLiteral("/ui/") ||
          path == QStringLiteral("/ui/context-action") ||
          path == QStringLiteral("/facedetections/delete-selected") ||
          path == QStringLiteral("/speakers/subtab") ||
          path == QStringLiteral("/ui/table/context-action"))) ||
        (request.method == QStringLiteral("GET") &&
         path == QStringLiteral("/speakers/subtab")) ||
        (request.method == QStringLiteral("GET") &&
         (path == QStringLiteral("/windows") ||
          path == QStringLiteral("/screenshot") || path == QStringLiteral("/menu"))) ||
        ((request.method == QStringLiteral("POST")) &&
         (path == QStringLiteral("/window") || path == QStringLiteral("/menu") || path == QStringLiteral("/click-item") ||
          path == QStringLiteral("/click") || path == QStringLiteral("/profile/reset") ||
          path == QStringLiteral("/ui/profile/reset") ||
          path == QStringLiteral("/clips"))) ||
        ((request.method == QStringLiteral("GET") || request.method == QStringLiteral("POST")) &&
         path == QStringLiteral("/click"));

    if (uiBoundRoute && !uiThreadResponsive(fastSnapshot())) {
        writeError(socket, 503, QStringLiteral("ui thread is unresponsive"));
        return true;
    }
    return false;
}

void ControlServerWorker::handleRequest(QTcpSocket* socket, const Request& request) {
    noteDemand(request);
    if (handleRoot(socket, request)) return;
    if (handleParadigms(socket, request)) return;
    if (handleHealth(socket, request)) return;
    if (handleVersion(socket, request)) return;
    if (handleUiBoundRouteGuard(socket, request)) return;
    if (handlePlayhead(socket, request)) return;
    if (handleStateRoutes(socket, request)) return;
    if (handleProjectRoutes(socket, request)) return;
    if (handleDecodeRoutes(socket, request)) return;
    if (handleHistoryRoutes(socket, request)) return;
    if (handleProfileRoutes(socket, request)) return;
    if (handleThrottleRoutes(socket, request)) return;
    if (handlePlaybackRoutes(socket, request)) return;
    if (handleAudioRoutes(socket, request)) return;
    if (handleDebugRoutes(socket, request)) return;
    if (handleRenderRoutes(socket, request)) return;
    if (handleHardwareRoutes(socket, request)) return;
    if (handleUiRoutes(socket, request)) return;
    handleFallback(socket, request);
}

bool ControlServerWorker::handleRoot(QTcpSocket* socket, const Request& request) {
    if (request.method != QStringLiteral("GET") ||
        (request.url.path() != QStringLiteral("/") && request.url.path() != QStringLiteral("/index.html"))) {
        return false;
    }

    const QByteArray htmlContent = cachedControlServerRootHtml();
    if (!htmlContent.isEmpty()) {
        writeResponse(socket, 200, htmlContent, "text/html; charset=utf-8");
    } else {
        QByteArray simpleHtml = R"(
<!DOCTYPE html>
<html>
<head>
    <title>PanelVid2TikTok Editor Dashboard</title>
    <style>
        body { font-family: Arial, sans-serif; margin: 40px; background: #f0f0f0; }
        .container { max-width: 1200px; margin: 0 auto; background: white; padding: 20px; border-radius: 10px; box-shadow: 0 2px 10px rgba(0,0,0,0.1); }
        h1 { color: #333; }
        .status { padding: 10px; margin: 10px 0; border-radius: 5px; }
        .connected { background: #d4edda; color: #155724; }
        .disconnected { background: #f8d7da; color: #721c24; }
        .endpoint { background: #e2e3e5; padding: 8px; margin: 5px 0; border-radius: 3px; }
    </style>
</head>
<body>
    <div class="container">
        <h1>PanelVid2TikTok Editor Dashboard</h1>
        <p>Real-time monitoring dashboard for the video editor.</p>

        <div class="status connected" id="status">Connected to Control Server</div>

        <h2>Available API Endpoints:</h2>
        <div class="endpoint"><strong>GET /health</strong> - System health status</div>
        <div class="endpoint"><strong>GET /version</strong> - Build information</div>
        <div class="endpoint"><strong>GET /playhead</strong> - Current playback position</div>
        <div class="endpoint"><strong>GET /state</strong> - Editor state snapshot</div>
        <div class="endpoint"><strong>GET /profile</strong> - Performance profiling data</div>
        <div class="endpoint"><strong>GET /profile/startup</strong> - Startup timing breakdown</div>
        <div class="endpoint"><strong>GET /decode/rates</strong> - Decode benchmark for current project media</div>
        <div class="endpoint"><strong>GET /decode/seeks</strong> - Seek benchmark for current project media</div>
        <div class="endpoint"><strong>GET /diag/perf</strong> - Performance diagnostics</div>
        <div class="endpoint"><strong>GET /diag/speakers-refresh</strong> - Lightweight speaker UI refresh timings</div>
        <div class="endpoint"><strong>GET /diag/frame-trace</strong> - Recent frame/heartbeat trace and freeze events</div>
        <div class="endpoint"><strong>GET /diag/stream-timing</strong> - Per-stream timing compared with the master transport and wall clock</div>
        <div class="endpoint"><strong>GET /timeline</strong> - Timeline information</div>
        <div class="endpoint"><strong>GET /project</strong> - Project information</div>
        <div class="endpoint"><strong>GET /history</strong> - History snapshot</div>
        <div class="endpoint"><strong>GET /ui</strong> - UI hierarchy</div>
        <div class="endpoint"><strong>GET /menu</strong> - Active popup menu snapshot, including submenus</div>
        <div class="endpoint"><strong>GET /throttles</strong> - Current throttle configuration</div>
        <div class="endpoint"><strong>GET /playback</strong> - Current playback policy configuration</div>
        <div class="endpoint"><strong>GET /audio</strong> - Audio loading, buffering, and mixer state</div>
        <div class="endpoint"><strong>GET /render/config</strong> - Live export decode-lookahead configuration</div>
        <div class="endpoint"><strong>GET /paradigms</strong> - Architecture organizational paradigms and file positioning</div>
        <div class="endpoint"><strong>GET /facedetections/generator-control</strong> - Selected clip FaceDetections launch control</div>

        <h2>Controls:</h2>
        <div class="endpoint"><strong>POST /playhead</strong> - Set playhead position</div>
        <div class="endpoint"><strong>POST /ui</strong> - Mutate UI widgets/tables by id or selector</div>
        <div class="endpoint"><strong>POST /ui/context-action</strong> - Right-click a widget and trigger a nested context-menu path</div>
        <div class="endpoint"><strong>POST /facedetections/generator-control</strong> - Set selected clip FaceDetections launch profile/workers and runtime preview presentation</div>
        <div class="endpoint"><strong>POST /facedetections/delete-selected</strong> - Delete FaceDetections for the currently selected clip</div>
        <div class="endpoint"><strong>POST /menu</strong> - Trigger an active popup menu action by text or submenu path</div>
        <div class="endpoint"><strong>POST /profile/reset</strong> - Reset profiling stats</div>
        <div class="endpoint"><strong>POST /throttles</strong> - Patch throttle configuration</div>
        <div class="endpoint"><strong>POST /playback</strong> - Patch playback policy configuration</div>
        <div class="endpoint"><strong>POST /render/config</strong> - Patch live export decode-lookahead configuration</div>

        <p>For the full interactive dashboard, ensure <code>control_server_webpage.html</code> exists in the working directory.</p>
    </div>

    <script>
        fetch('/health').then(r => r.json()).then(data => {
            document.getElementById('status').textContent =
                `Connected - PID: ${data.pid}, Port: ${data.port}, Uptime: ${data.uptime_seconds}s`;
        }).catch(err => {
            document.getElementById('status').className = 'status disconnected';
            document.getElementById('status').textContent = 'Disconnected: ' + err.message;
        });
    </script>
</body>
</html>
)";
        writeResponse(socket, 200, simpleHtml, "text/html; charset=utf-8");
    }
    return true;
}

bool ControlServerWorker::handleParadigms(QTcpSocket* socket, const Request& request) {
    if (request.method != QStringLiteral("GET") || request.url.path() != QStringLiteral("/paradigms")) {
        return false;
    }

    static const QByteArray paradigmsHtml = R"(
<!DOCTYPE html>
<html>
<head>
    <meta charset="utf-8" />
    <title>JCut Organizational Paradigms</title>
    <style>
        body { font-family: Arial, sans-serif; margin: 32px; background: #f6f8fa; color: #111827; }
        .container { max-width: 1280px; margin: 0 auto; background: #ffffff; padding: 24px; border-radius: 10px; box-shadow: 0 2px 14px rgba(0,0,0,0.08); }
        h1 { margin-top: 0; }
        .meta { color: #4b5563; margin-bottom: 16px; }
        .chip { display: inline-block; margin: 2px 8px 2px 0; padding: 2px 8px; border-radius: 999px; background: #f3f4f6; }
        table { width: 100%; border-collapse: collapse; margin-top: 16px; font-size: 14px; }
        th, td { border: 1px solid #e5e7eb; padding: 8px 10px; text-align: left; vertical-align: top; }
        th { background: #f9fafb; }
        code { background: #f3f4f6; padding: 1px 4px; border-radius: 4px; }
        .footer { margin-top: 16px; font-size: 13px; color: #4b5563; }
    </style>
</head>
<body>
    <div class="container">
        <h1>Organizational Paradigms</h1>
        <div class="meta">Source of truth: <code>ARCHITECTURE.md</code> / “Organizational Paradigms” + “File Positioning By Paradigm”.</div>

        <div>
            <span class="chip">🟦 Facade/core owner</span>
            <span class="chip">🟩 Satellite/extracted feature owner</span>
            <span class="chip">🟪 Shared helper module/hub</span>
            <span class="chip">🟧 Orchestration/lifecycle responsibility</span>
            <span class="chip">🟥 Runtime engine responsibility</span>
            <span class="chip">🟫 Storage/data-structure responsibility</span>
            <span class="chip">🟨 UI/interaction responsibility</span>
        </div>

        <table>
            <thead>
                <tr>
                    <th>File</th>
                    <th>Vertical Slice</th>
                    <th>Facade/Satellite</th>
                    <th>Primary Role</th>
                    <th>Line-Cap Role</th>
                </tr>
            </thead>
            <tbody>
                <tr><td><code>control_server_worker.cpp</code></td><td>🟦 Core worker</td><td>🟦 Facade</td><td>🟧 Lifecycle/cache/decode state</td><td>🟩 Below cap</td></tr>
                <tr><td><code>control_server_worker_routes.cpp</code></td><td>🟩 HTTP routes</td><td>🟩 Satellite</td><td>🟨 Endpoint handlers</td><td>🟩 Extracted to cap</td></tr>
                <tr><td><code>editor.cpp</code></td><td>🟦 Editor orchestration</td><td>🟦 Facade</td><td>🟧 Startup/wiring</td><td>🟩 Below cap</td></tr>
                <tr><td><code>editor_playback.cpp</code></td><td>🟩 Playback runtime</td><td>🟩 Satellite</td><td>🟥 Playback transport/clocking</td><td>🟩 Extracted to cap</td></tr>
                <tr><td><code>inspector_pane.cpp</code></td><td>🟦 Inspector shell</td><td>🟦 Facade</td><td>🟧 Tab composition</td><td>🟩 Below cap</td></tr>
                <tr><td><code>inspector_pane_secondary_tabs.cpp</code></td><td>🟩 Secondary tabs</td><td>🟩 Satellite</td><td>🟨 Tab builders</td><td>🟩 Extracted to cap</td></tr>
                <tr><td><code>timeline_widget_input.cpp</code></td><td>🟦 Timeline input core</td><td>🟦 Facade</td><td>🟨 Input/drag/wheel</td><td>🟩 Below cap</td></tr>
                <tr><td><code>timeline_widget_context_menu.cpp</code></td><td>🟩 Timeline menu</td><td>🟩 Satellite</td><td>🟨 Context commands</td><td>🟩 Extracted to cap</td></tr>
                <tr><td><code>timeline_cache.cpp</code></td><td>🟦 Cache orchestrator</td><td>🟦 Facade</td><td>🟧 Prefetch/scheduling</td><td>🟩 Below cap</td></tr>
                <tr><td><code>timeline_cache_storage.cpp</code></td><td>🟩 Cache storage</td><td>🟩 Satellite</td><td>🟫 Buffer/cache storage+eviction</td><td>🟩 Extracted to cap</td></tr>
                <tr><td><code>transcript_tab.cpp</code></td><td>🟦 Transcript interaction core</td><td>🟦 Facade</td><td>🟨 Table/edit interactions</td><td>🟩 Below cap</td></tr>
                <tr><td><code>transcript_tab_document.cpp</code></td><td>🟩 Transcript document</td><td>🟩 Satellite</td><td>🟫 Load/parse/version/persist</td><td>🟩 Extracted to cap</td></tr>
                <tr><td><code>speakers_tab.cpp</code></td><td>🟦 Speakers core</td><td>🟦 Facade</td><td>🟧 Wiring/refresh/model summary</td><td>🟩 Below cap</td></tr>
                <tr><td><code>speakers_tab_interactions.cpp</code></td><td>🟩 Speakers interactions</td><td>🟩 Satellite</td><td>🟨 Selection/reference/context actions</td><td>🟩 Extracted to cap</td></tr>
                <tr><td><code>speakers_tab_facedetections_engines.cpp</code></td><td>🟩 FaceDetections engines</td><td>🟩 Satellite</td><td>🟥 Native/docker engine execution</td><td>🟩 Extracted to cap</td></tr>
                <tr><td><code>speakers_tab_facedetections_actions.cpp</code></td><td>🟩 FaceDetections actions</td><td>🟩 Satellite</td><td>🟧 Workflow orchestration + preview framing</td><td>🟩 Extracted to cap</td></tr>
                <tr><td><code>speakers_tab_internal.h</code></td><td>🟪 Shared helper slice</td><td>🟪 Helper module</td><td>🟪 Internal constants/utilities</td><td>🟩 Prevents duplication</td></tr>
            </tbody>
        </table>

        <div class="footer">
            <a href="/">Back to dashboard</a>
        </div>
    </div>
</body>
</html>
)";

    writeResponse(socket, 200, paradigmsHtml, "text/html; charset=utf-8");
    return true;
}

bool ControlServerWorker::handleHealth(QTcpSocket* socket, const Request& request) {
    if (request.method != QStringLiteral("GET") || request.url.path() != QStringLiteral("/health")) {
        return false;
    }

    QJsonObject snapshot = fastSnapshot();
    snapshot[QStringLiteral("ok")] = true;
    snapshot[QStringLiteral("port")] = static_cast<qint64>(m_listenPort);
    snapshot[QStringLiteral("pid")] = snapshot.value(QStringLiteral("pid")).toInteger(static_cast<qint64>(QCoreApplication::applicationPid()));
    writeJson(socket, 200, snapshot);
    return true;
}

bool ControlServerWorker::handleVersion(QTcpSocket* socket, const Request& request) {
    if (request.method != QStringLiteral("GET") || request.url.path() != QStringLiteral("/version")) {
        return false;
    }

    const qint64 uptimeMs = QDateTime::currentMSecsSinceEpoch() - m_startTimeMs;
    writeJson(socket, 200, QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("build_time"), QStringLiteral(EDITOR_BUILD_TIME)},
        {QStringLiteral("commit"), QStringLiteral(EDITOR_GIT_COMMIT)},
        {QStringLiteral("dirty"), QJsonValue(static_cast<bool>(EDITOR_GIT_DIRTY))},
        {QStringLiteral("current_time"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
        {QStringLiteral("uptime_seconds"), uptimeMs / 1000},
        {QStringLiteral("pid"), static_cast<qint64>(QCoreApplication::applicationPid())}
    });
    return true;
}

bool ControlServerWorker::handlePlayhead(QTcpSocket* socket, const Request& request) {
    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/playhead")) {
        const QJsonObject snapshot = fastSnapshot();
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("pid"), snapshot.value(QStringLiteral("pid")).toInteger(static_cast<qint64>(QCoreApplication::applicationPid()))},
            {QStringLiteral("current_frame"), snapshot.value(QStringLiteral("current_frame")).toInteger()},
            {QStringLiteral("playback_active"), snapshot.value(QStringLiteral("playback_active")).toBool()},
            {QStringLiteral("main_thread_heartbeat_age_ms"), snapshot.value(QStringLiteral("main_thread_heartbeat_age_ms")).toInteger(-1)}
        });
        return true;
    }

    if (request.method == QStringLiteral("POST") && request.url.path() == QStringLiteral("/playhead")) {
        const QJsonObject body = QJsonDocument::fromJson(request.body).object();
        const qint64 frame = body.value(QStringLiteral("frame")).toInteger(-1);
        if (frame < 0) {
            writeError(socket, 400, QStringLiteral("invalid frame number"));
            return true;
        }
        bool success = false;
        if (!invokeOnUiThread(m_window, m_uiInvokeTimeoutMs, &success, [this, frame]() {
                if (m_setPlayheadCallback) {
                    m_setPlayheadCallback(frame);
                    return true;
                }
                return false;
            })) {
            writeError(socket, 503, QStringLiteral("timed out waiting for playhead seek"));
            return true;
        }
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), success},
            {QStringLiteral("frame"), frame}
        });
        return true;
    }

    if (request.method == QStringLiteral("POST") && request.url.path() == QStringLiteral("/speakers/sync-playhead")) {
        bool success = false;
        if (!invokeOnUiThread(m_window, m_uiInvokeTimeoutMs, &success, [this]() {
                if (auto* editor = qobject_cast<editor::EditorWindow*>(m_window)) {
                    return editor->syncSpeakersPlayheadForAutomation();
                }
                return false;
            })) {
            writeError(socket, 503, QStringLiteral("timed out waiting for speakers playhead sync"));
            return true;
        }
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), success}
        });
        return true;
    }

    return false;
}

bool ControlServerWorker::handleStateRoutes(QTcpSocket* socket, const Request& request) {
    const auto ensureUsableStateSnapshot = [this](QString* errorOut) {
        const QJsonObject fast = fastSnapshot();
        if (stateSnapshotLooksCoherent(m_lastStateSnapshot, fast)) {
            return true;
        }
        // Large state snapshots canonicalize the complete project graph on the
        // GUI thread. During playback the last completed snapshot remains the
        // authoritative structural view; live transport state comes from the
        // fast snapshot. Never let a polling state client interrupt rendering.
        if (fast.value(QStringLiteral("playback_active")).toBool(false)) {
            if (m_lastStateSnapshot.isEmpty()) {
                return false;
            }
            m_lastStateSnapshot[QStringLiteral("currentFrame")] =
                fast.value(QStringLiteral("current_frame")).toInteger();
            m_lastStateSnapshot[QStringLiteral("playing")] = true;
            return true;
        }
        QString refreshError;
        if (refreshStateCacheFromUi(m_uiInvokeTimeoutMs, &refreshError) &&
            stateSnapshotLooksCoherent(m_lastStateSnapshot, fastSnapshot())) {
            return true;
        }
        if (errorOut) {
            *errorOut = refreshError.isEmpty()
                ? QStringLiteral("state snapshot unavailable; cache warming")
                : refreshError;
        }
        return !m_lastStateSnapshot.isEmpty();
    };

    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/state")) {
        QString error;
        if (!ensureUsableStateSnapshot(&error) || m_lastStateSnapshot.isEmpty()) {
            writeError(socket, 503, error);
            return true;
        }

        QJsonObject state = m_lastStateSnapshot;
        const QJsonObject fast = fastSnapshot();
        if (fast.value(QStringLiteral("playback_active")).toBool(false)) {
            state[QStringLiteral("currentFrame")] =
                fast.value(QStringLiteral("current_frame")).toInteger();
            state[QStringLiteral("playing")] = true;
        }
        QJsonObject playbackConfig;
        if (!fast.value(QStringLiteral("playback_active")).toBool(false)) {
            if (invokeOnUiThread(m_window, m_uiInvokeTimeoutMs, &playbackConfig, [this]() {
                    return m_getPlaybackConfigCallback ? m_getPlaybackConfigCallback() : QJsonObject{};
                })) {
                mergePlaybackConfigIntoState(playbackConfig, &state);
            }
        }
        const QJsonObject selectedResolution = resolveSelectedClipState(state);
        state[QStringLiteral("selectedClip")] =
            selectedResolution.value(QStringLiteral("selectedClip")).toObject();
        state[QStringLiteral("selectedClipId")] =
            selectedResolution.value(QStringLiteral("selectedClipId")).toString();
        state[QStringLiteral("selectedClipResolutionSource")] =
            selectedResolution.value(QStringLiteral("selectedClipResolutionSource")).toString();
        state[QStringLiteral("selectedClipResolutionConsistent")] =
            selectedResolution.value(QStringLiteral("selectedClipResolutionConsistent")).toBool(true);
        m_lastStateSnapshot = state;
        m_lastStateSnapshotMs = QDateTime::currentMSecsSinceEpoch();

        ++m_stateSnapshotServedCachedCount;
        QJsonObject response = state;
        response[QStringLiteral("ok")] = true;
        response[QStringLiteral("state")] = state;
        writeJson(socket, 200, response);
        return true;
    }

    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/state/core")) {
        QString error;
        if (!ensureUsableStateSnapshot(&error) || m_lastStateSnapshot.isEmpty()) {
            writeError(socket, 503, error);
            return true;
        }

        std::string parseError;
        const QByteArray serializedState =
            QJsonDocument(m_lastStateSnapshot).toJson(QJsonDocument::Compact);
        nlohmann::json root;
        try {
            root = nlohmann::json::parse(serializedState.constData());
        } catch (const std::exception& exception) {
            writeError(socket, 500, QStringLiteral("failed to parse cached state: %1")
                                       .arg(QString::fromUtf8(exception.what())));
            return true;
        }

        const std::optional<jcut::EditorDocumentCore> document =
            jcut::editorDocumentCoreFromJson(root, &parseError);
        if (!document.has_value()) {
            writeError(socket, 500, QStringLiteral("failed to build core document: %1")
                                       .arg(QString::fromStdString(parseError)));
            return true;
        }

        const std::string body = jcut::toJson(*document).dump();
        writeResponse(socket, 200, QByteArray::fromStdString(body), "application/json");
        return true;
    }

    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/timeline")) {
        QString error;
        if (!ensureUsableStateSnapshot(&error) || m_lastStateSnapshot.isEmpty()) {
            writeError(socket, 503, error);
            return true;
        }
        ++m_stateSnapshotServedCachedCount;
        const QJsonObject& state = m_lastStateSnapshot;
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("currentFrame"), state.value(QStringLiteral("currentFrame")).toInteger()},
            {QStringLiteral("selectedClipId"), state.value(QStringLiteral("selectedClipId")).toString()},
            {QStringLiteral("timeline"), state.value(QStringLiteral("timeline")).toArray()},
            {QStringLiteral("tracks"), state.value(QStringLiteral("tracks")).toArray()},
            {QStringLiteral("renderSyncMarkers"), state.value(QStringLiteral("renderSyncMarkers")).toArray()},
            {QStringLiteral("timelineZoom"), state.value(QStringLiteral("timelineZoom")).toDouble(4.0)},
            {QStringLiteral("timelineVerticalScroll"), state.value(QStringLiteral("timelineVerticalScroll")).toInteger(0)}
        });
        return true;
    }

    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/tracks")) {
        QString error;
        if (!ensureUsableStateSnapshot(&error) || m_lastStateSnapshot.isEmpty()) {
            writeError(socket, 503, error);
            return true;
        }
        ++m_stateSnapshotServedCachedCount;
        const QJsonObject& state = m_lastStateSnapshot;
        const QJsonArray tracks = state.value(QStringLiteral("tracks")).toArray();
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("count"), tracks.size()},
            {QStringLiteral("tracks"), tracks}
        });
        return true;
    }

    if (request.method == QStringLiteral("GET") &&
        request.url.path() == QStringLiteral("/speaker-flow/track-map")) {
        QString error;
        if (!ensureUsableStateSnapshot(&error) || m_lastStateSnapshot.isEmpty()) {
            writeError(socket, 503, error);
            return true;
        }

        const QJsonObject state = m_lastStateSnapshot;
        const QUrlQuery query(request.url);
        auto decodedQueryItem = [&query](const QString& key) {
            return QUrl::fromPercentEncoding(
                       query.queryItemValue(key, QUrl::FullyEncoded).toUtf8())
                .trimmed();
        };
        auto queryEnabled = [&query](const QString& key) {
            const QString value = query.queryItemValue(key).trimmed().toLower();
            return value == QStringLiteral("1") ||
                   value == QStringLiteral("true") ||
                   value == QStringLiteral("yes") ||
                   value == QStringLiteral("full");
        };
        const QString includeParam = decodedQueryItem(QStringLiteral("include")).toLower();
        const QStringList includeTokens =
            includeParam.split(QLatin1Char(','), Qt::SkipEmptyParts);
        auto includes = [&includeTokens](const QString& token) {
            return includeTokens.contains(token.toLower()) ||
                   includeTokens.contains(QStringLiteral("all")) ||
                   includeTokens.contains(QStringLiteral("full"));
        };
        const bool fullResponse = queryEnabled(QStringLiteral("full")) ||
                                  queryEnabled(QStringLiteral("verbose")) ||
                                  includes(QStringLiteral("all"));
        const bool includeClipPayload = fullResponse || includes(QStringLiteral("clip")) ||
                                        includes(QStringLiteral("speaker_flow_clip"));
        const bool includeSections = fullResponse || includes(QStringLiteral("sections")) ||
                                     includes(QStringLiteral("contiguous_sections"));
        const bool includeIdentityMap = fullResponse || includes(QStringLiteral("identity")) ||
                                        includes(QStringLiteral("track_identity_map"));
        const QJsonObject clip = selectedClipObjectFromState(state);
        QString clipId = decodedQueryItem(QStringLiteral("clipId"));
        if (clipId.isEmpty()) {
            clipId = decodedQueryItem(QStringLiteral("clip_id"));
        }
        if (clipId.isEmpty()) {
            clipId = clip.value(QStringLiteral("id")).toString().trimmed();
        }
        QString clipFilePath = decodedQueryItem(QStringLiteral("filePath"));
        if (clipFilePath.isEmpty()) {
            clipFilePath = decodedQueryItem(QStringLiteral("file_path"));
        }
        if (clipFilePath.isEmpty()) {
            clipFilePath = absoluteClipFilePathFromState(state, clip);
        } else if (!QFileInfo(clipFilePath).isAbsolute()) {
            clipFilePath =
                QFileInfo(QDir(state.value(QStringLiteral("mediaRoot")).toString())
                              .filePath(clipFilePath))
                    .absoluteFilePath();
        }
        if (clipId.isEmpty() || clipFilePath.isEmpty()) {
            writeError(socket, 404, QStringLiteral("selected clip unavailable"));
            return true;
        }

        QString transcriptPath = decodedQueryItem(QStringLiteral("transcriptPath"));
        if (transcriptPath.isEmpty()) {
            transcriptPath = decodedQueryItem(QStringLiteral("transcript_path"));
        }
        if (transcriptPath.isEmpty()) {
            transcriptPath = activeTranscriptPathForClipFile(clipFilePath);
        }
        editor::TranscriptEngine engine;
        QJsonDocument transcriptDoc;
        QString transcriptLoadError;
        if (transcriptPath.trimmed().isEmpty() ||
            !engine.loadTranscriptJson(transcriptPath, &transcriptDoc, &transcriptLoadError)) {
            writeError(socket,
                       404,
                       QStringLiteral("transcript unavailable for selected clip %1 at %2: %3")
                           .arg(clipId,
                                transcriptPath.isEmpty() ? QStringLiteral("<empty>") : transcriptPath,
                                transcriptLoadError.isEmpty()
                                    ? QStringLiteral("unknown error")
                                    : transcriptLoadError));
            return true;
        }

        const QJsonObject transcriptRoot = transcriptDoc.object();
        const QJsonObject speakerFlowClip =
            speakerFlowClipPayloadForRoute(transcriptRoot, clipId);
        const QJsonArray sectionMap = sectionTrackMapForRoute(transcriptRoot, clipId);
        const QJsonArray contiguousSections =
            contiguousTranscriptSectionsForRoute(transcriptRoot, sectionMap);
        const QJsonArray identityMap = includeIdentityMap
            ? jcut::speakertrack::assignmentMapForClip(transcriptRoot, clipId)
            : QJsonArray{};
        const qint64 currentFrame = state.value(QStringLiteral("currentFrame")).toInteger();
        TimelineClip selectedTimelineClip = editor::clipFromJson(clip);
        selectedTimelineClip.id = clipId;
        selectedTimelineClip.filePath = clipFilePath;
        const RenderFrameClock currentClock =
            renderFrameClockForTimelinePosition(static_cast<qreal>(currentFrame));
        const ClipFrameMapping currentClipMapping =
            clipFrameMappingForClock(selectedTimelineClip,
                                     currentClock,
                                     renderSyncMarkersFromState(state));
        const qint64 currentTranscriptFrame = currentClipMapping.transcriptFrame;
        QJsonObject activeSection;
        QJsonObject activeAssignment;
        for (const QJsonValue& value : contiguousSections) {
            const QJsonObject section = value.toObject();
            const qint64 startFrame = section.value(QStringLiteral("start_frame")).toInteger(-1);
            const qint64 endFrame = section.value(QStringLiteral("end_frame")).toInteger(-1);
            if (startFrame >= 0 && endFrame >= startFrame &&
                currentTranscriptFrame >= startFrame && currentTranscriptFrame <= endFrame) {
                activeSection = section;
                activeAssignment = section.value(QStringLiteral("assignment")).toObject();
                break;
            }
        }
        QJsonObject response{
            {QStringLiteral("ok"), true},
            {QStringLiteral("selected_clip_id"), clipId},
            {QStringLiteral("selected_clip_file_path"), clipFilePath},
            {QStringLiteral("transcript_path"), transcriptPath},
            {QStringLiteral("contiguous_mode"),
             state.value(QStringLiteral("speakerShowContiguousTranscriptSections")).toBool(false)},
            {QStringLiteral("current_frame"), currentFrame},
            {QStringLiteral("current_timeline_frame"), currentFrame},
            {QStringLiteral("current_timeline_sample"),
             static_cast<qint64>(currentClock.timelineSample)},
            {QStringLiteral("current_source_frame"),
             static_cast<qint64>(currentClipMapping.sourceFrame)},
            {QStringLiteral("current_source_frame_position"),
             currentClipMapping.sourceFramePosition},
            {QStringLiteral("current_source_sample"),
             static_cast<qint64>(currentClipMapping.sourceSample)},
            {QStringLiteral("current_transcript_frame"), currentTranscriptFrame},
            {QStringLiteral("active_section"), activeSection},
            {QStringLiteral("active_assignment"), activeAssignment},
            {QStringLiteral("speaker_flow_clip_summary"),
             speakerFlowClipSummaryForRoute(speakerFlowClip)},
            {QStringLiteral("section_track_map"),
             decorateTrackMapRowsForRoute(sectionMap, transcriptRoot)},
            {QStringLiteral("section_track_map_count"), sectionMap.size()},
            {QStringLiteral("contiguous_section_count"), contiguousSections.size()},
            {QStringLiteral("track_identity_map_count"),
             speakerFlowClip.value(QStringLiteral("resolved_current"))
                 .toObject()
                 .value(QStringLiteral("track_identity_map"))
                 .toArray()
                 .size()},
            {QStringLiteral("compact"), !fullResponse},
            {QStringLiteral("full_query_hint"),
             QStringLiteral("/speaker-flow/track-map?full=1 or ?include=sections,identity,clip")}
        };
        if (includeClipPayload) {
            response[QStringLiteral("speaker_flow_clip")] = speakerFlowClip;
        }
        if (includeIdentityMap) {
            response[QStringLiteral("track_identity_map")] =
                decorateTrackMapRowsForRoute(identityMap, transcriptRoot);
        }
        if (includeSections) {
            response[QStringLiteral("contiguous_sections")] = contiguousSections;
        }
        writeJson(socket, 200, response);
        return true;
    }

    if (request.method == QStringLiteral("POST") && request.url.path() == QStringLiteral("/clips")) {
        const QString parseErrorMessage;
        QString error;
        const QJsonObject body = control_server::parseJsonObject(request.body, &error);
        if (!error.isEmpty()) {
            writeError(socket, 400, error);
            return true;
        }

        const QString filePath = body.value(QStringLiteral("filePath")).toString().trimmed();
        if (filePath.isEmpty()) {
            writeError(socket, 400, QStringLiteral("missing filePath"));
            return true;
        }

        const qint64 startFrame = body.contains(QStringLiteral("startFrame"))
            ? body.value(QStringLiteral("startFrame")).toInteger(-1)
            : -1;

        bool success = false;
        if (!invokeOnUiThread(m_window, m_uiInvokeTimeoutMs, &success, [this, filePath, startFrame]() {
                const auto editor = qobject_cast<editor::EditorWindow*>(m_window);
                if (!editor) {
                    return false;
                }
                editor->addFileToTimeline(filePath, startFrame);
                return true;
            })) {
            writeError(socket, 503, QStringLiteral("timed out waiting for UI thread"));
            return true;
        }

        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), success},
            {QStringLiteral("filePath"), filePath},
            {QStringLiteral("startFrame"), startFrame}
        });
        return true;
    }

    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/clips")) {
        QString error;
        if (!ensureUsableStateSnapshot(&error) || m_lastStateSnapshot.isEmpty()) {
            writeError(socket, 503, error);
            return true;
        }
        ++m_stateSnapshotServedCachedCount;
        const QJsonObject& state = m_lastStateSnapshot;

        const QUrlQuery query(request.url);
        const QString idFilter = query.queryItemValue(QStringLiteral("id")).trimmed();
        const QString labelContains =
            query.queryItemValue(QStringLiteral("label_contains")).trimmed().toLower();
        const QString fileContains =
            query.queryItemValue(QStringLiteral("file_contains")).trimmed().toLower();
        const int trackIndexFilter = query.queryItemValue(QStringLiteral("trackIndex")).toInt();
        const bool hasTrackFilter = query.hasQueryItem(QStringLiteral("trackIndex"));

        QJsonArray filtered;
        const QJsonArray timeline = state.value(QStringLiteral("timeline")).toArray();
        for (const QJsonValue& value : timeline) {
            if (!value.isObject()) {
                continue;
            }
            QJsonObject clip = value.toObject();
            if (!idFilter.isEmpty() && clip.value(QStringLiteral("id")).toString() != idFilter) {
                continue;
            }
            if (hasTrackFilter && clip.value(QStringLiteral("trackIndex")).toInt() != trackIndexFilter) {
                continue;
            }
            if (!labelContains.isEmpty() &&
                !clip.value(QStringLiteral("label")).toString().toLower().contains(labelContains)) {
                continue;
            }
            if (!fileContains.isEmpty() &&
                !clip.value(QStringLiteral("filePath")).toString().toLower().contains(fileContains)) {
                continue;
            }

            filtered.push_back(enrichClipForApi(clip));
        }

        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("count"), filtered.size()},
            {QStringLiteral("clips"), filtered}
        });
        return true;
    }

    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/clip")) {
        QString error;
        if (!ensureUsableStateSnapshot(&error) || m_lastStateSnapshot.isEmpty()) {
            writeError(socket, 503, error);
            return true;
        }
        ++m_stateSnapshotServedCachedCount;
        const QJsonObject& state = m_lastStateSnapshot;
        const QUrlQuery query(request.url);
        const QString clipId = query.queryItemValue(QStringLiteral("id")).trimmed();
        if (clipId.isEmpty()) {
            writeError(socket, 400, QStringLiteral("missing id"));
            return true;
        }

        const QJsonArray timeline = state.value(QStringLiteral("timeline")).toArray();
        for (int i = 0; i < timeline.size(); ++i) {
            const QJsonObject clip = timeline.at(i).toObject();
            if (clip.value(QStringLiteral("id")).toString() == clipId) {
                writeJson(socket, 200, QJsonObject{
                    {QStringLiteral("ok"), true},
                    {QStringLiteral("index"), i},
                    {QStringLiteral("clip"), enrichClipForApi(clip)}
                });
                return true;
            }
        }
        writeError(socket, 404, QStringLiteral("clip not found"));
        return true;
    }

    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/keyframes")) {
        QString error;
        if (!ensureUsableStateSnapshot(&error) || m_lastStateSnapshot.isEmpty()) {
            writeError(socket, 503, error);
            return true;
        }
        ++m_stateSnapshotServedCachedCount;
        const QJsonObject& state = m_lastStateSnapshot;
        const QUrlQuery query(request.url);
        const QString clipId = query.queryItemValue(QStringLiteral("id")).trimmed();
        if (clipId.isEmpty()) {
            writeError(socket, 400, QStringLiteral("missing id"));
            return true;
        }
        const QString type = query.queryItemValue(QStringLiteral("type")).trimmed().toLower();
        const qint64 minFrame = query.queryItemValue(QStringLiteral("minFrame")).toLongLong();
        const qint64 maxFrame = query.queryItemValue(QStringLiteral("maxFrame")).toLongLong();
        const bool hasMin = query.hasQueryItem(QStringLiteral("minFrame"));
        const bool hasMax = query.hasQueryItem(QStringLiteral("maxFrame"));

        const QJsonArray timeline = state.value(QStringLiteral("timeline")).toArray();
        for (const QJsonValue& value : timeline) {
            const QJsonObject clip = value.toObject();
            if (clip.value(QStringLiteral("id")).toString() != clipId) {
                continue;
            }

            const QString key = type == QStringLiteral("grading")
                ? QStringLiteral("gradingKeyframes")
                : (type == QStringLiteral("opacity")
                       ? QStringLiteral("opacityKeyframes")
                       : (type == QStringLiteral("title")
                              ? QStringLiteral("titleKeyframes")
                              : QStringLiteral("transformKeyframes")));
            const QJsonArray keyframes = clip.value(key).toArray();
            QJsonArray filtered;
            for (const QJsonValue& keyframeValue : keyframes) {
                if (!keyframeValue.isObject()) {
                    continue;
                }
                const QJsonObject keyframe = keyframeValue.toObject();
                const qint64 frame = keyframe.value(QStringLiteral("frame")).toInteger();
                if (hasMin && frame < minFrame) {
                    continue;
                }
                if (hasMax && frame > maxFrame) {
                    continue;
                }
                filtered.push_back(keyframe);
            }

            writeJson(socket, 200, QJsonObject{
                {QStringLiteral("ok"), true},
                {QStringLiteral("id"), clipId},
                {QStringLiteral("type"), key},
                {QStringLiteral("count"), filtered.size()},
                {QStringLiteral("keyframes"), filtered}
            });
            return true;
        }

        writeError(socket, 404, QStringLiteral("clip not found"));
        return true;
    }

    return false;
}

bool ControlServerWorker::handleProjectRoutes(QTcpSocket* socket, const Request& request) {
    if (request.method != QStringLiteral("GET") || request.url.path() != QStringLiteral("/project")) {
        return false;
    }

    if (m_lastProjectSnapshot.isEmpty()) {
        const QString error = m_lastProjectRefreshError.isEmpty()
            ? QStringLiteral("project snapshot unavailable; cache warming")
            : m_lastProjectRefreshError;
        writeError(socket, 503, error);
        return true;
    }
    writeJson(socket, 200, QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("project"), m_lastProjectSnapshot}
    });
    return true;
}

bool ControlServerWorker::handleDecodeRoutes(QTcpSocket* socket, const Request& request) {
    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/decode/rates")) {
        const QUrlQuery query(request.url);
        const bool refresh = queryBool(query, QStringLiteral("refresh"));
        QString error;
        if ((refresh || m_decodeRatesJob.lastResult.isEmpty()) && !m_decodeRatesJob.running &&
            !startDecodeRatesJob(&error)) {
            writeError(socket, 503, error.isEmpty() ? QStringLiteral("failed to start decode rates job") : error);
            return true;
        }
        writeJson(socket, 200, decodeJobResponse(m_decodeRatesJob, QStringLiteral("decode/rates")));
        return true;
    }

    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/decode/seeks")) {
        const QUrlQuery query(request.url);
        const bool refresh = queryBool(query, QStringLiteral("refresh"));
        QString error;
        if ((refresh || m_decodeSeeksJob.lastResult.isEmpty()) && !m_decodeSeeksJob.running &&
            !startDecodeSeeksJob(&error)) {
            writeError(socket, 503, error.isEmpty() ? QStringLiteral("failed to start decode seeks job") : error);
            return true;
        }
        writeJson(socket, 200, decodeJobResponse(m_decodeSeeksJob, QStringLiteral("decode/seeks")));
        return true;
    }

    return false;
}

bool ControlServerWorker::handleHistoryRoutes(QTcpSocket* socket, const Request& request) {
    if (request.method != QStringLiteral("GET") || request.url.path() != QStringLiteral("/history")) {
        return false;
    }

    if (m_lastHistorySnapshot.isEmpty()) {
        const QString error = m_lastHistoryRefreshError.isEmpty()
            ? QStringLiteral("history snapshot unavailable; cache warming")
            : m_lastHistoryRefreshError;
        writeError(socket, 503, error);
        return true;
    }
    writeJson(socket, 200, QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("history"), m_lastHistorySnapshot}
    });
    return true;
}

bool ControlServerWorker::handleProfileRoutes(QTcpSocket* socket, const Request& request) {
    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/ui/profile")) {
        QJsonObject profile;
        QString liveError;
        if (!refreshProfileCacheFromUi(m_uiInvokeTimeoutMs, &liveError)) {
            const QString error = liveError.isEmpty()
                ? QStringLiteral("ui action profile unavailable")
                : liveError;
            writeError(socket, 503, error);
            return true;
        }
        profile = m_lastProfileSnapshot.value(QStringLiteral("ui_actions")).toObject();
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), !profile.isEmpty()},
            {QStringLiteral("ui_actions"), profile},
            {QStringLiteral("cache"), profileCacheMeta()}
        });
        return true;
    }

    if (request.method == QStringLiteral("POST") && request.url.path() == QStringLiteral("/ui/profile/reset")) {
        bool reset = false;
        if (!invokeOnUiThread(m_window, m_uiInvokeTimeoutMs, &reset, [this]() {
                if (m_resetProfilingCallback) {
                    m_resetProfilingCallback();
                    return true;
                }
                return false;
            })) {
            writeError(socket, 503, QStringLiteral("timed out waiting for ui action profile reset"));
            return true;
        }
        if (reset) {
            m_lastProfileSnapshot = QJsonObject{};
            m_lastProfileSnapshotMs = 0;
        }
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), reset},
            {QStringLiteral("message"), reset ? QStringLiteral("ui action profiling stats reset")
                                              : QStringLiteral("no reset callback configured")}
        });
        return true;
    }

    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/pipeline")) {
        const QUrlQuery query(request.url);
        const bool verbose =
            queryBool(query, QStringLiteral("verbose")) ||
            queryBool(query, QStringLiteral("debug")) ||
            queryBool(query, QStringLiteral("full"));
        QJsonObject preview;
        QString liveError;
        if (!refreshPipelineSnapshotFromUi(m_uiInvokeTimeoutMs, verbose, &preview, &liveError)) {
            const QString error = liveError.isEmpty()
                ? QStringLiteral("pipeline snapshot unavailable")
                : liveError;
            writeError(socket, 503, error);
            return true;
        }

        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("live"), true},
            {QStringLiteral("verbose"), verbose},
            {QStringLiteral("snapshot_age_ms"), 0},
            {QStringLiteral("backend"), preview.value(QStringLiteral("backend")).toString()},
            {QStringLiteral("pipeline"), preview.value(QStringLiteral("pipeline_stages")).toArray()},
            {QStringLiteral("preview"), preview}
        });
        return true;
    }

    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/profile")) {
        const QUrlQuery query(request.url);
        const bool liveRequested =
            queryBool(query, QStringLiteral("live")) || queryBool(query, QStringLiteral("refresh"));
        const bool forceLive =
            queryBool(query, QStringLiteral("force")) || queryBool(query, QStringLiteral("blocking"));
        const QJsonObject snapshot = fastSnapshot();
        const bool playbackActive = snapshot.value(QStringLiteral("playback_active")).toBool();
        const bool uiResponsive = uiThreadResponsive(snapshot);
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const qint64 ageMs = m_lastProfileSnapshotMs > 0 ? now - m_lastProfileSnapshotMs : -1;
        const bool cacheFresh = ageMs >= 0 && ageMs <= m_profileCacheFreshMs;
        QString liveError;
        QString refreshSkippedReason;
        bool refreshedThisRequest = false;

        if (liveRequested) {
            if (playbackActive && cacheFresh && !forceLive) {
                refreshSkippedReason = QStringLiteral("playback_active_cache_fresh");
            } else if (playbackActive && !forceLive) {
                refreshSkippedReason = QStringLiteral("playback_active_live_deferred_use_force_to_block");
            } else if (!refreshProfileCacheFromUi(m_uiInvokeTimeoutMs, &liveError)) {
                m_lastProfileDemandMs = now;
                m_lastProfileRefreshError = liveError;
            } else {
                m_lastProfileDemandMs = now;
                m_lastProfileRefreshError.clear();
                refreshedThisRequest = true;
            }
        } else if (m_lastProfileSnapshot.isEmpty() && !playbackActive) {
            if (!refreshProfileCacheFromUi(m_uiBackgroundInvokeTimeoutMs, &liveError)) {
                m_lastProfileRefreshError = liveError;
            } else {
                m_lastProfileRefreshError.clear();
                refreshedThisRequest = true;
            }
        } else if (m_lastProfileSnapshot.isEmpty() && playbackActive) {
            refreshSkippedReason = QStringLiteral("playback_active_cache_warming");
        }

        if (m_lastProfileSnapshot.isEmpty()) {
            const QString error = m_lastProfileRefreshError.isEmpty()
                ? QStringLiteral("profile snapshot unavailable; cache warming")
                : m_lastProfileRefreshError;
            writeJson(socket, 200, QJsonObject{
                {QStringLiteral("ok"), false},
                {QStringLiteral("live"), false},
                {QStringLiteral("live_requested"), liveRequested},
                {QStringLiteral("force_live"), forceLive},
                {QStringLiteral("ui_thread_responsive"), uiResponsive},
                {QStringLiteral("ui_error"), error},
                {QStringLiteral("refresh_skipped_reason"), refreshSkippedReason},
                {QStringLiteral("profile"), QJsonObject{}},
                {QStringLiteral("served_cached"), false},
                {QStringLiteral("snapshot_age_ms"), -1},
                {QStringLiteral("cache"), profileCacheMeta()},
                {QStringLiteral("fast_snapshot"), snapshot}
            });
            return true;
        }
        const qint64 responseAgeMs =
            m_lastProfileSnapshotMs > 0
                ? QDateTime::currentMSecsSinceEpoch() - m_lastProfileSnapshotMs
                : -1;
        if (!refreshedThisRequest) {
            ++m_profileServedCachedCount;
        }
        const bool live = refreshedThisRequest ||
                          (responseAgeMs >= 0 && responseAgeMs <= m_profileCacheFreshMs);
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("live"), live},
            {QStringLiteral("live_requested"), liveRequested},
            {QStringLiteral("force_live"), forceLive},
            {QStringLiteral("ui_thread_responsive"), uiResponsive},
            {QStringLiteral("ui_error"), m_lastProfileRefreshError},
            {QStringLiteral("refresh_skipped_reason"), refreshSkippedReason},
            {QStringLiteral("profile"), m_lastProfileSnapshot},
            {QStringLiteral("served_cached"), !refreshedThisRequest},
            {QStringLiteral("snapshot_age_ms"), responseAgeMs},
            {QStringLiteral("cache"), profileCacheMeta()},
            {QStringLiteral("fast_snapshot"), snapshot}
        });
        return true;
    }

    if (request.method == QStringLiteral("GET") &&
        request.url.path() == QStringLiteral("/profile/startup")) {
        if (m_lastProfileSnapshot.isEmpty()) {
            const QString error = m_lastProfileRefreshError.isEmpty()
                ? QStringLiteral("profile snapshot unavailable; cache warming")
                : m_lastProfileRefreshError;
            writeError(socket, 503, error);
            return true;
        }
        ++m_profileServedCachedCount;
        const QJsonObject startup = m_lastProfileSnapshot.value(QStringLiteral("startup")).toObject();
        const QUrlQuery query(request.url);
        const QString flatParam = query.queryItemValue(QStringLiteral("flat")).trimmed().toLower();
        const bool flat = (flatParam == QStringLiteral("1") ||
                           flatParam == QStringLiteral("true") ||
                           flatParam == QStringLiteral("yes"));
        if (flat) {
            struct FlatRow {
                QString phase;
                qint64 deltaMs = 0;
                qint64 cumulativeMs = 0;
            };
            QVector<FlatRow> rows;
            const QJsonArray marks = startup.value(QStringLiteral("marks")).toArray();
            rows.reserve(marks.size());
            for (const QJsonValue& markValue : marks) {
                const QJsonObject mark = markValue.toObject();
                FlatRow row;
                row.phase = mark.value(QStringLiteral("phase")).toString();
                row.deltaMs = mark.value(QStringLiteral("delta_ms")).toInteger(0);
                row.cumulativeMs = mark.value(QStringLiteral("t_ms")).toInteger(0);
                if (!row.phase.isEmpty()) {
                    rows.push_back(row);
                }
            }
            std::stable_sort(rows.begin(), rows.end(),
                             [](const FlatRow& a, const FlatRow& b) {
                                 if (a.deltaMs != b.deltaMs) {
                                     return a.deltaMs > b.deltaMs;
                                 }
                                 return a.cumulativeMs < b.cumulativeMs;
                             });
            QJsonArray ranked;
            int rank = 1;
            for (const FlatRow& row : rows) {
                ranked.push_back(QJsonObject{
                    {QStringLiteral("rank"), rank++},
                    {QStringLiteral("phase"), row.phase},
                    {QStringLiteral("delta_ms"), row.deltaMs},
                    {QStringLiteral("cumulative_ms"), row.cumulativeMs}
                });
            }
            writeJson(socket, 200, QJsonObject{
                {QStringLiteral("ok"), true},
                {QStringLiteral("flat"), true},
                {QStringLiteral("total_ms"), startup.value(QStringLiteral("total_ms")).toInteger(0)},
                {QStringLiteral("completed"), startup.value(QStringLiteral("completed")).toBool(false)},
                {QStringLiteral("mark_count"), startup.value(QStringLiteral("mark_count")).toInteger(0)},
                {QStringLiteral("ranked_phases"), ranked},
                {QStringLiteral("served_cached"), true},
                {QStringLiteral("cache"), profileCacheMeta()}
            });
            return true;
        }
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("startup"), startup},
            {QStringLiteral("served_cached"), true},
            {QStringLiteral("cache"), profileCacheMeta()}
        });
        return true;
    }

    if (request.method == QStringLiteral("GET") &&
        request.url.path() == QStringLiteral("/startup/readiness")) {
        const QJsonObject snapshot = fastSnapshot();
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("startup_readiness"),
             snapshot.value(QStringLiteral("startup_readiness")).toObject()},
            {QStringLiteral("fast_snapshot"), snapshot}
        });
        return true;
    }

    if (request.method == QStringLiteral("GET") &&
        request.url.path() == QStringLiteral("/profile/cached")) {
        if (m_lastProfileSnapshot.isEmpty()) {
            writeError(socket, 404, QStringLiteral("no cached profile snapshot"));
            return true;
        }
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("profile"), m_lastProfileSnapshot},
            {QStringLiteral("cache"), profileCacheMeta()}
        });
        return true;
    }

    if (request.method == QStringLiteral("GET") &&
        request.url.path() == QStringLiteral("/diag/perf")) {
        const QJsonObject snapshot = fastSnapshot();
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("ui_thread_responsive"),
             snapshot.value(QStringLiteral("main_thread_heartbeat_age_ms")).toInteger(-1) <=
                 m_uiHeartbeatStaleMs},
            {QStringLiteral("fast_snapshot"), snapshot},
            {QStringLiteral("startup_readiness"),
             snapshot.value(QStringLiteral("startup_readiness")).toObject()},
            {QStringLiteral("profile_cache"), profileCacheMeta()},
            {QStringLiteral("state_cache"), stateCacheMeta()},
            {QStringLiteral("project_cache"), projectCacheMeta()},
            {QStringLiteral("history_cache"), historyCacheMeta()},
            {QStringLiteral("ui_tree_cache"), uiTreeCacheMeta()},
            {QStringLiteral("rate_limit"), QJsonObject{
                {QStringLiteral("screenshot_count"), m_screenshotRateLimitedCount},
                {QStringLiteral("screenshot_min_interval_ms"), m_screenshotMinIntervalMs}
            }},
            {QStringLiteral("freeze_monitor"), QJsonObject{
                {QStringLiteral("stall_threshold_ms"), m_stallDetectHeartbeatMs},
                {QStringLiteral("stall_threshold_consecutive"), m_stallConsecutiveThreshold},
                {QStringLiteral("stall_active"), m_stallActive},
                {QStringLiteral("stall_started_ms"), m_stallStartedMs},
                {QStringLiteral("stall_consecutive_over_threshold"), m_stallConsecutiveOverThreshold},
                {QStringLiteral("frame_trace_sample_count"), m_frameTraceSamples.size()},
                {QStringLiteral("freeze_event_count"), m_freezeEvents.size()},
                {QStringLiteral("cache_refresh_paused_for_playback"), m_cacheRefreshPausedForPlayback},
                {QStringLiteral("last_ui_refresh_timeout_ms"), m_lastUiRefreshTimeoutMs},
                {QStringLiteral("ui_refresh_cooldown_remaining_ms"),
                 qMax<qint64>(0, m_uiRefreshCooldownAfterTimeoutMs -
                                 (QDateTime::currentMSecsSinceEpoch() - m_lastUiRefreshTimeoutMs))}
            }},
            {QStringLiteral("decode_jobs"), QJsonObject{
                {QStringLiteral("rates"), decodeJobMeta(m_decodeRatesJob, QStringLiteral("decode/rates"))},
                {QStringLiteral("seeks"), decodeJobMeta(m_decodeSeeksJob, QStringLiteral("decode/seeks"))}
            }},
            {QStringLiteral("debug"), editor::debugControlsSnapshot()}
        });
        return true;
    }

    if (request.method == QStringLiteral("GET") &&
        request.url.path() == QStringLiteral("/diag/speakers-refresh")) {
        QJsonObject speakers;
        QString error;
        const bool refreshed = invokeOnUiThread(m_window, m_uiInvokeTimeoutMs, &speakers, [this]() {
            return m_speakerUiSnapshotCallback ? m_speakerUiSnapshotCallback() : QJsonObject{};
        });
        if (!refreshed) {
            error = QStringLiteral("timed out waiting for speaker UI diagnostic snapshot");
        } else if (speakers.isEmpty()) {
            speakers = QJsonObject{{QStringLiteral("ok"), false},
                                   {QStringLiteral("error"), QStringLiteral("speaker UI snapshot callback not configured")}};
        }
        writeJson(socket, refreshed ? 200 : 503, QJsonObject{
            {QStringLiteral("ok"), refreshed && speakers.value(QStringLiteral("ok")).toBool(true)},
            {QStringLiteral("speakers_refresh"), speakers},
            {QStringLiteral("ui_error"), error},
            {QStringLiteral("fast_snapshot"), fastSnapshot()}
        });
        return true;
    }

    if (request.method == QStringLiteral("GET") &&
        request.url.path() == QStringLiteral("/diag/frame-trace")) {
        writeJson(socket, 200, frameTraceSnapshot(QUrlQuery(request.url)));
        return true;
    }

    if (request.method == QStringLiteral("GET") &&
        request.url.path() == QStringLiteral("/diag/stream-timing")) {
        QJsonObject timing;
        if (!invokeOnUiThread(m_window, m_uiInvokeTimeoutMs, &timing, [this]() {
                return m_streamTimingCallback ? m_streamTimingCallback() : QJsonObject{};
            })) {
            writeError(socket, 503, QStringLiteral("timed out waiting for ui-thread stream timing snapshot"));
            return true;
        }
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), !timing.isEmpty()},
            {QStringLiteral("stream_timing"), timing},
            {QStringLiteral("fast_snapshot"), fastSnapshot()}
        });
        return true;
    }

    if (request.method == QStringLiteral("POST") && request.url.path() == QStringLiteral("/profile/reset")) {
        bool reset = false;
        if (!invokeOnUiThread(m_window, m_uiInvokeTimeoutMs, &reset, [this]() {
                if (m_resetProfilingCallback) {
                    m_resetProfilingCallback();
                    return true;
                }
                return false;
            })) {
            writeError(socket, 503, QStringLiteral("timed out waiting for ui-thread profile reset"));
            return true;
        }
        if (reset) {
            m_lastProfileSnapshot = QJsonObject{};
            m_lastProfileSnapshotMs = 0;
        }
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), reset},
            {QStringLiteral("message"), reset ? QStringLiteral("profiling stats reset") : QStringLiteral("no reset callback configured")}
        });
        return true;
    }

    return false;
}

bool ControlServerWorker::handleThrottleRoutes(QTcpSocket* socket, const Request& request) {
    const auto buildThrottleResponse = [this](const QJsonObject& editorThrottles) {
        return QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("editor"), editorThrottles},
            {QStringLiteral("control_server"), QJsonObject{
                {QStringLiteral("ui_invoke_timeout_ms"), m_uiInvokeTimeoutMs},
                {QStringLiteral("ui_background_invoke_timeout_ms"), m_uiBackgroundInvokeTimeoutMs},
                {QStringLiteral("ui_heartbeat_stale_ms"), m_uiHeartbeatStaleMs},
                {QStringLiteral("profile_cache_fresh_ms"), m_profileCacheFreshMs},
                {QStringLiteral("background_refresh_tick_ms"), m_backgroundRefreshTickMs},
                {QStringLiteral("profile_refresh_interval_ms"), m_profileRefreshIntervalMs},
                {QStringLiteral("profile_demand_window_ms"), m_profileDemandWindowMs},
                {QStringLiteral("snapshot_demand_window_ms"), m_snapshotDemandWindowMs},
                {QStringLiteral("state_refresh_interval_ms"), m_stateRefreshIntervalMs},
                {QStringLiteral("project_refresh_interval_ms"), m_projectRefreshIntervalMs},
                {QStringLiteral("history_refresh_interval_ms"), m_historyRefreshIntervalMs},
                {QStringLiteral("ui_tree_refresh_interval_ms"), m_uiTreeRefreshIntervalMs},
                {QStringLiteral("idle_state_refresh_interval_ms"), m_idleStateRefreshIntervalMs},
                {QStringLiteral("idle_project_refresh_interval_ms"), m_idleProjectRefreshIntervalMs},
                {QStringLiteral("idle_history_refresh_interval_ms"), m_idleHistoryRefreshIntervalMs},
                {QStringLiteral("idle_ui_tree_refresh_interval_ms"), m_idleUiTreeRefreshIntervalMs},
                {QStringLiteral("screenshot_min_interval_ms"), m_screenshotMinIntervalMs},
                {QStringLiteral("ui_refresh_cooldown_after_timeout_ms"), m_uiRefreshCooldownAfterTimeoutMs},
                {QStringLiteral("frame_trace_sample_cap"), m_frameTraceSampleCap},
                {QStringLiteral("freeze_event_cap"), m_freezeEventCap},
                {QStringLiteral("stall_detect_heartbeat_ms"), m_stallDetectHeartbeatMs},
                {QStringLiteral("stall_consecutive_threshold"), m_stallConsecutiveThreshold}
            }}
        };
    };

    const QString routePath = request.url.path();
    const bool throttleReadRoute =
        routePath == QStringLiteral("/throttles") ||
        routePath == QStringLiteral("/throttle") ||
        routePath == QStringLiteral("/throttle/config") ||
        routePath == QStringLiteral("/config/throttle");
    const bool throttleWriteRoute =
        routePath == QStringLiteral("/throttles") ||
        routePath == QStringLiteral("/throttle");

    if (request.method == QStringLiteral("GET") && throttleReadRoute) {
        QJsonObject editorThrottles;
        if (!invokeOnUiThread(m_window, m_uiInvokeTimeoutMs, &editorThrottles, [this]() {
                return m_getThrottlesCallback ? m_getThrottlesCallback() : QJsonObject{};
            })) {
            writeError(socket, 503, QStringLiteral("timed out waiting for throttle snapshot"));
            return true;
        }
        if (editorThrottles.isEmpty()) {
            editorThrottles = QJsonObject{{QStringLiteral("ok"), false},
                                          {QStringLiteral("error"), QStringLiteral("throttle snapshot callback not configured")}};
        }
        writeJson(socket, 200, buildThrottleResponse(editorThrottles));
        return true;
    }

    if (request.method == QStringLiteral("POST") && throttleWriteRoute) {
        QString error;
        const QJsonObject body = parseJsonObject(request.body, &error);
        if (!error.isEmpty()) {
            writeError(socket, 400, error);
            return true;
        }

        auto applyPositiveInt = [&error](const QJsonObject& obj, const QString& key, qint64* target) -> bool {
            if (!obj.contains(key)) return true;
            bool ok = false;
            const qint64 value = obj.value(key).toVariant().toLongLong(&ok);
            if (!ok || value <= 0) {
                error = QStringLiteral("%1 must be a positive integer").arg(key);
                return false;
            }
            *target = value;
            return true;
        };
        auto applyPositiveIntToInt = [&error](const QJsonObject& obj, const QString& key, int* target) -> bool {
            if (!obj.contains(key)) return true;
            bool ok = false;
            const qint64 value = obj.value(key).toVariant().toLongLong(&ok);
            if (!ok || value <= 0 || value > std::numeric_limits<int>::max()) {
                error = QStringLiteral("%1 must be a positive integer").arg(key);
                return false;
            }
            *target = static_cast<int>(value);
            return true;
        };

        auto applyNonNegativeIntToInt = [&error](const QJsonObject& obj, const QString& key, int* target) -> bool {
            if (!obj.contains(key)) return true;
            bool ok = false;
            const qint64 value = obj.value(key).toVariant().toLongLong(&ok);
            if (!ok || value < 0 || value > std::numeric_limits<int>::max()) {
                error = QStringLiteral("%1 must be a non-negative integer").arg(key);
                return false;
            }
            *target = static_cast<int>(value);
            return true;
        };

        QJsonObject editorResult;
        if (body.contains(QStringLiteral("editor"))) {
            const QJsonObject editorPatch = body.value(QStringLiteral("editor")).toObject();
            if (!invokeOnUiThread(m_window, m_uiInvokeTimeoutMs, &editorResult, [this, editorPatch]() {
                    return m_setThrottlesCallback ? m_setThrottlesCallback(editorPatch)
                                                  : QJsonObject{{QStringLiteral("ok"), false},
                                                                {QStringLiteral("error"), QStringLiteral("throttle patch callback not configured")}};
                })) {
                writeError(socket, 503, QStringLiteral("timed out waiting for throttle update"));
                return true;
            }
            if (!editorResult.value(QStringLiteral("ok")).toBool()) {
                writeError(socket, 400, editorResult.value(QStringLiteral("error")).toString(
                    QStringLiteral("failed to update editor throttles")));
                return true;
            }
        }

        if (body.contains(QStringLiteral("control_server"))) {
            const QJsonObject patch = body.value(QStringLiteral("control_server")).toObject();
            if (!applyPositiveIntToInt(patch, QStringLiteral("ui_invoke_timeout_ms"), &m_uiInvokeTimeoutMs) ||
                !applyPositiveIntToInt(patch, QStringLiteral("ui_background_invoke_timeout_ms"), &m_uiBackgroundInvokeTimeoutMs) ||
                !applyPositiveInt(patch, QStringLiteral("ui_heartbeat_stale_ms"), &m_uiHeartbeatStaleMs) ||
                !applyPositiveInt(patch, QStringLiteral("profile_cache_fresh_ms"), &m_profileCacheFreshMs) ||
                !applyPositiveInt(patch, QStringLiteral("background_refresh_tick_ms"), &m_backgroundRefreshTickMs) ||
                !applyPositiveInt(patch, QStringLiteral("profile_refresh_interval_ms"), &m_profileRefreshIntervalMs) ||
                !applyPositiveInt(patch, QStringLiteral("profile_demand_window_ms"), &m_profileDemandWindowMs) ||
                !applyPositiveInt(patch, QStringLiteral("snapshot_demand_window_ms"), &m_snapshotDemandWindowMs) ||
                !applyPositiveInt(patch, QStringLiteral("state_refresh_interval_ms"), &m_stateRefreshIntervalMs) ||
                !applyPositiveInt(patch, QStringLiteral("project_refresh_interval_ms"), &m_projectRefreshIntervalMs) ||
                !applyPositiveInt(patch, QStringLiteral("history_refresh_interval_ms"), &m_historyRefreshIntervalMs) ||
                !applyPositiveInt(patch, QStringLiteral("ui_tree_refresh_interval_ms"), &m_uiTreeRefreshIntervalMs) ||
                !applyPositiveInt(patch, QStringLiteral("idle_state_refresh_interval_ms"), &m_idleStateRefreshIntervalMs) ||
                !applyPositiveInt(patch, QStringLiteral("idle_project_refresh_interval_ms"), &m_idleProjectRefreshIntervalMs) ||
                !applyPositiveInt(patch, QStringLiteral("idle_history_refresh_interval_ms"), &m_idleHistoryRefreshIntervalMs) ||
                !applyPositiveInt(patch, QStringLiteral("idle_ui_tree_refresh_interval_ms"), &m_idleUiTreeRefreshIntervalMs) ||
                !applyPositiveInt(patch, QStringLiteral("screenshot_min_interval_ms"), &m_screenshotMinIntervalMs) ||
                !applyPositiveInt(patch, QStringLiteral("ui_refresh_cooldown_after_timeout_ms"), &m_uiRefreshCooldownAfterTimeoutMs) ||
                !applyPositiveInt(patch, QStringLiteral("frame_trace_sample_cap"), &m_frameTraceSampleCap) ||
                !applyPositiveInt(patch, QStringLiteral("freeze_event_cap"), &m_freezeEventCap) ||
                !applyPositiveInt(patch, QStringLiteral("stall_detect_heartbeat_ms"), &m_stallDetectHeartbeatMs) ||
                !applyNonNegativeIntToInt(patch, QStringLiteral("stall_consecutive_threshold"), &m_stallConsecutiveThreshold)) {
                writeError(socket, 400, error);
                return true;
            }
            if (m_refreshTimer) {
                m_refreshTimer->setInterval(static_cast<int>(m_backgroundRefreshTickMs));
            }
        }

        QJsonObject editorThrottles;
        if (!invokeOnUiThread(m_window, m_uiInvokeTimeoutMs, &editorThrottles, [this]() {
                return m_getThrottlesCallback ? m_getThrottlesCallback() : QJsonObject{};
            })) {
            writeError(socket, 503, QStringLiteral("timed out waiting for updated throttle snapshot"));
            return true;
        }
        if (editorThrottles.isEmpty()) {
            editorThrottles = QJsonObject{{QStringLiteral("ok"), false},
                                          {QStringLiteral("error"), QStringLiteral("throttle snapshot callback not configured")}};
        }
        writeJson(socket, 200, buildThrottleResponse(editorThrottles));
        return true;
    }

    return false;
}

bool ControlServerWorker::handlePlaybackRoutes(QTcpSocket* socket, const Request& request) {
    if (request.method == QStringLiteral("GET") &&
        request.url.path() == QStringLiteral("/playback/telemetry")) {
        QJsonObject telemetry = fastSnapshot();
        telemetry[QStringLiteral("ok")] = true;
        writeJson(socket, 200, telemetry);
        return true;
    }

    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/playback/sync")) {
        QJsonObject sync;
        if (!invokeOnUiThread(m_window, m_uiInvokeTimeoutMs, &sync, [this]() {
                if (!m_audioSnapshotCallback || !m_pipelineSnapshotCallback) {
                    return QJsonObject{
                        {QStringLiteral("ok"), false},
                        {QStringLiteral("error"), QStringLiteral("playback sync callbacks unavailable")}
                    };
                }
                const QJsonObject audio = m_audioSnapshotCallback();
                const QJsonObject preview = m_pipelineSnapshotCallback(false);
                QJsonObject activeDecode;
                const QJsonArray statuses =
                    preview.value(QStringLiteral("decode_status_details")).toArray();
                if (!statuses.isEmpty()) {
                    activeDecode = statuses.at(0).toObject();
                }
                return QJsonObject{
                    {QStringLiteral("ok"), true},
                    {QStringLiteral("playback_active"),
                     audio.value(QStringLiteral("editor_playback_active")).toBool()},
                    {QStringLiteral("editor_current_frame"),
                     audio.value(QStringLiteral("editor_current_frame")).toInteger()},
                    {QStringLiteral("transport_timeline_sample"),
                     audio.value(QStringLiteral("transport_timeline_sample")).toInteger(-1)},
                    {QStringLiteral("projected_audio_feedback_timeline_frame"),
                     audio.value(QStringLiteral(
                         "projected_audio_feedback_timeline_frame")).toInteger(-1)},
                    {QStringLiteral("projected_audio_feedback_timeline_sample"),
                     audio.value(QStringLiteral(
                         "projected_audio_feedback_timeline_sample")).toInteger(-1)},
                    {QStringLiteral("audio_clock_available"),
                     audio.value(QStringLiteral("audio_clock_available")).toBool()},
                    {QStringLiteral("has_playable_audio"),
                     audio.value(QStringLiteral("has_playable_audio")).toBool()},
                    {QStringLiteral("audio_video_drift_frames"),
                     audio.value(QStringLiteral("audio_video_drift_frames")).toInteger()},
                    {QStringLiteral("audio_video_drift_samples"),
                     audio.value(QStringLiteral("audio_video_drift_samples")).toInteger()},
                    {QStringLiteral("audio_playback_blocked"),
                     audio.value(QStringLiteral("audio_playback_blocked")).toBool()},
                    {QStringLiteral("pitch_preserving_audio_blocked"),
                     audio.value(QStringLiteral("pitch_preserving_audio_blocked")).toBool()},
                    {QStringLiteral("time_stretch_cache_miss_count"),
                     audio.value(QStringLiteral("time_stretch_cache_miss_count")).toInteger()},
                    {QStringLiteral("playback_rate"),
                     audio.value(QStringLiteral("playback_rate")).toDouble()},
                    {QStringLiteral("playback_warp_mode"),
                     audio.value(QStringLiteral("playback_warp_mode")).toString()},
                    {QStringLiteral("active_requested_source_frame"),
                     preview.value(QStringLiteral("active_requested_source_frame")).toInteger(-1)},
                    {QStringLiteral("active_presented_source_frame"),
                     preview.value(QStringLiteral("active_presented_source_frame")).toInteger(-1)},
                    {QStringLiteral(
                         "active_presented_source_video_stream_best_effort_timestamp"),
                     preview
                         .value(QStringLiteral(
                             "active_presented_source_video_stream_best_effort_timestamp"))
                         .toInteger(std::numeric_limits<qint64>::min())},
                    {QStringLiteral(
                         "active_presented_source_video_stream_best_effort_timestamp_available"),
                     preview
                         .value(QStringLiteral(
                             "active_presented_source_video_stream_best_effort_timestamp_available"))
                         .toBool()},
                    {QStringLiteral("active_frame_exact"),
                     preview.value(QStringLiteral("active_frame_exact")).toBool()},
                    {QStringLiteral("active_frame_up_to_date"),
                     preview.value(QStringLiteral("active_frame_up_to_date")).toBool()},
                    {QStringLiteral("active_frame_selection"),
                     preview.value(QStringLiteral("active_frame_selection")).toString()},
                    {QStringLiteral("active_frame_not_up_to_date_failure"),
                     preview.value(QStringLiteral("active_frame_not_up_to_date_failure")).toBool()},
                    {QStringLiteral("active_frame_stale_rejected"),
                     preview.value(QStringLiteral("active_frame_stale_rejected")).toBool()},
                    {QStringLiteral("active_decode"), activeDecode},
                    {QStringLiteral("playback_smoothness"),
                     preview.value(QStringLiteral("playback_smoothness")).toObject()},
                    {QStringLiteral("visible_decode_diagnostics"),
                     preview.value(QStringLiteral("visible_decode_diagnostics")).toObject()}
                };
            })) {
            writeError(socket, 503, QStringLiteral("timed out waiting for playback sync snapshot"));
            return true;
        }
        writeJson(socket, sync.value(QStringLiteral("ok")).toBool() ? 200 : 500, sync);
        return true;
    }

    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/playback/diagnostics")) {
        const QUrlQuery query(request.url);
        const bool verbose =
            queryBool(query, QStringLiteral("verbose")) ||
            queryBool(query, QStringLiteral("debug")) ||
            queryBool(query, QStringLiteral("full"));
        const QJsonObject fast = fastSnapshot();
        QJsonObject preview;
        QString liveError;
        if (!refreshPipelineSnapshotFromUi(m_uiInvokeTimeoutMs, verbose, &preview, &liveError)) {
            const QString error = liveError.isEmpty()
                ? QStringLiteral("pipeline snapshot unavailable")
                : liveError;
            writeError(socket, 503, error);
            return true;
        }

        QJsonObject diagnostics;
        diagnostics.insert(QStringLiteral("decoder_diagnostics"),
                           preview.value(QStringLiteral("decoder_diagnostics")).toObject());
        diagnostics.insert(QStringLiteral("pending_visible_requests"),
                           preview.value(QStringLiteral("pending_visible_requests")).toArray());
        diagnostics.insert(QStringLiteral("visible_decode_diagnostics"),
                           preview.value(QStringLiteral("visible_decode_diagnostics")).toObject());
        diagnostics.insert(QStringLiteral("preview_assigned_face_track_ids"),
                           preview.value(QStringLiteral("preview_assigned_face_track_ids")).toArray());
        diagnostics.insert(QStringLiteral("selected_speaker_assigned_face_track_ids"),
                           preview.value(QStringLiteral("selected_speaker_assigned_face_track_ids")).toArray());
        diagnostics.insert(QStringLiteral("visible_face_track_ids"),
                           preview.value(QStringLiteral("visible_face_track_ids")).toArray());
        diagnostics.insert(QStringLiteral("visible_decode_retention_policy"),
                           preview.value(QStringLiteral("visible_decode_retention_policy")).toObject());
        diagnostics.insert(QStringLiteral("cache_pending_visible_requests"),
                           preview.value(QStringLiteral("cache_pending_visible_requests")).toDouble());
        diagnostics.insert(QStringLiteral("playback_pending_visible_requests"),
                           preview.value(QStringLiteral("playback_pending_visible_requests")).toDouble());
        diagnostics.insert(QStringLiteral("playback_buffered_frames"),
                           preview.value(QStringLiteral("playback_buffered_frames")).toDouble());
        diagnostics.insert(QStringLiteral("unique_presentation_misses"),
                           preview.value(QStringLiteral("unique_presentation_misses")).toDouble());
        diagnostics.insert(QStringLiteral("presented_frames"),
                           preview.value(QStringLiteral("presented_frames")).toDouble());
        diagnostics.insert(QStringLiteral("preview_update_requests"),
                           preview.value(QStringLiteral("preview_update_requests")).toDouble());
        diagnostics.insert(
            QStringLiteral("preview_update_events_delivered"),
            preview.value(
                       QStringLiteral("preview_update_events_delivered"))
                .toDouble());
        diagnostics.insert(QStringLiteral("preview_updates_delivered"),
                           preview.value(
                                      QStringLiteral("preview_updates_delivered"))
                               .toDouble());
        diagnostics.insert(QStringLiteral("last_preview_update_request_ms"),
                           preview.value(QStringLiteral("last_preview_update_request_ms")).toDouble());
        diagnostics.insert(QStringLiteral("last_preview_update_event_ms"),
                           preview.value(QStringLiteral("last_preview_update_event_ms")).toDouble());
        diagnostics.insert(QStringLiteral("last_preview_update_delivered_ms"),
                           preview.value(QStringLiteral("last_preview_update_delivered_ms")).toDouble());
        diagnostics.insert(QStringLiteral("last_presented_ms"),
                           preview.value(QStringLiteral("last_presented_ms")).toDouble());
        diagnostics.insert(QStringLiteral("preview_update_posted"),
                           preview.value(QStringLiteral("preview_update_posted")).toBool());
        diagnostics.insert(QStringLiteral("preview_frame_in_progress"),
                           preview.value(QStringLiteral("preview_frame_in_progress")).toBool());
        diagnostics.insert(QStringLiteral("preview_update_dirty"),
                           preview.value(QStringLiteral("preview_update_dirty")).toBool());
        diagnostics.insert(QStringLiteral("preview_window_exposed"),
                           preview.value(QStringLiteral("preview_window_exposed")).toBool());
        diagnostics.insert(QStringLiteral("playback_decode"),
                           preview.value(QStringLiteral("playback_decode")).toObject());
        diagnostics.insert(QStringLiteral("playback_smoothness"),
                           preview.value(QStringLiteral("playback_smoothness")).toObject());
        diagnostics.insert(QStringLiteral("visible_request_attempts"),
                           preview.value(QStringLiteral("visible_request_attempts")).toDouble());
        diagnostics.insert(QStringLiteral("visible_request_dispatched"),
                           preview.value(QStringLiteral("visible_request_dispatched")).toDouble());
        diagnostics.insert(QStringLiteral("visible_request_blocked"),
                           preview.value(QStringLiteral("visible_request_blocked")).toDouble());
        diagnostics.insert(QStringLiteral("visible_request_callbacks"),
                           preview.value(QStringLiteral("visible_request_callbacks")).toDouble());
        diagnostics.insert(QStringLiteral("visible_request_null_callbacks"),
                           preview.value(QStringLiteral("visible_request_null_callbacks")).toDouble());
        diagnostics.insert(QStringLiteral("last_visible_request_decision"),
                           preview.value(QStringLiteral("last_visible_request_decision")).toString());
        diagnostics.insert(QStringLiteral("last_visible_request_block_reason"),
                           preview.value(QStringLiteral("last_visible_request_block_reason")).toString());
        diagnostics.insert(QStringLiteral("last_visible_request_backlog"),
                           preview.value(QStringLiteral("last_visible_request_backlog")).toDouble());
        diagnostics.insert(QStringLiteral("active_frame_selection"),
                           preview.value(QStringLiteral("active_frame_selection")).toString());
        diagnostics.insert(QStringLiteral("active_requested_source_frame"),
                           preview.value(QStringLiteral("active_requested_source_frame")).toDouble());
        diagnostics.insert(QStringLiteral("active_presented_source_frame"),
                           preview.value(QStringLiteral("active_presented_source_frame")).toDouble());
        diagnostics.insert(
            QStringLiteral(
                "active_presented_source_video_stream_best_effort_timestamp"),
            preview
                .value(QStringLiteral(
                    "active_presented_source_video_stream_best_effort_timestamp"))
                .toInteger(std::numeric_limits<qint64>::min()));
        diagnostics.insert(
            QStringLiteral(
                "active_presented_source_video_stream_best_effort_timestamp_available"),
            preview
                .value(QStringLiteral(
                    "active_presented_source_video_stream_best_effort_timestamp_available"))
                .toBool());
        diagnostics.insert(QStringLiteral("active_frame_exact"),
                           preview.value(QStringLiteral("active_frame_exact")).toBool());
        diagnostics.insert(QStringLiteral("active_frame_up_to_date"),
                           preview.value(QStringLiteral("active_frame_up_to_date")).toBool());
        diagnostics.insert(QStringLiteral("active_frame_not_up_to_date_failure"),
                           preview.value(QStringLiteral("active_frame_not_up_to_date_failure")).toString());
        diagnostics.insert(QStringLiteral("active_frame_stale_rejected"),
                           preview.value(QStringLiteral("active_frame_stale_rejected")).toBool());
        diagnostics.insert(QStringLiteral("playing"),
                           preview.value(QStringLiteral("playing")).toBool());
        diagnostics.insert(QStringLiteral("playback_active"),
                           fast.value(QStringLiteral("playback_active")).toBool());
        diagnostics.insert(QStringLiteral("editor_playback_active"),
                           fast.value(QStringLiteral("playback_active")).toBool());
        diagnostics.insert(QStringLiteral("fast_current_frame"),
                           fast.value(QStringLiteral("current_frame")).toDouble());
        diagnostics.insert(QStringLiteral("main_thread_heartbeat_age_ms"),
                           fast.value(QStringLiteral("main_thread_heartbeat_age_ms")).toDouble());
        diagnostics.insert(QStringLiteral("last_playhead_advance_age_ms"),
                           fast.value(QStringLiteral("last_playhead_advance_age_ms")).toDouble());
        diagnostics.insert(QStringLiteral("current_frame"),
                           preview.value(QStringLiteral("current_frame")).toDouble());
        diagnostics.insert(QStringLiteral("frame_status_refresh_count"),
                           preview.value(QStringLiteral("frame_status_refresh_count")).toDouble());
        diagnostics.insert(QStringLiteral("frame_status_last_refresh_ms"),
                           preview.value(QStringLiteral("frame_status_last_refresh_ms")).toDouble());
        diagnostics.insert(QStringLiteral("frame_status_max_refresh_ms"),
                           preview.value(QStringLiteral("frame_status_max_refresh_ms")).toDouble());
        diagnostics.insert(QStringLiteral("playback_frame_trace"),
                           preview.value(QStringLiteral("playback_frame_trace")).toArray());

        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("live"), true},
            {QStringLiteral("verbose"), verbose},
            {QStringLiteral("fast_snapshot"), fast},
            {QStringLiteral("diagnostics"), diagnostics}
        });
        return true;
    }

    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/playback/diagnostics/debug-controls")) {
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("debug_controls"), editor::debugControlsSnapshot()}
        });
        return true;
    }

    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/playback/diagnostics/frame-trace")) {
        const QUrlQuery query(request.url);
        const int limit = query.queryItemValue(QStringLiteral("limit")).toInt();
        QJsonObject preview;
        QString liveError;
        if (!refreshPipelineSnapshotFromUi(m_uiInvokeTimeoutMs, false, &preview, &liveError)) {
            const QString error = liveError.isEmpty()
                ? QStringLiteral("pipeline snapshot unavailable")
                : liveError;
            writeError(socket, 503, error);
            return true;
        }
        const QJsonArray frameTrace = preview.value(QStringLiteral("playback_frame_trace")).toArray();
        const int effectiveLimit = limit > 0 ? qMin(limit, frameTrace.size()) : frameTrace.size();
        QJsonArray result;
        const int start = frameTrace.size() - effectiveLimit;
        for (int i = start; i < frameTrace.size(); ++i) {
            result.append(frameTrace.at(i));
        }
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("trace"), result},
            {QStringLiteral("total_count"), frameTrace.size()},
            {QStringLiteral("returned_count"), result.size()}
        });
        return true;
    }

    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/playback")) {
        QJsonObject playbackConfig;
        if (!invokeOnUiThread(m_window, m_uiInvokeTimeoutMs, &playbackConfig, [this]() {
                return m_getPlaybackConfigCallback ? m_getPlaybackConfigCallback()
                                                   : QJsonObject{};
            })) {
            writeError(socket, 503, QStringLiteral("timed out waiting for playback config snapshot"));
            return true;
        }
        if (playbackConfig.isEmpty()) {
            playbackConfig = QJsonObject{{QStringLiteral("ok"), false},
                                         {QStringLiteral("error"), QStringLiteral("playback config callback not configured")}};
        }
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), playbackConfig.value(QStringLiteral("ok")).toBool(true)},
            {QStringLiteral("editor"), playbackConfig}
        });
        return true;
    }

    if (request.method == QStringLiteral("POST") && request.url.path() == QStringLiteral("/playback")) {
        QString error;
        const QJsonObject body = parseJsonObject(request.body, &error);
        if (!error.isEmpty()) {
            writeError(socket, 400, error);
            return true;
        }

        QJsonObject result;
        if (!invokeOnUiThread(m_window, m_uiInvokeTimeoutMs, &result, [this, body]() {
                return m_setPlaybackConfigCallback
                    ? m_setPlaybackConfigCallback(body)
                    : QJsonObject{{QStringLiteral("ok"), false},
                                  {QStringLiteral("error"), QStringLiteral("playback config callback not configured")}};
            })) {
            writeError(socket, 503, QStringLiteral("timed out waiting for playback config update"));
            return true;
        }
        if (!result.value(QStringLiteral("ok")).toBool()) {
            writeError(socket, 400, result.value(QStringLiteral("error")).toString(
                QStringLiteral("failed to update playback config")));
            return true;
        }

        if (!m_lastStateSnapshot.isEmpty()) {
            mergePlaybackConfigIntoState(result, &m_lastStateSnapshot);
            m_lastStateSnapshotMs = QDateTime::currentMSecsSinceEpoch();
        }

        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("editor"), result}
        });
        return true;
    }

    return false;
}

bool ControlServerWorker::handleAudioRoutes(QTcpSocket* socket, const Request& request) {
    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/audio")) {
        QJsonObject audio;
        if (!invokeOnUiThread(m_window, m_uiInvokeTimeoutMs, &audio, [this]() {
                return m_audioSnapshotCallback ? m_audioSnapshotCallback() : QJsonObject{};
            })) {
            writeError(socket, 503, QStringLiteral("timed out waiting for audio snapshot"));
            return true;
        }
        if (audio.isEmpty()) {
            audio = QJsonObject{{QStringLiteral("ok"), false},
                                {QStringLiteral("error"), QStringLiteral("audio snapshot callback not configured")}};
        }
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), audio.value(QStringLiteral("ok")).toBool(true)},
            {QStringLiteral("audio"), audio}
        });
        return true;
    }

    if (request.method == QStringLiteral("POST") && request.url.path() == QStringLiteral("/audio")) {
        QString error;
        const QJsonObject body = parseJsonObject(request.body, &error);
        if (!error.isEmpty()) {
            writeError(socket, 400, error);
            return true;
        }

        QJsonObject result;
        if (!invokeOnUiThread(m_window, m_uiInvokeTimeoutMs, &result, [this, body]() {
                return m_setAudioConfigCallback
                    ? m_setAudioConfigCallback(body)
                    : QJsonObject{{QStringLiteral("ok"), false},
                                  {QStringLiteral("error"), QStringLiteral("audio config callback not configured")}};
            })) {
            writeError(socket, 503, QStringLiteral("timed out waiting for audio config update"));
            return true;
        }
        if (!result.value(QStringLiteral("ok")).toBool()) {
            writeError(socket, 400, result.value(QStringLiteral("error")).toString(
                QStringLiteral("failed to update audio config")));
            return true;
        }

        if (!m_lastStateSnapshot.isEmpty() && result.value(QStringLiteral("audio")).isObject()) {
            const QJsonObject audio = result.value(QStringLiteral("audio")).toObject();
            static const QStringList audioStateKeys = {
                QStringLiteral("audioAmplifyEnabled"),
                QStringLiteral("audioAmplifyDb"),
                QStringLiteral("audioNormalizeEnabled"),
                QStringLiteral("audioNormalizeTargetDb"),
                QStringLiteral("audioStereoToMonoEnabled"),
                QStringLiteral("audioSelectiveNormalizeEnabled"),
                QStringLiteral("audioSelectiveNormalizeMinSegmentSeconds"),
                QStringLiteral("audioSelectiveNormalizePeakDb"),
                QStringLiteral("audioSelectiveNormalizePasses"),
                QStringLiteral("audioSelectiveNormalizeOverlayVisible"),
                QStringLiteral("audioTranscriptNormalizeEnabled"),
                QStringLiteral("audioWaveformPreviewPostProcessing"),
                QStringLiteral("audioPeakReductionEnabled"),
                QStringLiteral("audioPeakThresholdDb"),
                QStringLiteral("audioLimiterEnabled"),
                QStringLiteral("audioLimiterThresholdDb"),
                QStringLiteral("audioCompressorEnabled"),
                QStringLiteral("audioCompressorThresholdDb"),
                QStringLiteral("audioCompressorRatio"),
                QStringLiteral("audioSoftClipEnabled")
            };
            for (const QString& key : audioStateKeys) {
                if (audio.contains(key)) {
                    m_lastStateSnapshot.insert(key, audio.value(key));
                }
            }
            m_lastStateSnapshotMs = QDateTime::currentMSecsSinceEpoch();
        }

        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("editor"), result}
        });
        return true;
    }

    return false;
}

bool ControlServerWorker::handleDebugRoutes(QTcpSocket* socket, const Request& request) {
    if (request.method == QStringLiteral("GET") && request.url.path() == QStringLiteral("/debug")) {
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("debug"), editor::debugControlsSnapshot()}
        });
        return true;
    }

    if (request.method == QStringLiteral("POST") && request.url.path() == QStringLiteral("/debug")) {
        QString error;
        const QJsonObject body = parseJsonObject(request.body, &error);
        if (!error.isEmpty()) {
            writeError(socket, 400, error);
            return true;
        }
        bool updatedAny = false;
        for (auto it = body.begin(); it != body.end(); ++it) {
            if (it.key() == QStringLiteral("ok")) {
                continue;
            }
            if (it.value().isBool()) {
                if (!editor::setDebugOption(it.key(), it.value()) &&
                    !editor::setDebugControl(it.key(), it.value().toBool())) {
                    writeError(socket, 400, QStringLiteral("invalid debug field: %1").arg(it.key()));
                    return true;
                }
            } else if (it.value().isString()) {
                editor::DebugLogLevel level = editor::DebugLogLevel::Off;
                if (editor::parseDebugLogLevel(it.value().toString(), &level)) {
                    if (!editor::setDebugControlLevel(it.key(), level)) {
                        writeError(socket, 400, QStringLiteral("invalid debug field: %1").arg(it.key()));
                        return true;
                    }
                } else {
                    if (!editor::setDebugOption(it.key(), it.value())) {
                        writeError(socket, 400, QStringLiteral("invalid debug field: %1").arg(it.key()));
                        return true;
                    }
                }
            } else if (editor::setDebugOption(it.key(), it.value())) {
            } else {
                writeError(socket, 400, QStringLiteral("invalid debug field: %1").arg(it.key()));
                return true;
            }
            updatedAny = true;
        }
        if (!updatedAny) {
            writeError(socket, 400, QStringLiteral("no debug fields supplied"));
            return true;
        }
        writeJson(socket, 200, QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("debug"), editor::debugControlsSnapshot()}
        });
        return true;
    }

    return false;
}

bool ControlServerWorker::handleRenderRoutes(QTcpSocket* socket, const Request& request) {
    const auto renderConfig = []() {
        return QJsonObject{
            {QStringLiteral("segment_decode_lookahead_frames"),
             render_detail::renderSegmentDecodeLookaheadFrames()},
            {QStringLiteral("segment_decode_lookahead_effective_frames"),
             render_detail::effectiveRenderSegmentDecodeLookaheadFrames()},
            {QStringLiteral("segment_decode_lookahead_autotune"),
             render_detail::renderSegmentDecodeLookaheadAutotuneEnabled()},
            {QStringLiteral("last_boundary_decode_wait_ms"),
             static_cast<qint64>(
                 render_detail::renderSegmentDecodeLookaheadLastBoundaryWaitMs())},
            {QStringLiteral("autotune_adjustment_count"),
             static_cast<qint64>(
                 render_detail::renderSegmentDecodeLookaheadAdjustmentCount())},
            {QStringLiteral("autotune_last_reason"),
             QString::fromLatin1(
                 render_detail::renderSegmentDecodeLookaheadLastAutotuneReason())},
            {QStringLiteral("last_decode_wait_share_permille"),
             render_detail::renderSegmentDecodeLookaheadLastWaitSharePermille()},
            {QStringLiteral("last_decode_spike_ms"),
             static_cast<qint64>(
                 render_detail::renderSegmentDecodeLookaheadLastSpikeMs())},
            {QStringLiteral("autotune_pressure_window_count"),
             render_detail::renderSegmentDecodeLookaheadPressureWindowCount()},
            {QStringLiteral("autotune_cooldown_windows_remaining"),
             render_detail::renderSegmentDecodeLookaheadCooldownWindowsRemaining()},
            {QStringLiteral("clean_boundary_count"),
             render_detail::renderSegmentDecodeLookaheadCleanBoundaryCount()},
            {QStringLiteral("minimum_frames"), 0},
            {QStringLiteral("maximum_frames"),
             render_detail::kMaximumRenderSegmentDecodeLookaheadFrames},
            {QStringLiteral("applies_to_active_render"), true}};
    };

    if (request.url.path() == QStringLiteral("/render/config")) {
        if (request.method == QStringLiteral("GET")) {
            writeJson(socket, 200, QJsonObject{
                {QStringLiteral("ok"), true},
                {QStringLiteral("config"), renderConfig()}});
            return true;
        }
        if (request.method == QStringLiteral("POST")) {
            QString error;
            const QJsonObject body = parseJsonObject(request.body, &error);
            if (!error.isEmpty()) {
                writeError(socket, 400, error);
                return true;
            }
            const QString framesField =
                QStringLiteral("segment_decode_lookahead_frames");
            const QString autotuneField =
                QStringLiteral("segment_decode_lookahead_autotune");
            if (body.isEmpty()) {
                writeError(socket, 400, QStringLiteral("no render config fields supplied"));
                return true;
            }
            for (auto it = body.constBegin(); it != body.constEnd(); ++it) {
                if (it.key() != framesField && it.key() != autotuneField) {
                    writeError(socket, 400, QStringLiteral(
                        "invalid render config field: %1").arg(it.key()));
                    return true;
                }
            }
            if (body.contains(framesField)) {
                const QJsonValue value = body.value(framesField);
                const double requested = value.toDouble();
                if (!value.isDouble() || !std::isfinite(requested) ||
                    std::floor(requested) != requested || requested < 0.0 ||
                    requested > static_cast<double>(
                        render_detail::kMaximumRenderSegmentDecodeLookaheadFrames)) {
                    writeError(socket, 400, QStringLiteral(
                        "%1 must be an integer from 0 through %2")
                        .arg(framesField)
                        .arg(render_detail::kMaximumRenderSegmentDecodeLookaheadFrames));
                    return true;
                }
            }
            if (body.contains(autotuneField) &&
                !body.value(autotuneField).isBool()) {
                writeError(socket, 400, QStringLiteral(
                    "%1 must be boolean").arg(autotuneField));
                return true;
            }
            if (body.contains(framesField)) {
                render_detail::setRenderSegmentDecodeLookaheadFrames(
                    body.value(framesField).toInt());
            }
            if (body.contains(autotuneField)) {
                render_detail::setRenderSegmentDecodeLookaheadAutotuneEnabled(
                    body.value(autotuneField).toBool());
            }
            writeJson(socket, 200, QJsonObject{
                {QStringLiteral("ok"), true},
                {QStringLiteral("config"), renderConfig()}});
            return true;
        }
        writeError(socket, 405, QStringLiteral("method not allowed"));
        return true;
    }

    if (request.method != QStringLiteral("GET") || request.url.path() != QStringLiteral("/render/status")) {
        return false;
    }

    QJsonObject renderResult;
    if (m_renderResultCallback) {
        renderResult = m_renderResultCallback();
    }
    const bool usedGpu = renderResult.value(QStringLiteral("usedGpu")).toBool(false);
    writeJson(socket, 200, QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("active"), renderResult.value(QStringLiteral("active")).toBool(false)},
        {QStringLiteral("status"), renderResult.value(QStringLiteral("status")).toString()},
        {QStringLiteral("usingGpu"), usedGpu},
        {QStringLiteral("path"), usedGpu ? QStringLiteral("gpu") : QStringLiteral("unavailable")},
        {QStringLiteral("encoder"), renderResult.value(QStringLiteral("encoderLabel")).toString()},
        {QStringLiteral("usedHardwareEncode"), renderResult.value(QStringLiteral("usedHardwareEncode")).toBool(false)},
        {QStringLiteral("framesCompleted"), renderResult.value(QStringLiteral("framesCompleted")).toVariant().toLongLong()},
        {QStringLiteral("totalFrames"), renderResult.value(QStringLiteral("totalFrames")).toVariant().toLongLong()},
        {QStringLiteral("outputPath"), renderResult.value(QStringLiteral("outputPath")).toString()},
        {QStringLiteral("config"), renderConfig()},
        {QStringLiteral("liveRenderProgress"), renderResult.value(QStringLiteral("live")).toObject()},
        {QStringLiteral("lastRenderResult"), renderResult}
    });
    return true;
}

bool ControlServerWorker::handleHardwareRoutes(QTcpSocket* socket, const Request& request) {
    if (request.method != QStringLiteral("GET") || request.url.path() != QStringLiteral("/hardware")) {
        return false;
    }

    QJsonObject hardware;
    const RuntimeCapabilities capabilities = detectRuntimeCapabilities();
    QJsonArray audioBackends;
    for (const AudioOutputBackendCapability& candidate :
         capabilities.audioOutputBackends) {
        audioBackends.append(QJsonObject{
            {QStringLiteral("id"), QString::fromStdString(candidate.id)},
            {QStringLiteral("label"), QString::fromStdString(candidate.label)},
            {QStringLiteral("preference"), candidate.preference},
            {QStringLiteral("compiled"), candidate.compiled},
            {QStringLiteral("operating_system_supported"),
             candidate.operatingSystemSupported},
            {QStringLiteral("reason"), QString::fromStdString(candidate.reason)}
        });
    }
    hardware[QStringLiteral("operating_system")] =
        QString::fromStdString(capabilities.operatingSystem);
    hardware[QStringLiteral("audio_output_backends")] = audioBackends;
    QJsonArray videoDecodeBackends;
    for (const jcut::VideoDecodeBackendCapability& candidate :
         capabilities.videoDecodeBackends) {
        QJsonArray codecs;
        for (AVCodecID codecId : candidate.codecIds) {
            codecs.append(QString::fromLatin1(avcodec_get_name(codecId)));
        }
        videoDecodeBackends.append(QJsonObject{
            {QStringLiteral("id"), QString::fromStdString(candidate.id)},
            {QStringLiteral("label"), QString::fromStdString(candidate.label)},
            {QStringLiteral("preference"), candidate.preference},
            {QStringLiteral("compiled"), candidate.compiled},
            {QStringLiteral("operating_system_supported"),
             candidate.operatingSystemSupported},
            {QStringLiteral("available"), candidate.available},
            {QStringLiteral("device_path"),
             QString::fromStdString(candidate.devicePath)},
            {QStringLiteral("codecs"), codecs},
            {QStringLiteral("reason"), QString::fromStdString(candidate.reason)}
        });
    }
    hardware[QStringLiteral("video_decode_backends")] = videoDecodeBackends;

    QProcess cpuProc;
    cpuProc.start("lscpu");
    cpuProc.waitForFinished(2000);
    QString cpuInfo = QString::fromUtf8(cpuProc.readAllStandardOutput());
    QStringList cpuLines = cpuInfo.split('\n');
    QString cpuModel, cpuCores, cpuThreads, cpuMHz;
    for (const QString& line : cpuLines) {
        if (line.startsWith("Model name:")) {
            cpuModel = line.mid(11).trimmed();
        } else if (line.startsWith("CPU(s):")) {
            cpuCores = line.mid(7).trimmed();
        } else if (line.startsWith("Thread(s) per core:")) {
            cpuThreads = line.mid(18).trimmed().remove(':');
        } else if (line.startsWith("CPU MHz:")) {
            cpuMHz = line.mid(8).trimmed();
        }
    }
    hardware[QStringLiteral("cpu_model")] = cpuModel;
    hardware[QStringLiteral("cpu_cores")] = cpuCores;
    hardware[QStringLiteral("cpu_threads")] = cpuThreads;
    hardware[QStringLiteral("cpu_mhz")] = cpuMHz;

    QProcess memProc;
    memProc.start("free", QStringList() << "-h");
    memProc.waitForFinished(2000);
    QString memInfo = QString::fromUtf8(memProc.readAllStandardOutput());
    QStringList memLines = memInfo.split('\n');
    for (const QString& line : memLines) {
        if (line.startsWith("Mem:")) {
            QStringList parts = line.simplified().split(' ');
            if (parts.size() >= 2) {
                hardware[QStringLiteral("memory_total")] = parts.at(1);
            }
            if (parts.size() >= 3) {
                hardware[QStringLiteral("memory_used")] = parts.at(2);
            }
            if (parts.size() >= 4) {
                hardware[QStringLiteral("memory_free")] = parts.at(3);
            }
            break;
        }
    }

    QProcess gpuProc;
    gpuProc.start("nvidia-smi", QStringList() << "--query-gpu=name,memory.total,memory.used,utilization.gpu" << "--format=csv,noheader");
    gpuProc.waitForFinished(2000);
    if (gpuProc.exitCode() == 0) {
        QString gpuInfo = QString::fromUtf8(gpuProc.readAllStandardOutput()).trimmed();
        if (!gpuInfo.isEmpty()) {
            QStringList gpuParts = gpuInfo.split(',');
            if (gpuParts.size() >= 1) {
                hardware[QStringLiteral("nvidia_gpu")] = gpuParts.at(0).trimmed();
            }
            if (gpuParts.size() >= 2) {
                hardware[QStringLiteral("nvidia_memory")] = gpuParts.at(1).trimmed();
            }
            if (gpuParts.size() >= 4) {
                hardware[QStringLiteral("nvidia_utilization")] = gpuParts.at(3).trimmed();
            }
        }
    }

    QProcess amdProc;
    amdProc.start("lspci", QStringList() << "-v" << "-mm");
    amdProc.waitForFinished(2000);
    QString pciInfo = QString::fromUtf8(amdProc.readAllStandardOutput());
    if (pciInfo.contains("AMD") || pciInfo.contains("Radeon")) {
        hardware[QStringLiteral("amd_gpu_detected")] = true;
    }

    QProcess cudaProc;
    cudaProc.start("nvcc", QStringList() << "--version");
    cudaProc.waitForFinished(2000);
    if (cudaProc.exitCode() == 0) {
        QString cudaVersion = QString::fromUtf8(cudaProc.readAllStandardOutput());
        if (cudaVersion.contains("release")) {
            int start = cudaVersion.indexOf("release") + 8;
            int end = cudaVersion.indexOf(',', start);
            if (end > start) {
                hardware[QStringLiteral("cuda_version")] = cudaVersion.mid(start, end - start).trimmed();
            }
        }
    }

    QProcess vaapiProc;
    vaapiProc.start("vainfo");
    vaapiProc.waitForFinished(2000);
    if (vaapiProc.exitCode() == 0) {
        QString vaapiInfo = QString::fromUtf8(vaapiProc.readAllStandardOutput());
        if (vaapiInfo.contains("VAProfile")) {
            hardware[QStringLiteral("vaapi_available")] = true;
        }
    }

    writeJson(socket, 200, QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("hardware"), hardware}
    });
    return true;
}

bool ControlServerWorker::handleFallback(QTcpSocket* socket, const Request& request) {
    if (request.url.path().isEmpty()) {
        writeError(socket, 400, QStringLiteral("invalid request"));
        return true;
    }

    writeError(socket,
               request.method == QStringLiteral("GET") || request.method == QStringLiteral("POST") ? 404 : 405,
               request.method == QStringLiteral("GET") || request.method == QStringLiteral("POST")
                   ? QStringLiteral("not found")
                   : QStringLiteral("method not allowed"));
    return true;
}

} // namespace control_server
