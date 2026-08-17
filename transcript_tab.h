#pragma once

#include <QObject>
#include <QTableWidget>
#include <QLabel>
#include <QLineEdit>
#include <QCheckBox>
#include <QColor>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QFontComboBox>
#include <QJsonDocument>
#include <QJsonObject>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QTimer>
#include <QComboBox>
#include <QLineEdit>
#include <QPushButton>
#include <functional>
#include <nlohmann/json_fwd.hpp>

#include "editor_shared.h"
#include "transcript_document_core.h"
#include "transcript_document_io.h"
#include "transcript_document_session.h"
#include "transcript_engine.h"

class TranscriptTab : public QObject
{
    Q_OBJECT

public:
    struct Widgets
    {
        QLineEdit* transcriptInspectorClipLabel = nullptr;
        QLabel* transcriptInspectorDetailsLabel = nullptr;
        QTableWidget* transcriptTable = nullptr;
        QCheckBox* transcriptOverlayEnabledCheckBox = nullptr;
        QComboBox* transcriptPlacementModeCombo = nullptr;
        QCheckBox* transcriptBackgroundVisibleCheckBox = nullptr;
        QSpinBox* transcriptBackgroundOpacitySpin = nullptr;
        QSpinBox* transcriptBackgroundCornerRadiusSpin = nullptr;
        QSpinBox* transcriptTextOpacitySpin = nullptr;
        QSpinBox* transcriptBackgroundPaddingSpin = nullptr;
        QCheckBox* transcriptBackgroundFrameCheckBox = nullptr;
        QPushButton* transcriptBackgroundFrameColorButton = nullptr;
        QSpinBox* transcriptBackgroundFrameOpacitySpin = nullptr;
        QSpinBox* transcriptBackgroundFrameWidthSpin = nullptr;
        QSpinBox* transcriptBackgroundFrameGapSpin = nullptr;
        QPushButton* transcriptTextColorButton = nullptr;
        QPushButton* transcriptBackgroundColorButton = nullptr;
        QPushButton* transcriptHighlightColorButton = nullptr;
        QCheckBox* transcriptShadowEnabledCheckBox = nullptr;
        QPushButton* transcriptShadowColorButton = nullptr;
        QSpinBox* transcriptShadowOpacitySpin = nullptr;
        QSpinBox* transcriptShadowOffsetXSpin = nullptr;
        QSpinBox* transcriptShadowOffsetYSpin = nullptr;
        QCheckBox* transcriptOutlineEnabledCheckBox = nullptr;
        QPushButton* transcriptOutlineColorButton = nullptr;
        QSpinBox* transcriptOutlineWidthSpin = nullptr;
        QSpinBox* transcriptOutlineOpacitySpin = nullptr;
        QComboBox* transcriptTextExtrudeModeCombo = nullptr;
        QDoubleSpinBox* transcriptTextExtrudeDepthSpin = nullptr;
        QDoubleSpinBox* transcriptTextExtrudeBevelSpin = nullptr;
        QComboBox* transcriptSubtitleEffectPresetCombo = nullptr;
        QSpinBox* transcriptSubtitleEffectRowsSpin = nullptr;
        QDoubleSpinBox* transcriptSubtitleEffectSpeedSpin = nullptr;
        QDoubleSpinBox* transcriptSubtitleEffectScaleSpin = nullptr;
        QCheckBox* transcriptShowSpeakerTitleCheckBox = nullptr;
        QCheckBox* transcriptHighlightCurrentWordCheckBox = nullptr;
        QSpinBox* transcriptMaxLinesSpin = nullptr;
        QSpinBox* transcriptMaxCharsSpin = nullptr;
        QCheckBox* transcriptAutoScrollCheckBox = nullptr;
        QCheckBox* transcriptFollowCurrentWordCheckBox = nullptr;
        QDoubleSpinBox* transcriptOverlayXSpin = nullptr;
        QDoubleSpinBox* transcriptOverlayYSpin = nullptr;
        QPushButton* transcriptCenterHorizontalButton = nullptr;
        QPushButton* transcriptCenterVerticalButton = nullptr;
        QSpinBox* transcriptOverlayWidthSpin = nullptr;
        QSpinBox* transcriptOverlayHeightSpin = nullptr;
        QFontComboBox* transcriptFontFamilyCombo = nullptr;
        QSpinBox* transcriptFontSizeSpin = nullptr;
        QCheckBox* transcriptBoldCheckBox = nullptr;
        QCheckBox* transcriptItalicCheckBox = nullptr;
        QSpinBox* transcriptPrependMsSpin = nullptr;
        QSpinBox* transcriptPostpendMsSpin = nullptr;
        QSpinBox* transcriptOffsetMsSpin = nullptr;
        QCheckBox* speechFilterEnabledCheckBox = nullptr;
        QComboBox* speechFilterFadeModeCombo = nullptr;
        QSpinBox* speechFilterFadeSamplesSpin = nullptr;
        QCheckBox* transcriptUnifiedEditModeCheckBox = nullptr;
        QLineEdit* transcriptSearchFilterLineEdit = nullptr;
        QComboBox* transcriptSpeakerFilterCombo = nullptr;
        QComboBox* transcriptScriptVersionCombo = nullptr;
        QPushButton* transcriptNewVersionButton = nullptr;
        QPushButton* transcriptDeleteVersionButton = nullptr;
        QPushButton* transcriptExportTextButton = nullptr;
        QCheckBox* transcriptShowExcludedLinesCheckBox = nullptr;
    };

