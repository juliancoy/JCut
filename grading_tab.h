#pragma once

#include "keyframe_tab_base.h"

#include <QObject>
#include <QTableWidget>
#include <QLabel>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QPushButton>
#include <QTimer>
#include <QComboBox>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QJsonValue>
#include <QPointF>
#include <QVector>
#include <functional>

#include "editor_shared_core.h"

class QImage;
class GradingHistogramWidget;

class GradingTab : public KeyframeTabBase
{
    Q_OBJECT

public:
    struct Widgets
    {
        QLabel* gradingPathLabel = nullptr;
        QDoubleSpinBox* brightnessSpin = nullptr;
        QDoubleSpinBox* contrastSpin = nullptr;
        QDoubleSpinBox* saturationSpin = nullptr;
        // Shadows/Midtones/Highlights (Lift/Gamma/Gain)
        QDoubleSpinBox* shadowsRSpin = nullptr;
        QDoubleSpinBox* shadowsGSpin = nullptr;
        QDoubleSpinBox* shadowsBSpin = nullptr;
        QDoubleSpinBox* midtonesRSpin = nullptr;
        QDoubleSpinBox* midtonesGSpin = nullptr;
        QDoubleSpinBox* midtonesBSpin = nullptr;
        QDoubleSpinBox* highlightsRSpin = nullptr;
        QDoubleSpinBox* highlightsGSpin = nullptr;
        QDoubleSpinBox* highlightsBSpin = nullptr;
        QTableWidget* gradingKeyframeTable = nullptr;
        QCheckBox* gradingAutoScrollCheckBox = nullptr;
        QCheckBox* gradingFollowCurrentCheckBox = nullptr;
        QPushButton* gradingKeyAtPlayheadButton = nullptr;
        QPushButton* gradingResetButton = nullptr;
        QPushButton* gradingNormalizeCurvesButton = nullptr;
        QPushButton* gradingAutoOpposeButton = nullptr;
        QComboBox* gradingCurveChannelCombo = nullptr;
        QCheckBox* gradingCurveThreePointLockCheckBox = nullptr;
        QCheckBox* gradingCurveSmoothingCheckBox = nullptr;
        GradingHistogramWidget* gradingHistogramWidget = nullptr;
        QLabel* sourceColorLabel = nullptr;
    };

    struct Dependencies : public KeyframeTabBase::Dependencies
    {
        std::function<QImage()> getCurrentFrameImage;
        std::function<bool()> isPlaybackPaused;
        std::function<void(const QString&, qint64, const QJsonObject&)> recordUiAction;
    };

    explicit GradingTab(const Widgets& widgets, const Dependencies& deps, QObject* parent = nullptr);
    ~GradingTab() override = default;

    void wire();
    void refresh();
    void applyGradeFromInspector(bool pushHistory = false);
    void upsertKeyframeAtPlayhead();
    void removeSelectedKeyframes();
    void syncTableToPlayhead();

signals:
    void gradeApplied();
    void keyframeAdded();
    void keyframesRemoved();

private slots:
    void onBrightnessChanged(double value);
    void onContrastChanged(double value);
    void onSaturationChanged(double value);
    void onBrightnessEditingFinished();
    void onContrastEditingFinished();
    void onSaturationEditingFinished();
    // Shadows/Midtones/Highlights slots
    void onShadowsRChanged(double value);
    void onShadowsGChanged(double value);
    void onShadowsBChanged(double value);
    void onMidtonesRChanged(double value);
    void onMidtonesGChanged(double value);
    void onMidtonesBChanged(double value);
    void onHighlightsRChanged(double value);
    void onHighlightsGChanged(double value);
    void onHighlightsBChanged(double value);
    void onAutoScrollToggled(bool checked);
    void onFollowCurrentToggled(bool checked);
    void onKeyAtPlayheadClicked();
    void onResetGradingClicked();
    void onNormalizeCurvesClicked();
    void onAutoOpposeGradeChangesClicked();
    void onTableSelectionChanged();
    void onTableItemChanged(QTableWidgetItem* item);
    void onTableItemClicked(QTableWidgetItem* item);
    void onTableCustomContextMenu(const QPoint& pos);
    void onCurveChannelChanged(int index);
    void onCurveThreePointLockToggled(bool checked);
    void onCurveSmoothingToggled(bool checked);
    void onCurveAdjusted(const QVector<QPointF>& points, bool finalized);
    void removeSelectedKeyframesFromCurrentTable() override { removeSelectedKeyframes(); }

private:
    QString m_sourceColorKey;
    quint64 m_sourceColorGeneration = 0;
    void refreshSourceColor(const TimelineClip* clip);

