#pragma once

#include "keyframe_tab_base.h"

#include <QObject>
#include <QTableWidget>
#include <QLabel>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QPushButton>
#include <QTimer>
#include <functional>

#include "editor_shared_core.h"

class VideoKeyframeTab : public KeyframeTabBase
{
    Q_OBJECT

public:
    struct Widgets
    {
        QLabel* keyframesInspectorClipLabel = nullptr;
        QLabel* keyframesInspectorDetailsLabel = nullptr;
        QTableWidget* videoKeyframeTable = nullptr;
        QDoubleSpinBox* videoTranslationXSpin = nullptr;
        QDoubleSpinBox* videoTranslationYSpin = nullptr;
        QDoubleSpinBox* videoRotationSpin = nullptr;
        QDoubleSpinBox* videoScaleXSpin = nullptr;
        QDoubleSpinBox* videoScaleYSpin = nullptr;
        QCheckBox* title3DTransformCheckBox = nullptr;
        QDoubleSpinBox* titleRotationXSpin = nullptr;
        QDoubleSpinBox* titleRotationYSpin = nullptr;
        QDoubleSpinBox* titleRotationZSpin = nullptr;
        QDoubleSpinBox* titleDepthSpin = nullptr;
        QDoubleSpinBox* title3DScaleSpin = nullptr;
        QDoubleSpinBox* titleWarpXSpin = nullptr;
        QDoubleSpinBox* titleWarpYSpin = nullptr;
        QDoubleSpinBox* titleWarpPerspectiveSpin = nullptr;
        QComboBox* surfaceWarpModeCombo = nullptr;
        QDoubleSpinBox* surfaceWarpAmountSpin = nullptr;
        QDoubleSpinBox* surfaceWarpRadiusSpin = nullptr;
        QDoubleSpinBox* surfaceWarpPhaseSpin = nullptr;
        QDoubleSpinBox* surfaceWarpSegmentsSpin = nullptr;
        QComboBox* videoInterpolationCombo = nullptr;
        QCheckBox* mirrorHorizontalCheckBox = nullptr;
        QCheckBox* mirrorVerticalCheckBox = nullptr;
        QCheckBox* lockVideoScaleCheckBox = nullptr;
        QCheckBox* sourceTransformLockCheckBox = nullptr;
        QCheckBox* keyframeSpaceCheckBox = nullptr;
        QCheckBox* keyframeSkipAwareTimingCheckBox = nullptr;
        QCheckBox* keyframesAutoScrollCheckBox = nullptr;
        QCheckBox* keyframesFollowCurrentCheckBox = nullptr;
        QPushButton* addVideoKeyframeButton = nullptr;
        QPushButton* removeVideoKeyframeButton = nullptr;
        QPushButton* centerTransformXButton = nullptr;
        QPushButton* centerTransformYButton = nullptr;
        QPushButton* flipHorizontalButton = nullptr;
    };

    struct Dependencies : public KeyframeTabBase::Dependencies
    {
    };

    explicit VideoKeyframeTab(const Widgets& widgets, const Dependencies& deps, QObject* parent = nullptr);
    ~VideoKeyframeTab() override = default;