    struct Dependencies
    {
        std::function<const TimelineClip*()> getSelectedClip;
        std::function<bool(const QString&, const std::function<void(TimelineClip&)>&)> updateClipById;
        std::function<void()> scheduleSaveState;
        std::function<void()> pushHistorySnapshot;
        std::function<void()> refreshInspector;
        std::function<void()> setPreviewTimelineClips;
        std::function<QVector<ExportRangeSegment>()> effectivePlaybackRanges;
        std::function<void(int64_t)> seekToTimelineFrame;
        std::function<bool()> playbackActive;
        std::function<QString()> outputFormat;
        std::function<qreal()> exportPlaybackSpeed;
        std::function<void(const QString&)> syncTranscriptSubtitleChild;
    };

    explicit TranscriptTab(const Widgets& widgets, const Dependencies& deps, QObject* parent = nullptr);
    ~TranscriptTab() override = default;

    void wire();
    void refresh();
    void syncSpeechFilterControlsFromWidgets();
    void applyOverlayFromInspector(bool pushHistory = false);
    void syncTableToPlayhead(int64_t absolutePlaybackSample,
                             double sourceSeconds,
                             int64_t sourceFrame = -1);
    void applyTableEdit(QTableWidgetItem* item);
    void deleteSelectedRows();
    void setSelectedRowsSkipped(bool skipped);
    int transcriptPrependMs() const { return m_widgets.transcriptPrependMsSpin ? qMax(0, m_widgets.transcriptPrependMsSpin->value()) : 150; }
    int transcriptPostpendMs() const { return m_widgets.transcriptPostpendMsSpin ? qMax(0, m_widgets.transcriptPostpendMsSpin->value()) : 70; }
    int transcriptOffsetMs() const { return m_widgets.transcriptOffsetMsSpin ? m_widgets.transcriptOffsetMsSpin->value() : 0; }
    int speechFilterFadeSamples() const { return m_speechFilterFadeSamples; }
    bool speechFilterEnabled() const { return m_speechFilterEnabled; }
    void setManualSelectionHoldMs(int valueMs);
    int manualSelectionHoldMs() const { return m_manualSelectionHoldMs; }
    QJsonObject debugSnapshot() const;
    bool activeTranscriptDocumentSnapshot(QString* clipFilePathOut,
                                          QString* transcriptPathOut,
                                          QJsonDocument* documentOut) const;
    void restoreTranscriptDocumentSnapshot(const QString& clipFilePath,
                                           const QString& transcriptPath,
                                           const QJsonDocument& document);

signals:
    void transcriptDocumentChanged();
    void activeTranscriptSnapshotChanged();
    void speechFilterParametersChanged();

private slots:
    void onTranscriptItemClicked(QTableWidgetItem* item);
    void onTranscriptItemDoubleClicked(QTableWidgetItem* item);
    void onTranscriptCustomContextMenu(const QPoint& pos);
    void onTranscriptHeaderContextMenu(const QPoint& pos);
    void onTranscriptSelectionChanged();
    void onFollowCurrentWordToggled(bool checked);
    void onOverlaySettingChanged();
    void onOverlayEditingFinished();
    void onOverlayColorButtonClicked();
    void onCenterHorizontalClicked();
    void onCenterVerticalClicked();
    void onPrependMsChanged(int value);
    void onPostpendMsChanged(int value);
    void onOffsetMsChanged(int value);
    void onSpeechFilterEnabledToggled(bool enabled);
    void onSpeechFilterFadeModeChanged(int index);
    void onSpeechFilterFadeSamplesChanged(int value);
    void onTranscriptScriptVersionChanged(int index);
    void onTranscriptScriptVersionContextMenu(const QPoint& pos);
    void onTranscriptCutLabelEdited();
    void onTranscriptCreateVersion();
    void onTranscriptDeleteVersion();
    void onTranscriptExportText();
    void onTranscriptSearchReturnPressed();

private:
    bool updateLoadedTranscriptDocument(const std::function<bool(QJsonObject&)>& mutator);
    bool applyTranscriptDocumentMutation(
        const std::function<bool(
            nlohmann::json*, std::string*)>& mutator);
    bool saveLoadedTranscriptDocument();
    void queueLoadedTranscriptDocumentSave();
    void startTranscriptLoadRequest(const QString& clipFilePath, const QString& transcriptPath);
    void applyLoadedTranscriptDocumentData(const TimelineClip& clip, const QString& originalPath);
    void requestRefresh(int delayMs = 35);
    void setTranscriptPlacementMode(bool manual);
    void setOverlayColorButtonSwatch(QPushButton* button, const QColor& color) const;
    QColor overlayColorForButton(const QPushButton* button, const TimelineClip& clip) const;
    void setOverlayColorForButton(const QPushButton* button, const QColor& color, TimelineClip& clip) const;
    struct TranscriptRow
    {
        enum EditFlag
        {
            EditNone = 0,
            EditTiming = 1 << 0,
            EditText = 1 << 1,
            EditSkip = 1 << 2,
            EditInserted = 1 << 3
        };

