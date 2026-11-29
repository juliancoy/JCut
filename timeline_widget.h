#pragma once

#include "timeline_track_layout_core.h"
#include "editor_effect_presets.h"
#include "editor_playback_types.h"
#include "editor_timeline_types.h"

#include <QContextMenuEvent>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainterPath>
#include <QPainter>
#include <QPalette>
#include <QPoint>
#include <QRect>
#include <QHash>
#include <QString>
#include <QSet>
#include <QUrl>
#include <QWidget>
#include <QWheelEvent>
#include <QUuid>
#include <QVector>

#include <functional>
#include <memory>
#include "export_range_core.h"
#include "timeline_layout.h"
#include "timeline_renderer.h"

class TimelineWidget final : public QWidget {
    Q_OBJECT
public:
    enum class ToolMode { Select, Razor };
    enum class TrackViewMode { ParentChild, Precedence };

    explicit TimelineWidget(QWidget* parent = nullptr);

    void setCurrentFrame(int64_t frame);
    int64_t currentFrame() const { return m_currentFrame; }
    int64_t totalFrames() const;

    void addClipFromFile(const QString& filePath, int64_t startFrame = -1);

    const QVector<TimelineClip>& clips() const { return m_clips; }
    const QVector<TimelineTrack>& tracks() const { return m_tracks; }

    TrackViewMode trackViewMode() const { return m_trackViewMode; }
    void setTrackViewMode(TrackViewMode mode);

    void setClips(const QVector<TimelineClip>& clips);
    void setDeferMaskSidecarReconciliation(bool defer);
    void reconcileMaskSidecarsNow();
    void setTracks(const QVector<TimelineTrack>& tracks);
    GeneratedClipPlacementResult replaceGeneratedClipsForSource(const QString& sourceClipId,
                                                                ClipRole generatedRole,
                                                                const QVector<TimelineClip>& generatedClips,
                                                                const QString& trackBaseName);

    QString selectedClipId() const;
    QSet<QString> selectedClipIds() const;
    const TimelineClip* selectedClip() const;
    void setSelectedClipId(const QString& clipId);
    int selectedTrackIndex() const { return m_selectedTrackIndex; }
    const TimelineTrack* selectedTrack() const;
    void setSelectedTrackIndex(int trackIndex);

    bool updateClipById(const QString& clipId, const std::function<void(TimelineClip&)>& updater);
    bool syncTranscriptSubtitleChildForSource(const QString& sourceClipId);
    bool updateTranscriptSubtitleTransformById(const QString& clipId,
                                               const std::function<void(TimelineClip&)>& updater);
    bool setClipZLevel(const QString& clipId, int zLevel, bool automatic);
    bool createOrReplaceMaskMatte(const QString& clipId, bool selectMatte = true);
    bool createOrReplaceMaskMatteForSidecar(const QString& clipId,
                                            const QString& sidecarDirectory,
                                            bool selectMatte = true);
    bool deleteSelectedClip();
    bool deleteClipById(const QString& clipId);
    bool copySelectedClips();
    bool cutSelectedClips();
    bool pasteClipsAtCurrentFrame();
    bool duplicateSelectedClips();
    bool selectAllClips();
    bool splitSelectedClipAtFrame(int64_t frame);
    bool splitClipAtFrame(const QString& clipId, int64_t frame);
    bool nudgeSelectedClip(int direction);

    void setToolMode(ToolMode mode);
    ToolMode toolMode() const { return m_toolMode; }
    bool updateTrackByIndex(int trackIndex, const std::function<void(TimelineTrack&)>& updater);
    bool updateTrackVisualMode(int trackIndex, TrackVisualMode mode);
    bool updateTrackAudioEnabled(int trackIndex, bool enabled);
    bool crossfadeTrack(int trackIndex, double seconds);
    bool moveTrackUp(int trackIndex);
    bool moveTrackDown(int trackIndex);
    bool moveTrack(int fromTrack, int toTrack);
    bool renameTrack(int trackIndex);
    bool deleteTrack(int trackIndex);
    void removeEmptyTracks();

    // Track state queries (for TrackSidebar)
    bool trackHasVisualClips(int trackIndex) const;
    bool trackHasAudioClips(int trackIndex) const;
    TrackVisualMode trackVisualMode(int trackIndex) const;
    bool trackAudioEnabled(int trackIndex) const;
    bool setTrackVisualMode(int trackIndex, TrackVisualMode mode);
    bool setTrackAudioEnabled(int trackIndex, bool enabled);

