#pragma once

#include <QJsonDocument>
#include <QJsonArray>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QPixmap>
#include <QTableWidget>
#include <QPoint>
#include <QHash>
#include <QPoint>
#include <QSet>
#include <QStringList>
#include <functional>

#include "editor_action_result.h"
#include "editor_effect_presets.h"
#include "editor_playback_types.h"
#include "editor_timeline_types.h"
#include "speaker_section_export_item.h"
#include "speaker_section_selection_timing_service.h"
#include "table_tab_base.h"
#include "transcript_document_io.h"
#include "transcript_document_session.h"

class QLabel;
class QWidget;
class QListWidget;
class QPushButton;
class QLineEdit;
class QDoubleSpinBox;
class QSpinBox;
class QCheckBox;
class QComboBox;
class QPlainTextEdit;
class QTimer;
class QToolButton;
class SpeakersTable;
namespace editor {
class DecoderContext;
}

class SpeakersTab : public TableTabBase {
    Q_OBJECT

public:
    struct Widgets {
        QLabel* speakersInspectorClipLabel = nullptr;
        QLabel* speakersInspectorDetailsLabel = nullptr;
        QTableWidget* speakersTable = nullptr;
        QCheckBox* speakerHideUnidentifiedCheckBox = nullptr;
        QCheckBox* speakerShowContiguousSectionsCheckBox = nullptr;
        QCheckBox* speakerApplyTrackToAllMatchingSectionsCheckBox = nullptr;
        QSpinBox* speakerSectionMinimumWordsSpin = nullptr;
        QPushButton* speakerExportSelectedSectionsButton = nullptr;
        QPushButton* speakerExportLongSectionsButton = nullptr;
        QPushButton* speakerCreateTitleClipsButton = nullptr;
        QCheckBox* speakerOverlayCreateTitleClipsButton = nullptr;
        QComboBox* speakerOverlayFlyInStyleCombo = nullptr;
        QDoubleSpinBox* speakerOverlayFlyInDelaySpin = nullptr;
        QDoubleSpinBox* speakerOverlayFlyInDurationSpin = nullptr;
        QCheckBox* speakerOverlayShowAtSectionEndCheckBox = nullptr;
        QCheckBox* speakerOverlayRespectSpeechFilterTimingCheckBox = nullptr;
        QDoubleSpinBox* speakerOverlayCadenceSpin = nullptr;
        QDoubleSpinBox* speakerOverlayFlyInTimeSpin = nullptr;
        QDoubleSpinBox* speakerOverlayWrapRadiusSpin = nullptr;
        QDoubleSpinBox* speakerOverlayWrapDepthSpin = nullptr;
        QDoubleSpinBox* speakerOverlayWrapStartAngleSpin = nullptr;
        QDoubleSpinBox* speakerOverlayWrapEndAngleSpin = nullptr;
        QDoubleSpinBox* speakerOverlayWrapPitchSpin = nullptr;
        QDoubleSpinBox* speakerOverlayWrapRollSpin = nullptr;
        QDoubleSpinBox* speakerOverlayRotationXSpin = nullptr;
        QDoubleSpinBox* speakerOverlayRotationYSpin = nullptr;
        QDoubleSpinBox* speakerOverlayRotationZSpin = nullptr;
        QCheckBox* speakerOverlayTitle3DTransformCheckBox = nullptr;
        QDoubleSpinBox* speakerOverlayEndRotationXSpin = nullptr;
        QDoubleSpinBox* speakerOverlayEndRotationYSpin = nullptr;
        QDoubleSpinBox* speakerOverlayEndRotationZSpin = nullptr;
        QDoubleSpinBox* speakerOverlayDepthStartSpin = nullptr;
        QDoubleSpinBox* speakerOverlayDepthEndSpin = nullptr;
        QDoubleSpinBox* speakerOverlay3DScaleStartSpin = nullptr;
        QDoubleSpinBox* speakerOverlay3DScaleEndSpin = nullptr;
        QDoubleSpinBox* speakerOverlayWarpXStartSpin = nullptr;
        QDoubleSpinBox* speakerOverlayWarpXEndSpin = nullptr;
        QDoubleSpinBox* speakerOverlayWarpYStartSpin = nullptr;
        QDoubleSpinBox* speakerOverlayWarpYEndSpin = nullptr;
        QDoubleSpinBox* speakerOverlayWarpPerspectiveStartSpin = nullptr;
        QDoubleSpinBox* speakerOverlayWarpPerspectiveEndSpin = nullptr;
        QComboBox* speakerOverlayPerspectiveModeCombo = nullptr;
        QSpinBox* speakerOverlayTitleFontSizeSpin = nullptr;
        QCheckBox* speakerOverlayTitleAutoFitCheckBox = nullptr;
        QSpinBox* speakerOverlayTitleBoxWidthSpin = nullptr;
        QCheckBox* speakerOverlayTitleBackgroundCheckBox = nullptr;
        QComboBox* speakerOverlayTitleTextMaterialCombo = nullptr;
        QComboBox* speakerOverlayTitleBorderMaterialCombo = nullptr;
        QLineEdit* speakerOverlayTitleTextPatternPathEdit = nullptr;
        QLineEdit* speakerOverlayTitleBorderPatternPathEdit = nullptr;
        QDoubleSpinBox* speakerOverlayTitlePatternScaleSpin = nullptr;
        QCheckBox* speakerOverlayTitleExtrudeCheckBox = nullptr;
        QComboBox* speakerOverlayTitleExtrudeModeCombo = nullptr;
        QDoubleSpinBox* speakerOverlayTitleExtrudeDepthSpin = nullptr;
        QDoubleSpinBox* speakerOverlayTitleBevelScaleSpin = nullptr;
        QCheckBox* speakerShowCurrentSpeakerNameCheckBox = nullptr;
        QCheckBox* speakerShowCurrentSpeakerOrganizationCheckBox = nullptr;
        QTableWidget* speakerSectionsTable = nullptr;
        QWidget* selectedSpeakerPopup = nullptr;
        QLabel* selectedSpeakerIdLabel = nullptr;
        QLineEdit* selectedSpeakerNameEdit = nullptr;
        QLineEdit* selectedSpeakerOrganizationEdit = nullptr;
        QLineEdit* selectedSpeakerLogoPathEdit = nullptr;
        QLineEdit* selectedSpeakerPrimaryColorEdit = nullptr;
        QLineEdit* selectedSpeakerSecondaryColorEdit = nullptr;
        QLineEdit* selectedSpeakerAccentColorEdit = nullptr;
        QCheckBox* selectedSpeakerGradingEnabledCheckBox = nullptr;
        QDoubleSpinBox* selectedSpeakerBrightnessSpin = nullptr;
        QDoubleSpinBox* selectedSpeakerContrastSpin = nullptr;
        QDoubleSpinBox* selectedSpeakerSaturationSpin = nullptr;
        QListWidget* selectedSpeakerFaceDetectionsList = nullptr;
        QListWidget* speakerPlayheadFaceDetectionsList = nullptr;
        QCheckBox* speakerShowPlayheadFaceDetectionsCheckBox = nullptr;
        QPushButton* selectedSpeakerPreviousSentenceButton = nullptr;
        QPushButton* selectedSpeakerNextSentenceButton = nullptr;
        QPushButton* selectedSpeakerNextSectionButton = nullptr;
        QPushButton* selectedSpeakerRandomSentenceButton = nullptr;
        QLabel* speakerCurrentSentenceLabel = nullptr;
        QPushButton* speakerRunAutoTrackButton = nullptr;
        QPushButton* speakerViewFacestreamButton = nullptr;
        QPushButton* speakerFacestreamSettingsButton = nullptr;
        QPushButton* speakerRefreshTrackAvatarsButton = nullptr;
        QPushButton* speakerEnableTrackingButton = nullptr;
        QPushButton* speakerDisableTrackingButton = nullptr;
        QPushButton* speakerDeletePointstreamButton = nullptr;
        QPushButton* speakerGuideButton = nullptr;
        QPushButton* speakerPrecropFacesButton = nullptr;
        QPushButton* speakerAiFindNamesButton = nullptr;
        QPushButton* speakerAiFindOrganizationsButton = nullptr;
        QPushButton* speakerAiCleanAssignmentsButton = nullptr;
        QLabel* speakerTrackingStatusLabel = nullptr;
        QDoubleSpinBox* speakerFramingTargetXSpin = nullptr;
        QDoubleSpinBox* speakerFramingTargetYSpin = nullptr;
        QDoubleSpinBox* speakerFramingTargetBoxSpin = nullptr;
        QDoubleSpinBox* speakerSectionRotationSpin = nullptr;
        QCheckBox* speakerFramingZoomEnabledCheckBox = nullptr;
        QSpinBox* speakerFramingCenterSmoothingFramesSpin = nullptr;
        QSpinBox* speakerFramingZoomSmoothingFramesSpin = nullptr;
        QComboBox* speakerFramingSmoothingModeCombo = nullptr;
        QDoubleSpinBox* speakerFramingCenterSmoothingStrengthSpin = nullptr;
        QDoubleSpinBox* speakerFramingZoomSmoothingStrengthSpin = nullptr;
        QSpinBox* speakerFramingGapHoldFramesSpin = nullptr;
        QCheckBox* speakerApplyFramingToClipCheckBox = nullptr;
        QTableWidget* speakerFramingEnabledKeyframeTable = nullptr;
        QLabel* speakerClipFramingStatusLabel = nullptr;
        QLabel* speakerRefsChipLabel = nullptr;
        QLabel* speakerPointstreamChipLabel = nullptr;
        QPushButton* speakerTrackingChipButton = nullptr;
        QPushButton* speakerStabilizeChipButton = nullptr;
        QCheckBox* speakerShowFaceDetectionsBoxesCheckBox = nullptr;
        QTableWidget* speakerFaceDetectionsTable = nullptr;
        QPlainTextEdit* speakerFaceDetectionsDetailsEdit = nullptr;
        QCheckBox* speakerDetectionsAvailableCheckBox = nullptr;
        QCheckBox* speakerTracksAvailableCheckBox = nullptr;
        QTableWidget* speakerRawDetectionTable = nullptr;
        QPlainTextEdit* speakerRawDetectionDetailsEdit = nullptr;
    };