        int64_t startFrame = 0;
        int64_t endFrame = 0;
        int64_t renderStartFrame = 0;
        int64_t renderEndFrame = 0;
        QString speaker;
        QString text;
        bool isGap = false;
        bool isOutsideActiveCut = false;
        bool isSkipped = false;
        int editFlags = EditNone;
        int segmentIndex = -1;
        int wordIndex = -1;
        int wordId = -1;
        int originalSegmentIndex = -1;
        int originalWordIndex = -1;
        int renderOrder = -1;
    };
    struct FollowRange
    {
        int64_t startFrame = 0;
        int64_t endFrame = 0;
        int row = -1;
    };
    struct ExcludedRange
    {
        int64_t startFrame = 0;
        int64_t endFrame = 0;
    };
    struct WordEditNeighborInfo
    {
        bool hasPreviousWord = false;
        double previousWordEndSeconds = 0.0;
        int previousWordId = -1;
        bool hasNextWord = false;
        double nextWordStartSeconds = 0.0;
        int nextWordId = -1;
        int renderOrder = -1;
        QString speaker;
    };
    struct TranscriptDocumentWord
    {
        QJsonObject metadata;
        int wordId = -1;
        QString text;
        double startSeconds = 0.0;
        double endSeconds = 0.0;
        QString speaker;
        bool skipped = false;
        QStringList editTags;
        int renderOrder = -1;
        int originalSegmentIndex = -1;
        int originalWordIndex = -1;
    };
    struct TranscriptDocumentSegment
    {
        QJsonObject metadata;
        QVector<TranscriptDocumentWord> words;
    };
    struct TranscriptWordAddress
    {
        int segmentIndex = -1;
        int wordIndex = -1;
    };
    struct TranscriptRowsBuildResult
    {
        qint64 requestId = 0;
        QVector<TranscriptRow> rows;
    };
    void rebuildWordEditIndex(const QVector<TranscriptRow>& rows);
    bool rebuildInMemoryTranscriptDocument(const QJsonDocument& document);
    QJsonDocument serializeInMemoryTranscriptDocument() const;
    TranscriptDocumentWord* transcriptWordAt(int segmentIndex, int wordIndex);
    const TranscriptDocumentWord* transcriptWordAt(int segmentIndex, int wordIndex) const;
    TranscriptDocumentWord* transcriptWordById(int wordId);
    const TranscriptDocumentWord* transcriptWordById(int wordId) const;
    int transcriptWordCount() const;
    void normalizeTranscriptRenderOrder();
    void rehydrateLoadedTranscriptDocumentFromMemory();
    void rebuildTranscriptWordAddressIndex();

