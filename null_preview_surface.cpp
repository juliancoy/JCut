#include "null_preview_surface.h"

#include "background_fill_effect.h"

#include <QFontMetrics>
#include <QJsonArray>
#include <QPainter>
#include <QPaintEvent>
#include <QStringList>

namespace {
PreviewSurface::PlaybackTuning normalizedPlaybackTuning(const PreviewSurface::PlaybackTuning& tuning)
{
    PreviewSurface::PlaybackTuning normalized = tuning;
    normalized.visibleBacklogLimit = qBound(1, normalized.visibleBacklogLimit, 16);
    normalized.sourceLookaheadFrames = qBound(1, normalized.sourceLookaheadFrames, 32);
    normalized.proxyLookaheadFrames = qBound(1, normalized.proxyLookaheadFrames, 64);
    normalized.prefetchMaxQueueDepth = qBound(1, normalized.prefetchMaxQueueDepth, 32);
    normalized.prefetchMaxInflight = qBound(1, normalized.prefetchMaxInflight, 16);
    normalized.prefetchMaxPerTick = qBound(1, normalized.prefetchMaxPerTick, 16);
    normalized.visibleQueueReserve = qBound(0, normalized.visibleQueueReserve, 64);
    normalized.playbackWindowAhead = qBound(1, normalized.playbackWindowAhead, 24);
    normalized.maxVisibleDecodeFps = qBound(1, normalized.maxVisibleDecodeFps, 120);
    normalized.decodeAutotuneChurnObsoleteRatePermille =
        qBound(0, normalized.decodeAutotuneChurnObsoleteRatePermille, 1000);
    normalized.decodeAutotuneMaxBoostLevel = qBound(0, normalized.decodeAutotuneMaxBoostLevel, 8);
    normalized.decodeAutotuneMinAdjustIntervalMs =
        qBound(100, normalized.decodeAutotuneMinAdjustIntervalMs, 30000);
    normalized.decodeAutotuneWindowMs = qBound(500, normalized.decodeAutotuneWindowMs, 60000);
    normalized.decodeAutotuneMinSamples = qBound(1, normalized.decodeAutotuneMinSamples, 600);
    normalized.decodeAutotuneStarvedLateRatePermille =
        qBound(0, normalized.decodeAutotuneStarvedLateRatePermille, 1000);
    normalized.decodeAutotuneStarvedExactHitRatePermille =
        qBound(0, normalized.decodeAutotuneStarvedExactHitRatePermille, 1000);
    normalized.decodeAutotuneStarvedAvgFrameLag =
        qBound(1, normalized.decodeAutotuneStarvedAvgFrameLag, 120);
    normalized.decodeAutotuneRecoveredLateRatePermille =
        qBound(0, normalized.decodeAutotuneRecoveredLateRatePermille, 1000);
    normalized.decodeAutotuneRecoveredExactHitRatePermille =
        qBound(0, normalized.decodeAutotuneRecoveredExactHitRatePermille, 1000);
    normalized.decodeAutotuneRecoveredAvgFrameLag =
        qBound(1, normalized.decodeAutotuneRecoveredAvgFrameLag, 120);
    normalized.decodeAutotuneMaxVisibleBacklogLimit =
        qBound(1, normalized.decodeAutotuneMaxVisibleBacklogLimit, 16);
    normalized.decodeAutotuneMaxSourceLookaheadFrames =
        qBound(1, normalized.decodeAutotuneMaxSourceLookaheadFrames, 32);
    normalized.decodeAutotuneMaxProxyLookaheadFrames =
        qBound(1, normalized.decodeAutotuneMaxProxyLookaheadFrames, 64);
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
        qBound(1, normalized.decodeAutotuneVisibleBacklogStep, 8);
    normalized.decodeAutotuneLookaheadStep =
        qBound(1, normalized.decodeAutotuneLookaheadStep, 16);
    normalized.decodeAutotuneMaxPrefetchMaxQueueDepth =
        qBound(1, normalized.decodeAutotuneMaxPrefetchMaxQueueDepth, 32);
    normalized.decodeAutotuneMaxPrefetchMaxInflight =
        qBound(1, normalized.decodeAutotuneMaxPrefetchMaxInflight, 16);
    normalized.decodeAutotuneMaxPrefetchMaxPerTick =
        qBound(1, normalized.decodeAutotuneMaxPrefetchMaxPerTick, 16);
    normalized.decodeAutotuneMaxVisibleQueueReserve =
        qBound(0, normalized.decodeAutotuneMaxVisibleQueueReserve, 64);
    normalized.decodeAutotuneMaxPlaybackWindowAhead =
        qBound(1, normalized.decodeAutotuneMaxPlaybackWindowAhead, 24);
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
        qBound(1, normalized.decodeAutotunePrefetchQueueDepthStep, 16);
    normalized.decodeAutotunePrefetchConcurrencyStep =
        qBound(1, normalized.decodeAutotunePrefetchConcurrencyStep, 8);
    normalized.decodeAutotuneVisibleQueueReserveStep =
        qBound(1, normalized.decodeAutotuneVisibleQueueReserveStep, 16);
    normalized.decodeAutotunePlaybackWindowAheadStep =
        qBound(1, normalized.decodeAutotunePlaybackWindowAheadStep, 8);
    return normalized;
}
}