    struct Dependencies : public TableTabBase::Dependencies {
        std::function<QVector<RenderSyncMarker>()> getRenderSyncMarkers;
        std::function<QVector<TimelineClip>()> getTimelineClips;
        std::function<bool(const QString&, const std::function<void(TimelineClip&)>&)> updateClipById;
        std::function<GeneratedClipPlacementResult(const QString&, const QVector<TimelineClip>&)> replaceSpeakerTitleClips;
        std::function<bool(const QString&)> selectClipById;
        std::function<QSize()> getOutputSize;
        std::function<bool(QString*, QJsonDocument*)> getActiveTranscriptSnapshot;
        std::function<void()> refreshPreview;
        std::function<void(const QSet<int>&)> setPreviewAssignedFaceTrackIds;
        std::function<void(const QString&)> setPreviewMode;
        std::function<bool()> isPlaybackActive;
        std::function<bool(QString*)> ensureAiSession;
        std::function<void(const QStringList&)> exportSpeakersVideo;
        std::function<void(const QString&, int64_t, int64_t, const QString&, const QString&, int)> exportSpeakerSectionVideo;
        std::function<void(const QVector<SpeakerSectionExportItem>&, bool, int)> exportSpeakerSectionsVideo;
        std::function<void(bool)> setAudioBackgroundDecodeSuppressed;
    };