    // Track geometry queries (for TrackSidebar)
    int trackTop(int trackIndex) const;
    int trackHeight(int trackIndex) const;

    QVector<RenderSyncMarker> renderSyncMarkers() const { return m_renderSyncMarkers; }
    void setRenderSyncMarkers(const QVector<RenderSyncMarker>& markers);
    const RenderSyncMarker* renderSyncMarkerAtFrame(const QString& clipId, int64_t frame) const;
    bool setRenderSyncMarkerAtCurrentFrame(const QString& clipId, RenderSyncAction action, int count = 1);
    bool clearRenderSyncMarkerAtCurrentFrame(const QString& clipId);

    qreal timelineZoom() const { return m_pixelsPerFrame; }
    void setTimelineZoom(qreal pixelsPerFrame);
    void handleSidebarWheelSteps(int steps, Qt::KeyboardModifiers modifiers);
    void setAudioTabWaveformsVisible(bool visible);
    bool audioTabWaveformsVisible() const { return m_audioTabWaveformsVisible; }

    int verticalScrollOffset() const { return m_verticalScrollOffset; }
    void setVerticalScrollOffset(int offset);

    int64_t exportStartFrame() const { return m_exportRanges.isEmpty() ? 0 : m_exportRanges.constFirst().startFrame; }
    int64_t exportEndFrame() const { return m_exportRanges.isEmpty() ? 0 : m_exportRanges.constLast().endFrame; }
    const QVector<ExportRangeSegment>& exportRanges() const { return m_exportRanges; }
    void setExportRange(int64_t startFrame, int64_t endFrame);
    void setExportRanges(const QVector<ExportRangeSegment>& ranges);
    bool editExportRanges(jcut::export_range::Edit edit, int64_t frame);

    const QVector<TimelineRegion>& timelineRegions() const { return m_timelineRegions; }
    void setTimelineRegions(const QVector<TimelineRegion>& regions);

    std::function<void(int64_t)> seekRequested;
    std::function<void()> clipsChanged;
    std::function<void()> selectionChanged;
    std::function<void()> trackLayoutChanged;
    std::function<void()> gradingRequested;
    std::function<void()> renderSyncMarkersChanged;
    std::function<void(const QString&, const QString&)> transcribeRequested;
    std::function<void(const QString&)> deleteTranscriptRequested;
    std::function<void(const QString&)> createProxyRequested;
    std::function<void(const QString&)> continueProxyRequested;
    std::function<void(const QString&)> deleteProxyRequested;
    std::function<bool()> proxyPlaybackEnabled;
    std::function<void(bool)> proxyPlaybackEnabledChanged;
    std::function<void(const QString&)> generateFaceDetectionsRequested;
    std::function<void(const QString&)> deleteFaceDetectionsRequested;
    std::function<void(const QString&)> detectRequested;
    std::function<void(const QString&)> birefnetRequested;
    std::function<void(const QSet<QString>&)> syncRequested;
    std::function<void()> exportRangeChanged;
    std::function<void()> timelineRegionsChanged;
    std::function<void(const TimelineRegion&)> timelineRegionExportRequested;
    std::function<void()> toolModeChanged;
    std::function<void(const QString&)> scaleToFillRequested;

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void paintEvent(QPaintEvent*) override;

private:
    void applyTrackOrderAsZLevels();

    void reorderTracksForView();
    struct ClipSelectionState {
        QSet<QString> ids;
        QString primaryId;
    };

    enum class ClipDragMode {
        None,
        Move,
        TrimLeft,
        TrimRight,
    };

    enum class ExportRangeDragMode {
        None,
        Start,
        End,
    };

    enum class TimelineRegionDragMode {
        None,
        Start,
        End,
    };


    static constexpr int kDefaultTrackHeight = jcut::kEditorTrackDefaultHeight;
    static constexpr int kMinTrackHeight = jcut::kEditorTrackMinHeight;
    static constexpr int kMaxTrackHeight = jcut::kEditorTrackMaxHeight;
    static constexpr int kTrackResizeHandleHalfHeight = 4;
    static constexpr int kTimelineOuterMargin = 16;
    static constexpr int kTimelineTopBarHeight = 52;
    static constexpr int kTimelineRulerHeight = 28;
    static constexpr int kTimelineRegionLaneHeight = 30;
    static constexpr int kTimelineTrackGap = 12;
    static constexpr int kTimelineClipHeight = 32;
    static constexpr int kTimelineLabelWidth = 120;
    static constexpr int kTimelineLabelGap = 16;
    static constexpr int kTimelineTrackInnerPadding = 12;
    static constexpr int kTimelineClipVerticalPadding = 6;
    static constexpr int kTimelineTrackSpacing = 4;