NullPreviewSurface::NullPreviewSurface(QWidget* parent)
    : QWidget(parent)
{
    m_playbackTuning = normalizedPlaybackTuning(m_playbackTuning);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAutoFillBackground(false);
    setMinimumSize(160, 120);
}

void NullPreviewSurface::setPlaybackState(bool playing) { m_playing = playing; requestRepaint(); }
void NullPreviewSurface::setPlaybackSpeed(qreal speed) { m_playbackSpeed = qBound<qreal>(0.1, speed, 4.0); }
void NullPreviewSurface::setCurrentFrame(int64_t frame)
{
    const int64_t boundedFrame = qMax<int64_t>(0, frame);
    if (m_currentFrame == boundedFrame) {
        return;
    }
    m_currentFrame = boundedFrame;
    if (!m_playing) {
        requestRepaint();
    }
}
void NullPreviewSurface::setCurrentPlaybackSample(int64_t samplePosition)
{
    const int64_t boundedSample = qMax<int64_t>(0, samplePosition);
    if (m_currentSample == boundedSample) {
        return;
    }
    m_currentSample = boundedSample;
    if (!m_playing) {
        requestRepaint();
    }
}
void NullPreviewSurface::setClipCount(int count) { m_clipCount = qMax(0, count); requestRepaint(); }
void NullPreviewSurface::setSelectedClipId(const QString& clipId) { m_selectedClipId = clipId; requestRepaint(); }
void NullPreviewSurface::setTimelineClips(const QVector<TimelineClip>& clips) { m_clips = clips; requestRepaint(); }
void NullPreviewSurface::setTimelineTracks(const QVector<TimelineTrack>& tracks) { m_tracks = tracks; requestRepaint(); }
void NullPreviewSurface::setRenderSyncMarkers(const QVector<RenderSyncMarker>& markers) { m_markers = markers; }
void NullPreviewSurface::setExportRanges(const QVector<ExportRangeSegment>& ranges) { m_exportRanges = ranges; }
void NullPreviewSurface::setPlaybackTimingContext(const PlaybackTimingContext& timing) { m_playbackTiming = timing; }
void NullPreviewSurface::setUseProxyMedia(bool useProxyMedia) { m_useProxyMedia = useProxyMedia; }
void NullPreviewSurface::invalidateTranscriptOverlayCache(const QString&) {}
void NullPreviewSurface::beginBulkUpdate() { ++m_bulkUpdateDepth; }
void NullPreviewSurface::endBulkUpdate()
{
    if (m_bulkUpdateDepth > 0) {
        --m_bulkUpdateDepth;
    }
    if (m_bulkUpdateDepth == 0) {
        requestRepaint();
    }
}
QString NullPreviewSurface::backendName() const { return QStringLiteral("Offscreen Placeholder Preview"); }
void NullPreviewSurface::setRenderBackendPreference(const QString& backendName) { m_backendLabel = backendName.trimmed().isEmpty() ? QStringLiteral("offscreen-placeholder") : backendName.trimmed(); requestRepaint(); }
void NullPreviewSurface::setAudioMuted(bool muted) { m_audioMuted = muted; requestRepaint(); }
void NullPreviewSurface::setAudioVolume(qreal volume) { m_audioVolume = qBound<qreal>(0.0, volume, 1.0); requestRepaint(); }
void NullPreviewSurface::setOutputSize(const QSize& size) { m_outputSize = QSize(qMax(16, size.width()), qMax(16, size.height())); requestRepaint(); }
void NullPreviewSurface::setHideOutsideOutputWindow(bool hide) { m_hideOutsideOutputWindow = hide; requestRepaint(); }
void NullPreviewSurface::setBypassGrading(bool bypass) { m_bypassGrading = bypass; requestRepaint(); }
void NullPreviewSurface::setCorrectionsEnabled(bool enabled) { m_correctionsEnabled = enabled; requestRepaint(); }
void NullPreviewSurface::setShowCorrectionOverlays(bool show) { m_showCorrectionOverlays = show; requestRepaint(); }
void NullPreviewSurface::setSelectedCorrectionPolygon(int polygonIndex) { m_selectedCorrectionPolygon = polygonIndex; requestRepaint(); }
void NullPreviewSurface::setBackgroundColor(const QColor& color) { m_backgroundColor = color; requestRepaint(); }
void NullPreviewSurface::setPreviewZoom(qreal zoom) { m_previewZoom = qMax<qreal>(0.1, zoom); requestRepaint(); }
void NullPreviewSurface::setInstagramSafeAreaGuidesVisible(bool visible) { m_instagramSafeAreaGuides = visible; requestRepaint(); }
void NullPreviewSurface::setAlignmentGridGuidesVisible(bool visible) { m_alignmentGridGuides = visible; requestRepaint(); }
void NullPreviewSurface::setShowSpeakerTrackPoints(bool show) { m_showSpeakerTrackPoints = show; requestRepaint(); }
void NullPreviewSurface::setShowSpeakerTrackBoxes(bool show) { m_showSpeakerTrackBoxes = show; requestRepaint(); }
void NullPreviewSurface::setShowRawDetections(bool show) { m_showRawDetections = show; requestRepaint(); }
void NullPreviewSurface::setShowCurrentSpeakerName(bool show) { m_showCurrentSpeakerName = show; requestRepaint(); }
void NullPreviewSurface::setShowCurrentSpeakerOrganization(bool show) { m_showCurrentSpeakerOrganization = show; requestRepaint(); }
void NullPreviewSurface::setCurrentSpeakerNameTextScale(qreal scale) { m_currentSpeakerNameTextScale = qBound<qreal>(0.25, scale, 3.0); requestRepaint(); }
void NullPreviewSurface::setCurrentSpeakerOrganizationTextScale(qreal scale) { m_currentSpeakerOrganizationTextScale = qBound<qreal>(0.25, scale, 3.0); requestRepaint(); }
void NullPreviewSurface::setCurrentSpeakerNameVerticalPosition(qreal position) { m_currentSpeakerNameVerticalPosition = qBound<qreal>(0.0, position, 1.0); requestRepaint(); }
void NullPreviewSurface::setCurrentSpeakerOrganizationVerticalPosition(qreal position) { m_currentSpeakerOrganizationVerticalPosition = qBound<qreal>(0.0, position, 1.0); requestRepaint(); }
void NullPreviewSurface::setCurrentSpeakerNameColor(const QColor& color) { if (color.isValid()) m_currentSpeakerNameColor = color; requestRepaint(); }
void NullPreviewSurface::setCurrentSpeakerOrganizationColor(const QColor& color) { if (color.isValid()) m_currentSpeakerOrganizationColor = color; requestRepaint(); }
void NullPreviewSurface::setCurrentSpeakerBackgroundColor(const QColor& color) { if (color.isValid()) m_currentSpeakerBackgroundColor = color; requestRepaint(); }
void NullPreviewSurface::setCurrentSpeakerBorderColor(const QColor& color) { if (color.isValid()) m_currentSpeakerBorderColor = color; requestRepaint(); }
void NullPreviewSurface::setCurrentSpeakerBackgroundCornerRadius(qreal radius) { m_currentSpeakerBackgroundCornerRadius = qBound<qreal>(0.0, radius, 128.0); requestRepaint(); }
void NullPreviewSurface::setCurrentSpeakerBorderWidth(qreal width) { m_currentSpeakerBorderWidth = qBound<qreal>(0.0, width, 16.0); requestRepaint(); }
void NullPreviewSurface::setCurrentSpeakerShadowEnabled(bool enabled) { m_currentSpeakerShadowEnabled = enabled; requestRepaint(); }
void NullPreviewSurface::setCurrentSpeakerShadowColor(const QColor& color) { if (color.isValid()) m_currentSpeakerShadowColor = color; requestRepaint(); }
void NullPreviewSurface::setTranscriptOverlayTimingPaddingMs(int, int, int) {}
void NullPreviewSurface::setPlaybackStatusOverlayText(const QString& text) { m_playbackStatusOverlayText = text.trimmed(); requestRepaint(); }
void NullPreviewSurface::setPlaybackStatusOverlayProgress(qreal progress) { m_playbackStatusOverlayProgress = progress < 0.0 ? -1.0 : qBound<qreal>(0.0, progress, 1.0); requestRepaint(); }
void NullPreviewSurface::setFacestreamOverlaySource(const QString& source) { m_facedetectionsOverlaySource = source.trimmed().isEmpty() ? QStringLiteral("all") : source.trimmed(); requestRepaint(); }
void NullPreviewSurface::setSelectedSpeakerAssignedFaceTrackIds(const QSet<int>&) {}
void NullPreviewSurface::setAudioSpeakerHoverModalEnabled(bool enabled) { m_audioSpeakerHoverModalEnabled = enabled; }
void NullPreviewSurface::setAudioWaveformVisible(bool visible) { m_audioWaveformVisible = visible; requestRepaint(); }
void NullPreviewSurface::setAudioVisualizationMode(AudioVisualizationMode mode) { m_audioVisualizationMode = mode; requestRepaint(); }
void NullPreviewSurface::setLoiaconoSpectrumSettings(const LoiaconoSpectrumSettings& settings) { m_loiaconoSpectrumSettings = settings; }
bool NullPreviewSurface::audioSpeakerHoverModalEnabled() const { return m_audioSpeakerHoverModalEnabled; }
bool NullPreviewSurface::audioWaveformVisible() const { return m_audioWaveformVisible; }
void NullPreviewSurface::setViewMode(ViewMode mode) { m_viewMode = mode; requestRepaint(); }
PreviewSurface::ViewMode NullPreviewSurface::viewMode() const { return m_viewMode; }
void NullPreviewSurface::setAudioDynamicsSettings(const AudioDynamicsSettings& settings) { m_audioDynamics = settings; }
PreviewSurface::AudioDynamicsSettings NullPreviewSurface::audioDynamicsSettings() const { return m_audioDynamics; }
void NullPreviewSurface::setTranscriptOverlayInteractionEnabled(bool enabled) { m_transcriptOverlayInteractionEnabled = enabled; requestRepaint(); }
void NullPreviewSurface::setTitleOverlayInteractionOnly(bool enabled) { m_titleOverlayInteractionOnly = enabled; requestRepaint(); }
void NullPreviewSurface::setFaceDetectionsAssignmentInteractionEnabled(bool enabled) { m_faceStreamAssignmentInteractionEnabled = enabled; requestRepaint(); }
void NullPreviewSurface::setCorrectionDrawMode(bool enabled) { m_correctionDrawMode = enabled; requestRepaint(); }
bool NullPreviewSurface::correctionDrawMode() const { return m_correctionDrawMode; }
bool NullPreviewSurface::transcriptOverlayInteractionEnabled() const { return m_transcriptOverlayInteractionEnabled; }
bool NullPreviewSurface::titleOverlayInteractionOnly() const { return m_titleOverlayInteractionOnly; }
bool NullPreviewSurface::faceStreamAssignmentInteractionEnabled() const { return m_faceStreamAssignmentInteractionEnabled; }
void NullPreviewSurface::setCorrectionDraftPoints(const QVector<QPointF>& points) { m_correctionDraftPoints = points; requestRepaint(); }
qreal NullPreviewSurface::previewZoom() const { return m_previewZoom; }
void NullPreviewSurface::resetPreviewPan() {}
QSize NullPreviewSurface::outputSize() const { return m_outputSize; }
bool NullPreviewSurface::bypassGrading() const { return m_bypassGrading; }
bool NullPreviewSurface::correctionsEnabled() const { return m_correctionsEnabled; }
bool NullPreviewSurface::audioMuted() const { return m_audioMuted; }
int NullPreviewSurface::audioVolumePercent() const { return qRound(m_audioVolume * 100.0); }
QString NullPreviewSurface::activeAudioClipLabel() const
{
    for (const TimelineClip& clip : m_clips) {
        if (clip.id == m_selectedClipId) {
            return clip.id;
        }
    }
    return m_selectedClipId;
}
bool NullPreviewSurface::preparePlaybackAdvance(int64_t) { return true; }
bool NullPreviewSurface::preparePlaybackAdvanceSample(int64_t) { return true; }
bool NullPreviewSurface::warmPlaybackLookahead(int, int) { return true; }
void NullPreviewSurface::setPlaybackTuning(const PlaybackTuning& tuning) { m_playbackTuning = normalizedPlaybackTuning(tuning); }
PreviewSurface::PlaybackTuning NullPreviewSurface::playbackTuning() const { return m_playbackTuning; }
QImage NullPreviewSurface::latestPresentedFrameImageForClip(const QString&) const { return {}; }
QVector<PreviewSurface::PipelineStageSnapshot> NullPreviewSurface::livePipelineSnapshots() const { return {}; }
PreviewSurface::PresentationTelemetrySnapshot
NullPreviewSurface::presentationTelemetrySnapshot() const
{
    return {};
}
QJsonObject NullPreviewSurface::pipelineHealthSnapshot() const
{
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("backend"), QStringLiteral("offscreen_placeholder")},
        {QStringLiteral("clip_count"), m_clips.size()},
        {QStringLiteral("selected_clip_id"), m_selectedClipId},
        {QStringLiteral("current_frame"), static_cast<qint64>(m_currentFrame)},
        {QStringLiteral("current_sample"), static_cast<qint64>(m_currentSample)},
        {QStringLiteral("playback_speed"), m_playbackSpeed},
        {QStringLiteral("playing"), m_playing},
        {QStringLiteral("pipeline_stages"), QJsonArray{}}
    };
}
QJsonObject NullPreviewSurface::profilingSnapshot() const
{
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("backend"), QStringLiteral("offscreen_placeholder")},
        {QStringLiteral("clip_count"), m_clips.size()},
        {QStringLiteral("selected_clip_id"), m_selectedClipId},
        {QStringLiteral("playback_status_overlay_text"), m_playbackStatusOverlayText},
        {QStringLiteral("playback_status_overlay_progress"), m_playbackStatusOverlayProgress},
        {QStringLiteral("current_frame"), static_cast<qint64>(m_currentFrame)},
        {QStringLiteral("playback_speed"), m_playbackSpeed},
        {QStringLiteral("playing"), m_playing}
    };
}
void NullPreviewSurface::resetProfilingStats() {}
bool NullPreviewSurface::selectedOverlayIsTranscript() const { return false; }