    explicit SpeakersTab(const Widgets& widgets, const Dependencies& deps, QObject* parent = nullptr);
    ~SpeakersTab() override = default;

    void wire();
    void refresh();
    void refreshSpeakerTitleControlState();
    void refreshForSubtab(const QString& subtabName);
    void flushDeferredPlaybackRefreshes();
    void syncIdentityToPlayhead(int64_t absolutePlaybackSample,
                                double sourceSeconds,
                                int64_t sourceFrame);
    void syncCurrentSpeakerSentenceToPlayhead(bool duringPlayback = false);
    bool generateFaceDetectionsForSelectedClip();
    bool deleteFaceDetectionsForSelectedClip(bool confirmDialog = true,
                                         QString* errorOut = nullptr);
    editor::ActionResult deleteFaceDetectionsForSelectedClipResult(bool confirmDialog = true,
                                                               bool interactive = true);
    bool handlePreviewPoint(const QString& clipId, qreal xNorm, qreal yNorm);
    bool handlePreviewBox(const QString& clipId, qreal xNorm, qreal yNorm, qreal boxSizeNorm);
    bool handlePreviewFaceDetectionsBox(const QString& clipId,
                                    int trackId,
                                    const QString& streamId,
                                    int64_t sourceFrame,
                                    qreal xNorm,
                                    qreal yNorm,
                                    qreal boxSizeNorm);
    bool handlePreviewFaceDetectionsBoxFocusClear(const QString& clipId,
                                    int trackId,
                                    const QString& streamId,
                                    int64_t sourceFrame,
                                    qreal xNorm,
                                    qreal yNorm,
                                    qreal boxSizeNorm);
    void showPreviewFaceDetectionsClickStatus(const QString& message);
    bool runAiFindSpeakerNames();
    bool runAiFindOrganizations();
    bool runAiCleanSpuriousAssignments();
    bool rebuildProcessedFaceDetectionsForSelectedClip(bool interactive = true);
    qint64 lastSpeakersTableRefreshDurationMs() const { return m_lastSpeakersTableRefreshDurationMs; }
    qint64 maxSpeakersTableRefreshDurationMs() const { return m_maxSpeakersTableRefreshDurationMs; }
    qint64 lastSpeakerSectionsTableRefreshDurationMs() const { return m_lastSpeakerSectionsTableRefreshDurationMs; }
    qint64 maxSpeakerSectionsTableRefreshDurationMs() const { return m_maxSpeakerSectionsTableRefreshDurationMs; }
    int lastSpeakerSectionsTableRowCount() const { return m_lastSpeakerSectionsTableRowCount; }
    QString lastSpeakerSectionsTableRefreshSkippedReason() const { return m_lastSpeakerSectionsTableRefreshSkippedReason; }
    qint64 speakerSectionsTableRefreshCacheHitCount() const { return m_speakerSectionsTableRefreshCacheHitCount; }
    qint64 lastFaceDetectionsPanelRefreshDurationMs() const { return m_lastFaceDetectionsPanelRefreshDurationMs; }
    qint64 maxFaceDetectionsPanelRefreshDurationMs() const { return m_maxFaceDetectionsPanelRefreshDurationMs; }
    qint64 lastPlayheadTrackCandidatesRefreshDurationMs() const { return m_lastPlayheadTrackCandidatesRefreshDurationMs; }
    qint64 maxPlayheadTrackCandidatesRefreshDurationMs() const { return m_maxPlayheadTrackCandidatesRefreshDurationMs; }
    int lastPlayheadTrackCandidateCount() const { return m_lastPlayheadTrackCandidateCount; }
    QString lastPlayheadTrackCandidatesBlockReason() const { return m_lastPlayheadTrackCandidatesBlockReason; }
    qint64 playheadTrackCandidatesBlockedCount() const { return m_playheadTrackCandidatesBlockedCount; }
    qint64 lastRawDetectionsPanelRefreshDurationMs() const { return m_lastRawDetectionsPanelRefreshDurationMs; }
    qint64 maxRawDetectionsPanelRefreshDurationMs() const { return m_maxRawDetectionsPanelRefreshDurationMs; }
    QJsonObject speakerSectionSelectionTimingProfile() const { return m_sectionSelectionTiming.profileSnapshot(); }
    QJsonObject faceDetectionsDebugSnapshot() const;
    QJsonObject trackAssignmentTimingProfile() const { return m_trackAssignmentTimingProfile; }

signals:
    void transcriptDocumentChanged();

private slots:
    void onSpeakersTableItemChanged(QTableWidgetItem* item);
    void onSpeakersTableItemClicked(QTableWidgetItem* item);
    void onSpeakersSelectionChanged();
    void onSpeakersTableContextMenuRequested(const QPoint& pos);
    void showSelectedSpeakerPopup(const QPoint& globalPos);
    void onSpeakerSectionsTableContextMenuRequested(const QPoint& pos);
    void onSpeakerExportLongSectionsClicked();
    void onSpeakerExportSelectedSectionsClicked();
    QVector<SpeakerSectionExportItem> speakerSectionExportItems(bool selectedOnly) const;
    void onSpeakerCreateTitleClipsClicked();
    void onSpeakerPreviousSentenceClicked();
    void onSpeakerNextSentenceClicked();
    void onSpeakerNextSectionClicked();
    void onSpeakerRandomSentenceClicked();
    void onSpeakerRunAutoTrackClicked();
    void onSpeakerViewFaceDetectionsClicked();
    void onSpeakerFaceDetectionsSettingsClicked();
    void onSpeakerRefreshTrackAvatarsClicked();
    void onSpeakerEnableTrackingClicked();
    void onSpeakerDisableTrackingClicked();
    void onSpeakerDeletePointstreamClicked();
    void onSpeakerTrackingChipClicked();
    void onSpeakerStabilizeChipClicked();
    void onSpeakerGuideClicked();
    void onSpeakerPrecropFacesClicked();
    void onSpeakerFramingTargetChanged();
    void onSpeakerFramingZoomEnabledChanged(bool checked);
    void onSpeakerApplyFramingToClipChanged(bool checked);
    void onSpeakerFramingEnabledTableSelectionChanged();
    void onSpeakerFramingEnabledTableItemChanged(QTableWidgetItem* item);
    void onSpeakerFramingEnabledTableContextMenu(const QPoint& pos);
    void onSpeakerFaceDetectionsTableContextMenuRequested(const QPoint& pos);
    void onSpeakerFindMatchingTracksClicked();

private:
    enum SpeakerSectionColumn {
        SpeakerSectionAvatarColumn = 0,
        SpeakerSectionIndexColumn = 1,
        SpeakerSectionSpeakerColumn = 2,
        SpeakerSectionRangeColumn = 3,
        SpeakerSectionTrackColumn = 4,
        SpeakerSectionRotationColumn = 5,
        SpeakerSectionWordsColumn = 6,
        SpeakerSectionTranscriptColumn = 7,
        SpeakerSectionColumnCount = 8
    };