    void updateOverlayWidgetsFromClip(const TimelineClip& clip);
    void loadTranscriptFile(const TimelineClip& clip);
    void populateTable(const QVector<TranscriptRow>& rows);
    void insertWordAtRow(int row, bool above);
    void expandSelectedRow(int row);
    bool restoreWordToOriginalState(int wordId);
    void applyTranscriptRowState(QTableWidgetItem* startItem,
                                 QTableWidgetItem* endItem,
                                 QTableWidgetItem* speakerItem,
                                 QTableWidgetItem* textItem,
                                 QTableWidgetItem* editsItem,
                                 const TranscriptRow& entry) const;
    void refreshSpeakerFilter(const QVector<TranscriptRow>& rows);
    QString activeSpeakerFilter() const;
    QString activeTranscriptSearchFilter() const;
    QVector<TranscriptRow> filteredRowsForSpeaker(const QVector<TranscriptRow>& rows) const;
    int bestFuzzyTranscriptSearchWordId(const QString& query) const;
    bool transcriptSearchMatchesText(const QString& query, const QString& text) const;
    bool selectVisibleTranscriptWord(int wordId);
    QStringList editLabelsForFlags(int flags) const;
    bool unifiedEditColorsEnabled() const;
    void refreshScriptVersionSelector(const QString& clipFilePath, const QString& selectedPath);
    QStringList scriptVersionPathsForClip(const QString& clipFilePath) const;
    QString scriptVersionLabelForPath(const QString& path, const QString& clipFilePath) const;
    QString defaultEditablePathForClip(const QString& clipFilePath) const;
    QString originalTranscriptPathForClip(const QString& clipFilePath) const;
    QString nextScriptVersionPathForClip(const QString& clipFilePath) const;
    bool activeCutMutable() const;
    bool showOutsideCutLinesEnabled() const;
    QString originalWordKey(const TranscriptRow& row) const;
    quint64 transcriptWordKey(int segmentIndex, int wordIndex) const;
    QString speakerDisplayLabel(const QString& speakerId) const;
    void persistRenderOrderFromTable();
    void startTranscriptRowsBuildRequest(const QString& originalPath);
    void applyTranscriptRowsBuildResult(const TranscriptRowsBuildResult& result);
    void rebuildFollowRanges(const QVector<TranscriptRow>& rows);
    void configureTranscriptTableView();
    void onTranscriptRowClicked(int row);
    void scheduleSeekToTranscriptRow(int row);
    void alignSelectionForContextMenuRow(int row);
    std::vector<jcut::TranscriptWordRef> selectedMutableTranscriptWordReferences() const;
    bool setTranscriptWordReferencesSkipped(
        const std::vector<jcut::TranscriptWordRef>& references,
        bool skipped);
    bool deleteTranscriptWordReferences(
        const std::vector<jcut::TranscriptWordRef>& references);
    bool hasActiveManualSelection() const;
    void persistSelectionIdentityFromRow(int row);
    bool eventFilter(QObject* watched, QEvent* event) override;

    Widgets m_widgets;
    Dependencies m_deps;
    editor::TranscriptEngine m_transcriptEngine;
    bool m_updating = false;
    TranscriptDocumentSession m_transcriptSession{QStringLiteral("transcript")};
    QVector<TranscriptDocumentSegment> m_transcriptDocumentSegments;
    QVector<TranscriptRow> m_allTranscriptRows;
    QHash<int, TranscriptWordAddress> m_transcriptWordAddressById;
    QVector<int> m_renderOrderedWordIds;
    QHash<int, WordEditNeighborInfo> m_wordEditIndex;
    int m_nextTranscriptWordId = 1;
    int m_speechFilterFadeSamples = 300;
    bool m_speechFilterEnabled = false;
    QTimer m_deferredSeekTimer;
    bool m_overlayEditPending = false;
    int64_t m_pendingSeekTimelineFrame = -1;
    int m_manualSelectionHoldMs = 1200;
    QElapsedTimer m_manualSelectionTimer;
    int64_t m_lastSyncAbsolutePlaybackSample = -1;
    int64_t m_lastSyncSourceFrame = -1;
    QString m_lastSyncClipId;
    int m_lastSyncRow = -1;
    QVector<FollowRange> m_followRanges;
    QVector<ExcludedRange> m_excludedRanges;
    bool m_suppressSelectionSideEffects = false;
    QString m_persistedSelectedClipId;
    int m_persistedSelectedSegmentIndex = -1;
    int m_persistedSelectedWordIndex = -1;
    int m_persistedSelectedWordId = -1;
    bool m_updatingScriptVersionSelector = false;
    QTimer m_refreshDebounceTimer;
    bool m_refreshQueued = false;
    QFutureWatcher<TranscriptDocumentLoadResult> m_transcriptLoadWatcher;
    qint64 m_transcriptLoadRequestId = 0;
    QFutureWatcher<TranscriptRowsBuildResult> m_transcriptRowsBuildWatcher;
    qint64 m_transcriptRowsBuildRequestId = 0;
    bool m_transcriptTableRefreshPending = false;
};
