#pragma once

#include "editor_shared_media_types.h"
#include "editor_timeline_types.h"

#include <QHash>
#include <QStringList>
#include <QVector>

class ClipParentChildIndex {
public:
    void rebuild(const QVector<TimelineClip>& clips, quint64 timelineRevision);
    bool hasVisibleChild(const TimelineClip& parent,
                         const QVector<TimelineClip>& clips,
                         const QVector<TimelineTrack>& tracks) const;
    quint64 timelineRevision() const { return m_timelineRevision; }

private:
    QHash<QString, QVector<int>> m_childIndicesByParentId;
    quint64 m_timelineRevision = 0;
};

struct ClipSelectionContext {
    const TimelineClip* selected = nullptr;
    const TimelineClip* parent = nullptr;

    const TimelineClip* owner() const { return parent ? parent : selected; }
};

QString clipMediaTypeToString(ClipMediaType type);
ClipMediaType clipMediaTypeFromString(const QString& value);
QString clipMediaTypeLabel(ClipMediaType type);
QString mediaSourceKindToString(MediaSourceKind kind);
MediaSourceKind mediaSourceKindFromString(const QString& value);
QString mediaSourceKindLabel(MediaSourceKind kind);
QString trackVisualModeToString(TrackVisualMode mode);
TrackVisualMode trackVisualModeFromString(const QString& value);
QString trackVisualModeLabel(TrackVisualMode mode);

bool clipHasVisuals(const TimelineClip& clip);
bool clipIsAudioOnly(const TimelineClip& clip);
bool clipHasCorrections(const TimelineClip& clip);
bool correctionPolygonActiveAtTimelineFrame(const TimelineClip& clip,
                                            const TimelineClip::CorrectionPolygon& polygon,
                                            int64_t timelineFrame);
bool correctionPolygonActiveAtTimelinePosition(const TimelineClip& clip,
                                               const TimelineClip::CorrectionPolygon& polygon,
                                               qreal timelineFramePosition);
bool clipVisualPlaybackEnabled(const TimelineClip& clip);
TrackVisualMode trackVisualModeForClip(const TimelineClip& clip, const QVector<TimelineTrack>& tracks);
bool clipVisualPlaybackEnabled(const TimelineClip& clip, const QVector<TimelineTrack>& tracks);
bool clipProvidesMediaForVisibleMaskMatte(const TimelineClip& source,
                                          const QVector<TimelineClip>& clips,
                                          const QVector<TimelineTrack>& tracks);
bool clipIsChildOf(const TimelineClip& child, const TimelineClip& parent);
bool clipHasTranscriptSubtitleChild(const TimelineClip& parent,
                                    const QVector<TimelineClip>& clips);
const TimelineClip* clipParent(const TimelineClip& child,
                               const QVector<TimelineClip>& clips);
ClipSelectionContext clipSelectionContext(const TimelineClip* selected,
                                          const QVector<TimelineClip>& clips);
bool clipChildPlaybackEnabled(const TimelineClip& child,
                                     const QVector<TimelineTrack>& tracks);
bool clipHasVisibleChild(const TimelineClip& parent,
                                const QVector<TimelineClip>& clips,
                                const QVector<TimelineTrack>& tracks);
bool clipContributesVisualMedia(const TimelineClip& clip,
                                const QVector<TimelineClip>& clips,
                                const QVector<TimelineTrack>& tracks,
                                const ClipParentChildIndex* relationships = nullptr);
bool clipAudioPlaybackEnabled(const TimelineClip& clip);
bool clipBypassesRubberBand(const TimelineClip& clip);
QVector<TimelineClip> audibleTimelineClips(const QVector<TimelineClip>& clips,
                                           const QVector<TimelineTrack>& tracks);
bool clipHasAlpha(const TimelineClip& clip);
int effectiveClipZLevel(const TimelineClip& clip);
int automaticSpeakerTitleForegroundZLevel(
    const QVector<TimelineClip>& clips,
    const QString& sourceClipId);
bool clipCompositingOrderLess(const TimelineClip& left, const TimelineClip& right);
QVector<TimelineClip> clipsInCompositingOrder(const QVector<TimelineClip>& clips);

MediaProbeResult probeMediaFile(const QString& filePath, qreal fallbackSeconds = 4.0);
qreal effectiveFpsForClip(const TimelineClip& clip);
QString playbackProxyPathForClip(const TimelineClip& clip);
QString playbackMediaPathForClip(const TimelineClip& clip);
void refreshClipAudioSource(TimelineClip& clip);
QString playbackAudioPathForClip(const TimelineClip& clip);
bool playbackUsesAlternateAudioSource(const TimelineClip& clip);
QString interactivePreviewMediaPathForClip(const TimelineClip& clip);
// True when this host has the Linux GPU interop (CUDA or VAAPI render node)
// that the end-to-end zero-copy decode contract requires. Callers that
// assert --require-zero-copy must consult this; on other hosts the explicit
// CPU-upload compatibility opt-in is the honest mode.
bool zeroCopyInteropEnvironmentDetected();
bool isVariableFrameRate(const QString& path);
bool isImageSequencePath(const QString& path);
QStringList imageSequenceFramePaths(const QString& path);
QString imageSequenceDisplayLabel(const QString& path);