    enum SpeakerSectionItemRole {
        SpeakerSectionSpeakerIdRole = Qt::UserRole,
        SpeakerSectionStartFrameRole,
        SpeakerSectionEndFrameRole,
        SpeakerSectionTrackIdsRole,
        SpeakerSectionTrackIdRole,
        SpeakerSectionStreamIdRole,
        SpeakerSectionRotationRole,
        SpeakerSectionRowTypeRole,
        SpeakerSectionKeyRole,
        SpeakerSectionOrdinalRole,
        SpeakerSectionKeyframeClipIdRole,
        SpeakerSectionKeyframeLocalFrameRole
    };

    bool updateLoadedTranscriptDocument(const std::function<bool(QJsonObject&)>& mutator,
                                        bool clearDerivedCaches = true);
    bool saveLoadedTranscriptDocument();
    bool saveLoadedTranscriptDocumentNow();
    bool flushLoadedTranscriptDocumentForRuntimeNow();
    void queueLoadedTranscriptDocumentSave();
    void startTranscriptLoadRequest(const QString& clipFilePath,
                                    const QString& transcriptPath,
                                    const QString& preferredSpeakerId);
    void showNoTranscriptState(const TimelineClip* clip, const QString& detail);
    void setTableMessage(QTableWidget* table, int columnCount, const QString& message);
    void applyLoadedTranscriptDocumentData(const TimelineClip& clip, const QString& preferredSpeakerId);
    void refreshTranscriptSpeakerViews(const QString& preferredSpeakerId = QString(),
                                       bool refreshTrackPanels = false);
    void requestRefreshFaceDetectionsPathsPanel();
    void refreshPlayheadTrackCandidatesList(const TimelineClip& clip, const QString& speakerId);
    void updatePlayheadTrackCandidatesVisibility();
    enum class SentenceNavAction {
        Previous,
        Next,
        NextSection,
        Random
    };