    void sortClips();
    QSet<QString> ownershipClosure(const QSet<QString>& clipIds,
                                   bool includeAncestors) const;
    QString renderSyncOwnerClipId(const QString& clipId) const;
    void normalizeRenderSyncMarkerOwnership();
    void sortRenderSyncMarkers();
    int64_t snapThresholdFrames() const;
    int64_t nearestClipBoundaryFrame(const QString& excludedClipId, int64_t frame, bool* snapped = nullptr) const;
    int64_t snapMoveStartFrame(const TimelineClip& clip, int64_t proposedStartFrame, bool* snapped = nullptr,
                               int64_t* snappedBoundaryFrame = nullptr) const;
    int64_t snapTrimLeftFrame(const TimelineClip& clip, int64_t proposedStartFrame, bool* snapped = nullptr,
                              int64_t* snappedBoundaryFrame = nullptr) const;
    int64_t snapTrimRightFrame(const TimelineClip& clip, int64_t proposedEndFrame, bool* snapped = nullptr,
                               int64_t* snappedBoundaryFrame = nullptr) const;

    int clipIndexAt(const QPoint& pos) const;
    ClipDragMode clipDragModeAt(const TimelineClip& clip, const QPoint& pos) const;
    void updateHoverCursor(const QPoint& pos);
    void invalidateHoveredClipToolTipCache();
    int trackIndexAt(const QPoint& pos) const;
    int trackIndexAtY(int y, bool allowAppendTrack = false) const;
    int trackDropTargetAtY(int y, bool* insertsTrack) const;
    int trackDividerAt(const QPoint& pos) const;

    int64_t frameFromX(qreal x) const;
    int64_t sampleFromX(qreal x) const;
    int xFromFrame(int64_t frame) const;
    int widthForFrames(int64_t frames) const;
    QString timecodeForFrame(int64_t frame) const;

    int64_t mediaDurationFrames(const QFileInfo& info) const;
    bool hasFileUrls(const QMimeData* mimeData) const;
    qreal guessDurationSeconds(const QString& suffix) const;
    QColor colorForPath(const QString& path) const;
    TimelineClip buildClipFromFile(const QString& filePath, int64_t startFrame, int trackIndex) const;

    int trackCount() const;
    int nextTrackIndex() const;
    void normalizeTrackIndices();
    void ensureTrackCount(int count);
    void insertTrackAt(int trackIndex);
    QString defaultTrackName(int trackIndex) const;
    int totalTrackAreaHeight() const;
    int maxVerticalScrollOffset() const;
    void updateMinimumTimelineHeight();
    QString resolveSelectionPrimary(const QSet<QString>& selectedIds) const;
    void applyClipSelection(const QSet<QString>& selectedIds, const QString& primaryIdHint, bool notify = true);
    bool isClipSelected(const QString& clipId) const;
    void selectClipWithModifiers(const QString& clipId, Qt::KeyboardModifiers modifiers);

    QRect drawRect() const;
    QRect topBarRect() const;
    QRect rulerRect() const;
    QRect timelineRegionRect() const;
    QRect timelineRegionItemRect(const TimelineRegion& region) const;
    QRect trackRect() const;
    QRect trackSidebarRect() const;
    QRect timelineContentRect() const;
    QRect exportRangeRect() const;
    QRect exportHandleRect(int segmentIndex, bool startHandle) const;
    QRect exportHandleHitRect(int segmentIndex, bool startHandle) const;
    QRect exportSegmentRect(const ExportRangeSegment& segment) const;
    QRect trackLabelRect(int trackIndex) const;
    QRect trackNameRect(int trackIndex) const;
    QRect trackVisualToggleRect(int trackIndex) const;
    QRect trackAudioToggleRect(int trackIndex) const;
    QRect clipRectFor(const TimelineClip& clip) const;
    QRect renderSyncMarkerRect(const TimelineClip& clip, const RenderSyncMarker& marker) const;

    bool applyCrossfadeToTrack(int trackIndex, double seconds, bool moveClips = true);

    // Prevent images and audio from overlapping on the same track
    bool wouldClipConflictWithTrack(const TimelineClip& clip, int trackIndex, const QString& excludeClipId = QString()) const;
    bool isVisualMediaType(ClipMediaType type) const;
    bool isAudioMediaType(ClipMediaType type) const;

