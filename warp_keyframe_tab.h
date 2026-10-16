#pragma once

#include "keyframe_tab_base.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>

class WarpKeyframeTab final : public KeyframeTabBase
{
public:
    struct Widgets {
        QLabel* clipLabel = nullptr;
        QLabel* detailsLabel = nullptr;
        QTableWidget* table = nullptr;
        QDoubleSpinBox* warpXSpin = nullptr;
        QDoubleSpinBox* warpYSpin = nullptr;
        QDoubleSpinBox* warpPerspectiveSpin = nullptr;
        QComboBox* surfaceModeCombo = nullptr;
        QDoubleSpinBox* surfaceAmountSpin = nullptr;
        QDoubleSpinBox* surfaceRadiusSpin = nullptr;
        QDoubleSpinBox* surfacePhaseSpin = nullptr;
        QDoubleSpinBox* surfaceSegmentsSpin = nullptr;
        QCheckBox* surfaceBackground360CheckBox = nullptr;
        QComboBox* interpolationCombo = nullptr;
        QCheckBox* keyframeSpaceCheckBox = nullptr;
        QCheckBox* skipAwareTimingCheckBox = nullptr;
        QCheckBox* autoScrollCheckBox = nullptr;
        QCheckBox* followCurrentCheckBox = nullptr;
        QPushButton* addButton = nullptr;
        QPushButton* removeButton = nullptr;
    };

    explicit WarpKeyframeTab(const Widgets& widgets,
                             const Dependencies& deps,
                             QObject* parent = nullptr);

    void wire();
    void refresh();
    void applyKeyframeFromInspector(bool pushHistory);
    void upsertKeyframeAtPlayhead();
    void removeSelectedKeyframes();
    void syncTableToPlayhead();

private:
    void removeSelectedKeyframesFromCurrentTable() override { removeSelectedKeyframes(); }
    bool showClipRelativeKeyframes() const;
    QString interpolationLabel(const TimelineClip::WarpKeyframe& keyframe) const;
    void parseInterpolation(const QString& text, bool* linearOut, QString* modeOut) const;
    int selectedKeyframeIndex(const TimelineClip& clip) const;
    TimelineClip::WarpKeyframe displayedKeyframe(const TimelineClip& clip,
                                                 const TimelineClip::WarpKeyframe& keyframe) const;
    TimelineClip::WarpKeyframe storedKeyframe(const TimelineClip& clip,
                                              const TimelineClip::WarpKeyframe& displayed) const;
    TimelineClip::WarpKeyframe currentDisplayedWarp(const TimelineClip& clip) const;
    void updateControls(const TimelineClip::WarpKeyframe& keyframe);
    void populateTable(const TimelineClip& clip);

    Widgets m_widgets;
    QTimer m_deferredSeekTimer;
    int64_t m_pendingSeekTimelineFrame = -1;
};