    void refreshFaceDetectionsPathsPanel();
    void refreshSpeakerSectionsTable(const QJsonObject& transcriptRoot);
    void syncSpeakerListMode();
    bool selectSpeakerRowById(const QString& speakerId);
    int speakerSectionRowAtFrame(const QString& speakerId, int64_t sourceFrame) const;
    QVector<int> speakerSectionRowsAtFrame(const QString& speakerId, int64_t sourceFrame) const;
    bool selectSpeakerSectionRowAtFrame(const QString& speakerId, int64_t sourceFrame);
    bool seekToSpeakerSectionRow(int row, int64_t* timelineFrameOut = nullptr);
    void focusSpeakerSectionTrackFromRow(int row);
    QSet<int> manualPreviewAssignedFaceTrackIdsForClip(const TimelineClip& clip) const;
    void refreshRawDetectionsPanel(const QJsonObject& continuityRoot);
    QPixmap faceStreamPreviewAvatar(const TimelineClip& clip,
                                    const QString& speakerId,
                                    const QJsonObject& keyframeObj,
                                    int size = 72) const;
    QPixmap faceStreamPreviewAvatarWithDecoder(const TimelineClip& clip,
                                               const QString& speakerId,
                                               const QJsonObject& keyframeObj,
                                               int size,
                                               editor::DecoderContext* decoderCtx,
                                               QHash<int64_t, QImage>* frameImageCache) const;
    QJsonObject representativeKeyframeForTrack(const TimelineClip& clip,
                                               const QJsonObject& streamObj) const;
    QPixmap continuityTrackAvatar(const TimelineClip& clip,
                                  const QString& speakerId,
                                  const QJsonObject& streamObj,
                                  int size,
                                  editor::DecoderContext* decoderCtx = nullptr,
                                  QHash<int64_t, QImage>* frameImageCache = nullptr) const;
    QPixmap speakerSectionTrackAvatarStrip(const TimelineClip& clip,
                                           const QString& speakerId,
                                           const QJsonObject& sectionAssignment,
                                           const QJsonArray& assignedTrackEntries,
                                           const QHash<int, QJsonObject>& streamByTrackId,
                                           int avatarSize,
                                           editor::DecoderContext* decoderCtx,
                                           QHash<int64_t, QImage>* frameImageCache,
                                           QStringList* trackLabels,
                                           int* firstTrackId) const;
    QVector<QPixmap> assignedFaceDetectionsPreviewPixmaps(const TimelineClip& clip,
                                                      const QString& speakerId) const;
    QString assignedFaceDetectionsPreviewTooltipHtml(const TimelineClip& clip,
                                                 const QString& speakerId) const;
    QJsonArray continuityStreamsForClip(const TimelineClip& clip) const;
    void clearFaceDetectionsDerivedCaches();
    QJsonObject trackMemoryEntryForClip(const QString& clipId, int trackId) const;
    void ensurePersistentTrackAvatarMemory(const TimelineClip& clip,
                                           const QJsonArray& streams,
                                           bool forceRefresh = false,
                                           const QSet<int>& onlyTrackIds = {},
                                           editor::DecoderContext* decoderCtx = nullptr,
                                           QHash<int64_t, QImage>* frameImageCache = nullptr);
    QJsonObject resolveFaceDetectionsAssignmentRow(const TimelineClip& clip,
                                               const QJsonArray& streams,
                                               const QJsonObject& row) const;
    struct TrackIdentityResolutionCache {
        QString signature;
        QHash<int, QString> identityByTrackId;
        QHash<QString, QVector<int>> trackIdsByIdentity;
    };
    const TrackIdentityResolutionCache& trackIdentityResolutionCacheForClip(
        const TimelineClip& clip,
        const QJsonArray& streams) const;
    QHash<int, QString> resolvedIdentityByTrackId(const TimelineClip& clip,
                                                  const QJsonArray& streams) const;
    QVector<int> resolvedAssignedTrackIdsForSpeaker(const TimelineClip& clip,
                                                    const QJsonArray& streams,
                                                    const QString& speakerId) const;
    QVector<int> playheadAssignedTrackIdsForSpeaker(const TimelineClip& clip,
                                                    const QJsonArray& streams,
                                                    const QString& speakerId) const;
    void showSpeakerAvatarHoverPreview(const QString& speakerId, const QPoint& globalPos);
    void hideSpeakerAvatarHoverPreview();
    QString speakerSectionKeyframePreviewTooltipHtml(const QString& clipId, int64_t localFrame) const;
    void showSpeakerSectionKeyframeHoverPreview(int row, const QPoint& globalPos);
    void hideSpeakerSectionKeyframeHoverPreview();
    bool selectedClipHasFaceDetectionsSidecars() const;
    bool clipSupportsTranscript(const TimelineClip& clip) const;
    bool activeCutMutable() const;
    QString originalTranscriptPathForClip(const QString& clipFilePath) const;
    QString selectedSpeakerId() const;
    QString speakerDisplayName(const QString& speakerId) const;
    QString speakerDisplayLabel(const QString& speakerId) const;
    QString activeSpeakerIdAtSourceFrame(int64_t sourceFrame) const;
    QString activeSpeakerIdNearSourceFrame(int64_t sourceFrame,
                                           int gapHoldFrames,
                                           int64_t* resolvedSourceFrameOut = nullptr) const;
    bool ensureAiActionReady(const QString& actionTitle) const;
    void updateSpeakerTrackingStatusLabel();
    void updateSpeakerTrackingStatusLabelFast();
    void updateSelectedSpeakerPanel();
    void updateSelectedSpeakerPanelFast();
    void scheduleSelectedSpeakerPanelRefresh(int delayMs = 80);
    QString currentSpeakerSentenceAtCurrentFrame(const QString& speakerId) const;
    int64_t currentSourceFrameForClip(const TimelineClip& clip) const;
    void refreshSpeakersTable(const QJsonObject& transcriptRoot,
                              const QString& preferredSpeakerId = QString());
    void refreshVisibleSpeakerSectionAssignments(const QString& speakerId,
                                                 int64_t onlyStartFrame = -1,
                                                 int64_t onlyEndFrame = -1);
    void openSpeakerSectionOptionsForRow(int row);
    int speakerSectionMinimumWords() const;
    void syncSpeakerSectionMinimumWordsControl(const TimelineClip& clip);
    QSet<int> previewAssignedFaceTrackIdsForSpeakerAtFrame(const TimelineClip& clip,
                                                           const QString& speakerId,
                                                           int64_t sourceFrame) const;
    void pushPreviewAssignedFaceTrackIdsForSpeakerAtFrame(const TimelineClip& clip,
                                                          const QString& speakerId,
                                                          int64_t sourceFrame);
    bool contiguousTranscriptSectionModeActive() const;
    QJsonObject contiguousSectionAssignmentForRow(int row) const;
    QJsonObject contiguousSectionAssignmentForSection(const QString& clipId,
                                                      const QString& speakerId,
                                                      int64_t startFrame,
                                                      int64_t endFrame) const;
    int contiguousSectionAssignedTrackId(const QString& clipId,
                                         const QString& speakerId,
                                         int64_t startFrame,
                                         int64_t endFrame) const;
    bool assignTrackToContiguousSection(const QString& clipId,
                                        const QString& speakerId,
                                        int64_t startFrame,
                                        int64_t endFrame,
                                        int trackId,
                                        const QString& streamId,
                                        int64_t sourceFrame,
                                        qreal xNorm,
                                        qreal yNorm,
                                        qreal boxSizeNorm,
                                        const QString& resolutionSource);
    bool assignTrackToContiguousSections(const QString& clipId,
                                         const QString& speakerId,
                                         const QVector<QPair<int64_t, int64_t>>& sections,
                                         int trackId,
                                         const QString& streamId,
                                         int64_t sourceFrame,
                                         qreal xNorm,
                                         qreal yNorm,
                                         qreal boxSizeNorm,
                                         const QString& resolutionSource);
    bool deassignTrackFromContiguousSection(const QString& clipId,
                                            int trackId,
                                            int row = -1);
    bool saveSpeakerSectionRotation(int row, qreal rotation);
    bool saveSpeakerSectionOptions(int row, const QJsonObject& options);
    bool saveSelectedSpeakerSectionRotationFromControls();
    qreal selectedSpeakerSectionRotation() const;
    void seekToSpeakerFirstWord(const QString& speakerId);
    bool seekToSpeakerSegmentRelative(const QString& speakerId, int direction);
    bool seekToSpeakerNextSection(const QString& speakerId);
    bool seekToSpeakerRandomSentence(const QString& speakerId);
    bool cycleFramingModeForSpeaker(const QString& speakerId);
    bool navigateSpeakerSentence(const QString& speakerId, SentenceNavAction action);
    QVector<int64_t> speakerSourceFrames(const QJsonObject& transcriptRoot,
                                         const QString& speakerId) const;
    int64_t firstSourceFrameForSpeaker(const QJsonObject& transcriptRoot, const QString& speakerId) const;
    QPixmap speakerAvatarForRow(const TimelineClip& clip,
                                const QJsonObject& transcriptRoot,
                                const QJsonObject& profile,
                                const QJsonArray& streams,
                                const QString& speakerId,
                                const QVector<int>& assignedTrackIds = {},
                                editor::DecoderContext* decoderCtx = nullptr,
                                QHash<int64_t, QImage>* frameImageCache = nullptr);
    QPixmap unsetSpeakerAvatar(int size) const;
    QPixmap placeholderSpeakerAvatar(const QString& speakerId) const;
    bool saveSpeakerProfileEdit(int tableRow, int column, const QString& valueText);
    bool saveSelectedSpeakerProfileField(const QString& fieldKey, const QString& valueText);
    bool saveSelectedSpeakerGrading();
    bool deassignTrackFromSpeaker(const QString& speakerId, int trackId);
    bool deassignSelectedSpeakerAssignedTracks();
    void showSelectedSpeakerAssignedTracksContextMenu(const QPoint& pos);
    void clearPlayheadTrackAssignmentAt(const QPoint& pos);
    bool assignTrackToSpeaker(const QString& speakerId,
                              int trackId,
                              const QString& streamId,
                              int64_t sourceFrame,
                              qreal xNorm,
                              qreal yNorm,
                              qreal boxSizeNorm,
                              const QString& resolutionSource,
                              bool evictExistingForSpeaker = false);
    bool assignTrackAnchorsToSpeakerBatch(const QString& speakerId,
                                          const QJsonArray& trackAnchors,
                                          const QString& resolutionSource,
                                          const QString& auditAction);
    bool findMatchingTracksFromSeedTrack(int seedTrackId);
    bool openPlayheadTrackPickerForSpeaker(const QString& speakerId);
    QJsonObject makeTrackAssignmentAnchor(int trackId,
                                          const QString& streamId,
                                          int64_t sourceFrame,
                                          qreal xNorm,
                                          qreal yNorm,
                                          qreal boxSizeNorm) const;
    bool persistTrackAssignments(
        const QString& clipId,
        const QString& speakerId,
        const QJsonArray& trackAnchors,
        const QString& resolutionSource,
        const QString& auditAction,
        const QString& runIdPrefix,
        const std::function<bool(const QJsonObject&, const QJsonObject&)>& faceRefMatches,
        bool evictExistingForSpeaker = false);
    void openTrackPickerForSpeaker(const QString& speakerId);
    bool deleteSpeakerAutoTrackPointstream(const QString& speakerId);
    bool setSpeakerTrackingEnabled(const QString& speakerId, bool enabled);
    bool setSpeakerSkipped(const QString& speakerId, bool skipped);
    bool setSpeakerSectionSkipped(const QString& speakerId,
                                  int64_t startTimelineFrame,
                                  int64_t endTimelineFrame,
                                  bool skipped);
    bool saveClipSpeakerFramingTargetsFromControls();
    bool saveClipSpeakerFramingEnabledFromControls();
    void scheduleSpeakerTitleRegeneration();
    bool applyPreviewFaceBoxSpeakerFramingTrackSelection(const QString& clipId,
                                                        int trackId,
                                                        const QString& streamId,
                                                        qreal xNorm,
                                                        qreal yNorm,
                                                        qreal boxSizeNorm);
    void populateSpeakerFramingEnabledKeyframeTable(const TimelineClip& clip);
    void syncSpeakerFramingEnabledTableToPlayhead();
    bool upsertSpeakerFramingEnabledKeyframeAtPlayhead(bool enabled);
    bool removeSelectedSpeakerFramingEnabledKeyframes();
    void updateSpeakerFramingTargetControls();