    void normalizeExportRange();
    void normalizeExportRanges();
    void normalizeTimelineRegions();
    int timelineRegionIndexAt(const QPoint& pos) const;
    int timelineRegionHandleAtPos(const QPoint& pos, bool* startHandleOut) const;
    bool editTimelineRegionDialog(int index, int64_t startFrame, int64_t endFrame);
    int exportSegmentIndexAtFrame(int64_t frame) const;
    int exportHandleAtPos(const QPoint& pos, bool* startHandleOut) const;
    const RenderSyncMarker* renderSyncMarkerAtPos(const QPoint& pos, int* clipIndexOut = nullptr) const;
    const QVector<RenderSyncMarker>* renderSyncMarkersForClipId(const QString& clipId) const;
    void rebuildRenderSyncMarkerIndex();
    void openRenderSyncMarkerMenu(const QPoint& globalPos, const QString& clipId);
    bool clipHasProxyAvailable(const TimelineClip& clip) const;
    bool handleWheelSteps(int steps,
                          Qt::KeyboardModifiers modifiers,
                          qreal cursorX,
                          bool overTrackLabels);

    std::unique_ptr<TimelineLayout> m_layout;
    std::unique_ptr<TimelineRenderer> m_renderer;

    friend class TimelineLayout;
    friend class TimelineRenderer;

    QVector<TimelineClip> m_clips;
    QVector<TimelineTrack> m_tracks;
    int64_t m_currentFrame = 0;
    QVector<ExportRangeSegment> m_exportRanges = {ExportRangeSegment{0, 300}};
    QVector<TimelineRegion> m_timelineRegions;
    int64_t m_timelineRegionInFrame = -1;
    int64_t m_dropFrame = -1;
    int m_draggedClipIndex = -1;
    ClipDragMode m_dragMode = ClipDragMode::None;
    int64_t m_dragOriginalStartFrame = 0;
    int64_t m_dragOriginalStartSample = 0;
    int64_t m_dragOriginalDurationFrames = 0;
    int64_t m_dragOriginalDurationSamples = 0;
    int64_t m_dragOriginalSourceInFrame = 0;
    int64_t m_dragOriginalSourceInSamples = 0;
    QVector<TimelineClip::TransformKeyframe> m_dragOriginalTransformKeyframes;
    QVector<TimelineClip::TitleKeyframe> m_dragOriginalTitleKeyframes;
    QVector<TimelineClip::BoolKeyframe> m_dragOriginalEffectEnabledKeyframes;
    int64_t m_dragOffsetFrames = 0;
    int64_t m_dragOffsetSamples = 0;
    QSet<QString> m_dragMoveClipIds;
    QHash<QString, int64_t> m_dragMoveOriginalStartFrames;
    QHash<QString, int64_t> m_dragMoveOriginalStartSamples;
    bool m_dragLockedTrackOnly = false;
    int m_draggedTrackIndex = -1;
    int m_trackDropIndex = -1;
    bool m_trackDropInGap = false;
    int m_resizingTrackIndex = -1;
    int m_resizeOriginY = 0;
    int m_resizeOriginHeight = 0;
    qreal m_pixelsPerFrame = 4.0;
    int64_t m_frameOffset = 0;
    int m_verticalScrollOffset = 0;
    int64_t m_snapIndicatorFrame = -1;
    ClipSelectionState m_clipSelection;
    QVector<TimelineClip> m_clipClipboard;
    QVector<RenderSyncMarker> m_renderSyncMarkerClipboard;
    int m_selectedTrackIndex = -1;
    QString m_hoveredClipId;
    QString m_hoveredClipToolTipCacheId;
    int64_t m_hoveredClipToolTipCacheFrame = -1;
    QString m_hoveredClipToolTipCacheText;
    QVector<RenderSyncMarker> m_renderSyncMarkers;
    QHash<QString, QVector<RenderSyncMarker>> m_renderSyncMarkersByClip;
    ExportRangeDragMode m_exportRangeDragMode = ExportRangeDragMode::None;
    int m_exportRangeDragSegmentIndex = -1;
    bool m_exportRangeMouseGrabbed = false;
    TimelineRegionDragMode m_timelineRegionDragMode = TimelineRegionDragMode::None;
    int m_timelineRegionDragIndex = -1;
    bool m_timelineRegionMouseGrabbed = false;
    ToolMode m_toolMode = ToolMode::Select;
    TrackViewMode m_trackViewMode = TrackViewMode::ParentChild;
    int64_t m_razorHoverFrame = -1;
    bool m_audioTabWaveformsVisible = false;
    bool m_deferMaskSidecarReconciliation = false;
};