void NullPreviewSurface::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event)

    QPainter painter(this);
    painter.fillRect(rect(), m_backgroundColor);

    QRect panel = rect().adjusted(16, 16, -16, -16);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(16, 22, 30, 220));
    painter.drawRoundedRect(panel, 14, 14);

    painter.setPen(QColor(QStringLiteral("#eef4fb")));
    QFont titleFont = painter.font();
    titleFont.setPointSize(qMax(10, titleFont.pointSize() + 2));
    titleFont.setBold(true);
    painter.setFont(titleFont);
    painter.drawText(panel.adjusted(18, 16, -18, -16),
                     Qt::AlignTop | Qt::AlignLeft,
                     QStringLiteral("Offscreen Preview Placeholder"));

    painter.setPen(QColor(QStringLiteral("#a8bbcf")));
    QFont bodyFont = titleFont;
    bodyFont.setBold(false);
    bodyFont.setPointSize(qMax(9, bodyFont.pointSize() - 1));
    painter.setFont(bodyFont);

    QStringList lines{
        QStringLiteral("Backend: %1").arg(m_backendLabel),
        QStringLiteral("Output: %1 x %2").arg(m_outputSize.width()).arg(m_outputSize.height()),
        QStringLiteral("Frame: %1").arg(m_currentFrame),
        QStringLiteral("Playback: %1").arg(m_playing ? QStringLiteral("playing") : QStringLiteral("stopped")),
        QStringLiteral("Clips: %1").arg(m_clips.size()),
        QStringLiteral("Selected Clip: %1").arg(m_selectedClipId.isEmpty() ? QStringLiteral("-") : m_selectedClipId),
        QStringLiteral("View: %1").arg(m_viewMode == ViewMode::Audio ? QStringLiteral("audio") : QStringLiteral("video")),
        QStringLiteral("FaceDetections Overlay: %1").arg(m_facedetectionsOverlaySource),
    };
    if (m_showSpeakerTrackBoxes || m_showSpeakerTrackPoints || m_showRawDetections ||
        m_showCurrentSpeakerName || m_showCurrentSpeakerOrganization) {
        QStringList overlays;
        if (m_showSpeakerTrackPoints) overlays.push_back(QStringLiteral("points"));
        if (m_showSpeakerTrackBoxes) overlays.push_back(QStringLiteral("boxes"));
        if (m_showRawDetections) overlays.push_back(QStringLiteral("raw-detections"));
        if (m_showCurrentSpeakerName) overlays.push_back(QStringLiteral("speaker-name"));
        if (m_showCurrentSpeakerOrganization) overlays.push_back(QStringLiteral("speaker-organization"));
        lines.push_back(QStringLiteral("Preview Overlays: %1").arg(overlays.join(QStringLiteral(", "))));
    }
    if (!m_playbackStatusOverlayText.isEmpty()) {
        lines.push_back(QStringLiteral("Playback Status: %1").arg(m_playbackStatusOverlayText));
    }

    painter.drawText(panel.adjusted(18, 52, -18, -18),
                     Qt::AlignTop | Qt::AlignLeft,
                     lines.join(QLatin1Char('\n')));

    if (!m_playbackStatusOverlayText.isEmpty()) {
        QFont badgeFont = painter.font();
        badgeFont.setBold(true);
        badgeFont.setPointSize(qMax(11, badgeFont.pointSize() + 1));
        painter.setFont(badgeFont);
        const QFontMetrics metrics(badgeFont);
        const QRectF badgeRect(
            panel.center().x() - qMin<qreal>(panel.width() - 40.0, metrics.horizontalAdvance(m_playbackStatusOverlayText) + 44.0) * 0.5,
            panel.top() + 18.0,
            qMin<qreal>(panel.width() - 40.0, metrics.horizontalAdvance(m_playbackStatusOverlayText) + 44.0),
            38.0);
        painter.setPen(QPen(QColor(255, 209, 102, 235), 2.0));
        painter.setBrush(QColor(18, 20, 24, 224));
        painter.drawRoundedRect(badgeRect, 8.0, 8.0);
        painter.setPen(QColor(255, 241, 190, 255));
        painter.drawText(badgeRect.adjusted(14.0, 0.0, -14.0, 0.0),
                         Qt::AlignCenter,
                         metrics.elidedText(m_playbackStatusOverlayText, Qt::ElideRight, qMax(1, qRound(badgeRect.width() - 28.0))));
        if (m_playbackStatusOverlayProgress >= 0.0) {
            const QRectF trackRect = badgeRect.adjusted(14.0, badgeRect.height() - 9.0, -14.0, -4.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(255, 244, 204, 56));
            painter.drawRoundedRect(trackRect, 2.0, 2.0);
            QRectF fillRect = trackRect;
            fillRect.setWidth(qMax<qreal>(1.0, trackRect.width() * qBound<qreal>(0.0, m_playbackStatusOverlayProgress, 1.0)));
            painter.setBrush(QColor(255, 209, 102, 235));
            painter.drawRoundedRect(fillRect, 2.0, 2.0);
        }
    }
}

void NullPreviewSurface::requestRepaint()
{
    if (m_bulkUpdateDepth <= 0) {
        update();
    }
}