    Widgets m_widgets;
    Dependencies m_speakerDeps;
    TranscriptDocumentSession m_transcriptSession{QStringLiteral("speakers")};
    mutable QHash<QString, QPixmap> m_avatarCache;
    mutable QHash<QString, QPixmap> m_playheadTrackAvatarCache;
    mutable QHash<QString, QJsonArray> m_continuityStreamsCache;
    mutable QHash<QString, TrackIdentityResolutionCache> m_trackIdentityResolutionCache;
    QString m_lastSelectedSpeakerIdHint;
    bool m_updatingSpeakerFramingTargetControls = false;
    bool m_updatingSpeakerFramingEnabledTable = false;
    QSet<int64_t> m_selectedSpeakerFramingEnabledFrames;
    int64_t m_selectedSpeakerFramingEnabledFrame = -1;
    QString m_lastSelectionSeekSpeakerId;
    QString m_lastSelectionSeekClipId;
    bool m_skipNextPlayheadTrackCandidateRefresh = false;
    bool m_refreshingFaceDetectionsPathsPanel = false;
    bool m_faceDetectionsGenerationInProgress = false;
    bool m_faceStreamPanelRefreshQueued = false;
    bool m_assignmentHistorySnapshotQueued = false;
    bool m_selectedSpeakerPanelRefreshQueued = false;
    bool m_speakerTitleRegenerationQueued = false;
    QTimer* m_faceStreamPanelRefreshTimer = nullptr;
    QTimer* m_selectedSpeakerPanelRefreshTimer = nullptr;
    QTimer* m_speakerTitleRegenerationTimer = nullptr;
    QString m_speakersTableRefreshSignature;
    bool m_faceStreamPanelRefreshDeferredForPlayback = false;
    QString m_lastPlayheadSyncedSpeakerId;
    int64_t m_lastPlayheadSyncedSourceFrame = -1;
    QString m_faceStreamPanelRefreshSignature;
    QJsonArray m_faceStreamPanelRows;
    QString m_speakerSectionsTableRefreshSignature;
    qint64 m_transcriptDocumentRevision = 0;
    QElapsedTimer m_playbackSpeakerPanelThrottle;
    int64_t m_lastPlaybackSpeakerPanelSourceFrame = -1;
    QString m_lastPlaybackSpeakerPanelSpeakerId;
    mutable QHash<QString, QString> m_avatarHoverTooltipHtmlCache;
    QSet<QString> m_expandedSpeakerSectionKeys;
    qint64 m_lastSpeakersTableRefreshDurationMs = 0;
    qint64 m_maxSpeakersTableRefreshDurationMs = 0;
    qint64 m_lastSpeakerSectionsTableRefreshDurationMs = 0;
    qint64 m_maxSpeakerSectionsTableRefreshDurationMs = 0;
    int m_lastSpeakerSectionsTableRowCount = 0;
    QString m_lastSpeakerSectionsTableRefreshSkippedReason;
    qint64 m_speakerSectionsTableRefreshCacheHitCount = 0;
    qint64 m_lastFaceDetectionsPanelRefreshDurationMs = 0;
    qint64 m_maxFaceDetectionsPanelRefreshDurationMs = 0;
    qint64 m_lastPlayheadTrackCandidatesRefreshDurationMs = 0;
    qint64 m_maxPlayheadTrackCandidatesRefreshDurationMs = 0;
    qint64 m_lastRawDetectionsPanelRefreshDurationMs = 0;
    qint64 m_maxRawDetectionsPanelRefreshDurationMs = 0;
    QJsonObject m_lastFaceDetectionsDebugSnapshot;
    QJsonObject m_trackAssignmentTimingProfile;
    SpeakerSectionSelectionTimingService m_sectionSelectionTiming;
    int m_lastPlayheadTrackCandidateCount = 0;
    QString m_lastPlayheadTrackCandidatesBlockReason;
    qint64 m_playheadTrackCandidatesBlockedCount = 0;
    QFutureWatcher<TranscriptDocumentLoadResult> m_transcriptLoadWatcher;
    QString m_pendingPreferredSpeakerId;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
};