    struct GradingKeyframeDisplay
    {
        int64_t frame = 0;
        double brightness = 0.0;
        double contrast = 1.0;
        double saturation = 1.0;
        // Shadows/Midtones/Highlights (Lift/Gamma/Gain)
        double shadowsR = 0.0, shadowsG = 0.0, shadowsB = 0.0;
        double midtonesR = 0.0, midtonesG = 0.0, midtonesB = 0.0;
        double highlightsR = 0.0, highlightsG = 0.0, highlightsB = 0.0;
        QVector<QPointF> curvePointsR;
        QVector<QPointF> curvePointsG;
        QVector<QPointF> curvePointsB;
        QVector<QPointF> curvePointsLuma;
        bool curveThreePointLock = true;
        bool curveSmoothingEnabled = true;
        bool linearInterpolation = true;
    };

    struct AutoOpposeSettings
    {
        int sampleTarget = 140;
        int minEventGapFrames = 10;
        int maxEvents = 24;
        double jumpLumaThreshold = 0.07;
        double jumpSaturationThreshold = 0.08;
        double jumpContrastThreshold = 0.05;
        double brightnessStrength = 2.4;
    };

    class ActionScope
    {
    public:
        ActionScope(const Dependencies* deps,
                    QString actionId,
                    QJsonObject details = {});
        ~ActionScope();
        ActionScope(const ActionScope&) = delete;
        ActionScope& operator=(const ActionScope&) = delete;
        void addDetail(const QString& key, const QJsonValue& value);

    private:
        const Dependencies* m_deps = nullptr;
        QString m_actionId;
        QJsonObject m_details;
        QElapsedTimer m_timer;
    };

    [[nodiscard]] ActionScope profileAction(const QString& actionId,
                                            const QJsonObject& details = QJsonObject()) const;

    QString videoInterpolationLabel(bool linearInterpolation) const;
    QString nextVideoInterpolationLabel(const QString& text) const;
    bool parseVideoInterpolationText(const QString& text, bool* linearInterpolationOut) const;
    int selectedKeyframeIndex(const TimelineClip& clip) const;
    QList<int64_t> selectedKeyframeFramesForClip(const TimelineClip& clip) const;
    int nearestKeyframeIndex(const TimelineClip& clip) const;
    bool hasRemovableKeyframeSelection(const TimelineClip& clip) const;
    GradingKeyframeDisplay evaluateDisplayedGrading(const TimelineClip& clip, int64_t localFrame) const;
    void updateSpinBoxesFromKeyframe(const GradingKeyframeDisplay& keyframe);
    void populateTable(const TimelineClip& clip);
    void updateHistogramAndCurve(bool forceHistogramRefresh = false);
    void updateCurveFromInspectorValues();
    QVector<QPointF> currentChannelCurvePoints() const;
    void applyCurvePointsToCurrentChannel(const QVector<QPointF>& points);
    void syncCurrentChannelCurveFromToneSpins();
    void syncToneSpinsFromCurvePoints(const QVector<QPointF>& points);
    bool configureAutoOpposeSettings(AutoOpposeSettings* settings);
    bool gradingEditorHasFocus() const;

    Widgets m_widgets;
    Dependencies m_gradingDeps;
    QTimer m_deferredSeekTimer;
    int64_t m_pendingSeekTimelineFrame = -1;
    int64_t m_lastHistogramImageKey = 0;
    QVector<QPointF> m_curvePointsR;
    QVector<QPointF> m_curvePointsG;
    QVector<QPointF> m_curvePointsB;
    QVector<QPointF> m_curvePointsLuma;
    bool m_curveThreePointLock = false;
    bool m_curveSmoothingEnabled = true;
    AutoOpposeSettings m_autoOpposeSettings;
};