    void wire();
    void refresh();
    void applyKeyframeFromInspector(bool pushHistory = false);
    void upsertKeyframeAtPlayhead();
    void removeSelectedKeyframes();
    void duplicateSelectedKeyframes(int frameDelta);
    void duplicateSelectedKeyframesToFrame(int64_t targetFrame);
    bool insertInterpolatedKeyframeBetween(int64_t earlierFrame, int64_t laterFrame);
    void syncTableToPlayhead();
    void promptMultiplySelectedKeyframeScale(bool scaleX);

signals:
    void keyframeApplied();
    void keyframeAdded();
    void keyframesRemoved();

private slots:
    void onTranslationXChanged(double value);
    void onTranslationYChanged(double value);
    void onRotationChanged(double value);
    void onScaleXChanged(double value);
    void onScaleYChanged(double value);
    void onTranslationXEditingFinished();
    void onTranslationYEditingFinished();
    void onRotationEditingFinished();
    void onScaleXEditingFinished();
    void onScaleYEditingFinished();
    void onInterpolationChanged(int index);
    void onMirrorHorizontalToggled(bool checked);
    void onMirrorVerticalToggled(bool checked);
    void onLockScaleToggled(bool checked);
    void onSourceTransformLockToggled(bool checked);
    void onKeyframeSpaceToggled(bool checked);
    void onSkipAwareTimingToggled(bool checked);
    void onAutoScrollToggled(bool checked);
    void onFollowCurrentToggled(bool checked);
    void onAddKeyframeClicked();
    void onRemoveKeyframeClicked();
    void onCenterTransformXClicked();
    void onCenterTransformYClicked();
    void onFlipHorizontalClicked();
    void onTableSelectionChanged();
    void onTableItemChanged(QTableWidgetItem* item);
    void onTableItemClicked(QTableWidgetItem* item);
    void onTableItemDoubleClicked(QTableWidgetItem* item);
    void onTableHeaderClicked(int section);
    void onTableCustomContextMenu(const QPoint& pos);
    void removeSelectedKeyframesFromCurrentTable() override { removeSelectedKeyframes(); }

private:
    struct TransformKeyframeDisplay
    {
        int64_t frame = 0;
        double translationX = 0.0;
        double translationY = 0.0;
        double rotation = 0.0;
        double scaleX = 1.0;
        double scaleY = 1.0;
        double rotationX = 0.0;
        double rotationY = 0.0;
        double rotationZ = 0.0;
        double depth = 0.0;
        double scale3D = 1.0;
        double warpX = 0.0;
        double warpY = 0.0;
        double warpPerspective = 0.0;
        QString surfaceMode = QStringLiteral("flat");
        double surfaceAmount = 0.0;
        double surfaceRadius = 1.0;
        double surfacePhase = 0.0;
        double surfaceSegments = 32.0;
        double maskRepeatDeltaX = 0.0;
        double maskRepeatDeltaY = 0.0;
        bool linearInterpolation = true;
        QString interpolationMode = QStringLiteral("linear");
    };

    QString videoInterpolationLabel(bool linearInterpolation, const QString& interpolationMode = QString()) const;
    QString nextVideoInterpolationLabel(const QString& text) const;
    bool parseVideoInterpolationText(const QString& text,
                                     bool* linearInterpolationOut,
                                     QString* interpolationModeOut = nullptr) const;
    bool showClipRelativeKeyframes() const;
    int64_t keyframeFrameForInspectorDisplay(const TimelineClip& clip, int64_t storedFrame) const;
    int64_t keyframeFrameFromInspectorDisplay(const TimelineClip& clip, int64_t displayedFrame) const;
    qreal inspectorScaleWithMirror(qreal magnitude, bool mirrored) const;
    void syncScaleSpinPair(QDoubleSpinBox* changedSpin, QDoubleSpinBox* otherSpin);
    TransformKeyframeDisplay keyframeForInspectorDisplay(const TimelineClip& clip, const TimelineClip::TransformKeyframe& keyframe) const;
    TimelineClip::TransformKeyframe keyframeFromInspectorDisplay(const TimelineClip& clip, const TransformKeyframeDisplay& displayed) const;
    int selectedKeyframeIndex(const TimelineClip& clip) const;
    QList<int64_t> selectedKeyframeFramesForClip(const TimelineClip& clip) const;
    int nearestKeyframeIndex(const TimelineClip& clip) const;
    bool hasRemovableKeyframeSelection(const TimelineClip& clip) const;
    TransformKeyframeDisplay evaluateDisplayedTransform(const TimelineClip& clip, int64_t localFrame) const;
    void updateSpinBoxesFromKeyframe(const TransformKeyframeDisplay& keyframe);
    void updateMirrorCheckboxesFromScale(double scaleX, double scaleY);
    void connectTitle3DControls();
    void populateTable(const TimelineClip& clip);

    Widgets m_widgets;
    bool m_syncingScaleControls = false;
    QTimer m_deferredSeekTimer;
    int64_t m_pendingSeekTimelineFrame = -1;
};
