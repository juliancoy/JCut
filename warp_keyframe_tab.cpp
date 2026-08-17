#include "warp_keyframe_tab.h"

#include "editor_shared_keyframes.h"
#include "editor_shared_media.h"
#include "keyframe_sequence.h"
#include "keyframe_table_shared.h"

#include <QHeaderView>
#include <QMenu>
#include <QSignalBlocker>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kWarpSegmentsColumn = 8;
constexpr int kWarpInterpolationColumn = 9;

bool warpTabShouldTreatTitleAsReadOnly(const TimelineClip& clip)
{
    return clip.mediaType == ClipMediaType::Title &&
           clip.clipRole == ClipRole::SpeakerTitle;
}

QString normalizedInterpolationText(const QString& text)
{
    return text.trimmed().toLower().replace(QLatin1Char(' '), QLatin1Char('_'));
}

} // namespace

WarpKeyframeTab::WarpKeyframeTab(const Widgets& widgets,
                                 const Dependencies& deps,
                                 QObject* parent)
    : KeyframeTabBase(deps, parent)
    , m_widgets(widgets)
{
    m_deferredSeekTimer.setSingleShot(true);
    connect(&m_deferredSeekTimer, &QTimer::timeout, this, [this]() {
        if (m_pendingSeekTimelineFrame < 0 || !m_deps.seekToTimelineFrame) {
            return;
        }
        m_deps.seekToTimelineFrame(m_pendingSeekTimelineFrame);
        m_pendingSeekTimelineFrame = -1;
    });
}

void WarpKeyframeTab::wire()
{
    auto applyControlEditAtPlayhead = [this](bool pushHistory) {
        const TimelineClip* clip = m_deps.getSelectedClip();
        if (clip && m_deps.clipHasVisuals(*clip)) {
            m_selectedKeyframeFrame = calculateLocalFrame(clip);
            m_selectedKeyframeFrames = {m_selectedKeyframeFrame};
        }
        applyKeyframeFromInspector(pushHistory);
    };
    auto connectSpin = [this](QDoubleSpinBox* spin) {
        if (!spin) {
            return;
        }
        connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged),
                this, [this](double) {
                    if (!m_updating) {
                        const TimelineClip* clip = m_deps.getSelectedClip();
                        if (clip && m_deps.clipHasVisuals(*clip)) {
                            m_selectedKeyframeFrame = calculateLocalFrame(clip);
                            m_selectedKeyframeFrames = {m_selectedKeyframeFrame};
                        }
                        applyKeyframeFromInspector(false);
                    }
                });
        connect(spin, &QDoubleSpinBox::editingFinished,
                this, [this]() {
                    if (!m_updating) {
                        const TimelineClip* clip = m_deps.getSelectedClip();
                        if (clip && m_deps.clipHasVisuals(*clip)) {
                            m_selectedKeyframeFrame = calculateLocalFrame(clip);
                            m_selectedKeyframeFrames = {m_selectedKeyframeFrame};
                        }
                        applyKeyframeFromInspector(true);
                    }
                });
    };
    connectSpin(m_widgets.warpXSpin);
    connectSpin(m_widgets.warpYSpin);
    connectSpin(m_widgets.warpPerspectiveSpin);
    connectSpin(m_widgets.surfaceAmountSpin);
    connectSpin(m_widgets.surfaceRadiusSpin);
    connectSpin(m_widgets.surfacePhaseSpin);
    connectSpin(m_widgets.surfaceSegmentsSpin);
    if (m_widgets.surfaceModeCombo) {
        connect(m_widgets.surfaceModeCombo, &QComboBox::currentIndexChanged,
                this, [this, applyControlEditAtPlayhead](int) {
                    if (!m_updating) applyControlEditAtPlayhead(true);
                });
    }
    if (m_widgets.surfaceBackground360CheckBox) {
        connect(m_widgets.surfaceBackground360CheckBox, &QCheckBox::toggled,
                this, [this](bool checked) {
                    if (m_updating) {
                        return;
                    }
                    const QString clipId =
                        m_deps.getSelectedClipId ? m_deps.getSelectedClipId() : QString();
                    if (clipId.isEmpty()) {
                        return;
                    }
                    const bool updated = m_deps.updateClipById(
                        clipId,
                        [checked](TimelineClip& clip) {
                            clip.surfaceBackground360 = checked;
                        });
                    if (updated) {
                        applyPostEditEffects();
                    }
                });
    }
    if (m_widgets.interpolationCombo) {
        connect(m_widgets.interpolationCombo, &QComboBox::currentIndexChanged,
                this, [this, applyControlEditAtPlayhead](int) {
                    if (!m_updating) applyControlEditAtPlayhead(true);
                });
    }
    if (m_widgets.skipAwareTimingCheckBox) {
        connect(m_widgets.skipAwareTimingCheckBox, &QCheckBox::toggled,
                this, [this](bool checked) {
                    const QString clipId = m_deps.getSelectedClipId ? m_deps.getSelectedClipId() : QString();
                    if (clipId.isEmpty()) {
                        return;
                    }
                    const bool updated = m_deps.updateClipById(clipId, [checked](TimelineClip& clip) {
                        clip.transformSkipAwareTiming = checked;
                    });
                    if (updated) {
                        applyPostEditEffects();
                    }
                });
    }
    if (m_widgets.addButton) {
        connect(m_widgets.addButton, &QPushButton::clicked,
                this, &WarpKeyframeTab::upsertKeyframeAtPlayhead);
    }
    if (m_widgets.removeButton) {
        connect(m_widgets.removeButton, &QPushButton::clicked,
                this, &WarpKeyframeTab::removeSelectedKeyframes);
    }
    if (m_widgets.keyframeSpaceCheckBox) {
        connect(m_widgets.keyframeSpaceCheckBox, &QCheckBox::toggled,
                this, [this](bool) { refresh(); });
    }
    if (m_widgets.table) {
        connect(m_widgets.table, &QTableWidget::itemSelectionChanged,
                this, [this]() {
                    onTableSelectionChangedBase(
                        m_widgets.table,
                        &m_deferredSeekTimer,
                        &m_pendingSeekTimelineFrame);
                });
        connect(m_widgets.table, &QTableWidget::itemChanged,
                this, [this](QTableWidgetItem* item) {
                    if (m_updating || !item) {
                        return;
                    }
                    const TimelineClip* clip = m_deps.getSelectedClip();
                    if (!clip || item->row() < 0 || item->row() >= m_widgets.table->rowCount()) {
                        return;
                    }
                    TimelineClip::WarpKeyframe displayed;
                    displayed.frame = m_widgets.table->item(item->row(), 0)->text().toLongLong();
                    displayed.warpX = m_widgets.table->item(item->row(), 1)->text().toDouble();
                    displayed.warpY = m_widgets.table->item(item->row(), 2)->text().toDouble();
                    displayed.warpPerspective = m_widgets.table->item(item->row(), 3)->text().toDouble();
                    displayed.surfaceMode = m_widgets.table->item(item->row(), 4)->text().trimmed().toLower();
                    displayed.surfaceAmount = m_widgets.table->item(item->row(), 5)->text().toDouble();
                    displayed.surfaceRadius = m_widgets.table->item(item->row(), 6)->text().toDouble();
                    displayed.surfacePhase = m_widgets.table->item(item->row(), 7)->text().toDouble();
                    displayed.surfaceSegments = m_widgets.table->item(item->row(), kWarpSegmentsColumn)->text().toDouble();
                    parseInterpolation(m_widgets.table->item(item->row(), kWarpInterpolationColumn)->text(),
                                       &displayed.linearInterpolation,
                                       &displayed.interpolationMode);
                    const TimelineClip::WarpKeyframe stored = storedKeyframe(*clip, displayed);
                    m_selectedKeyframeFrame = stored.frame;
                    updateControls(stored);
                    applyKeyframeFromInspector(true);
                });
        m_widgets.table->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_widgets.table, &QWidget::customContextMenuRequested,
                this, [this](const QPoint& pos) {
                    const TimelineClip* clip = m_deps.getSelectedClip();
                    QMenu menu(m_widgets.table);
                    const int row = m_widgets.table->rowAt(pos.y());
                    auto actions = buildStandardContextMenu(menu, m_widgets.table, row, clip);
                    QAction* chosen = menu.exec(m_widgets.table->viewport()->mapToGlobal(pos));
                    if (!chosen) {
                        return;
                    }
                    if (chosen == actions.addAbove || chosen == actions.addBelow || chosen == actions.copyToPlayhead) {
                        upsertKeyframeAtPlayhead();
                    } else if (chosen == actions.deleteRows) {
                        removeSelectedKeyframes();
                    }
                });
        installTableHandlers(m_widgets.table);
    }
}

bool WarpKeyframeTab::showClipRelativeKeyframes() const
{
    return !m_widgets.keyframeSpaceCheckBox || m_widgets.keyframeSpaceCheckBox->isChecked();
}

QString WarpKeyframeTab::interpolationLabel(const TimelineClip::WarpKeyframe& keyframe) const
{
    const QString mode = normalizedInterpolationText(keyframe.interpolationMode);
    if (!keyframe.linearInterpolation || mode == QStringLiteral("step")) {
        return QStringLiteral("Step");
    }
    if (mode == QStringLiteral("power_law")) {
        return QStringLiteral("Power Law");
    }
    return QStringLiteral("Linear");
}

void WarpKeyframeTab::parseInterpolation(const QString& text, bool* linearOut, QString* modeOut) const
{
    const QString mode = normalizedInterpolationText(text);
    if (mode == QStringLiteral("step")) {
        *linearOut = false;
        *modeOut = QStringLiteral("step");
    } else if (mode == QStringLiteral("power_law") || mode == QStringLiteral("power")) {
        *linearOut = true;
        *modeOut = QStringLiteral("power_law");
    } else {
        *linearOut = true;
        *modeOut = QStringLiteral("linear");
    }
}

int WarpKeyframeTab::selectedKeyframeIndex(const TimelineClip& clip) const
{
    for (int i = 0; i < clip.warpKeyframes.size(); ++i) {
        if (clip.warpKeyframes[i].frame == m_selectedKeyframeFrame) {
            return i;
        }
    }
    return -1;
}

TimelineClip::WarpKeyframe WarpKeyframeTab::displayedKeyframe(
    const TimelineClip& clip,
    const TimelineClip::WarpKeyframe& keyframe) const
{
    TimelineClip::WarpKeyframe displayed = keyframe;
    if (!showClipRelativeKeyframes()) {
        displayed.frame += clip.startFrame;
    }
    return displayed;
}

TimelineClip::WarpKeyframe WarpKeyframeTab::storedKeyframe(
    const TimelineClip& clip,
    const TimelineClip::WarpKeyframe& displayed) const
{
    TimelineClip::WarpKeyframe stored = displayed;
    if (!showClipRelativeKeyframes()) {
        stored.frame -= clip.startFrame;
    }
    stored.frame = qBound<int64_t>(0, stored.frame, qMax<int64_t>(0, clip.durationFrames - 1));
    return stored;
}

TimelineClip::WarpKeyframe WarpKeyframeTab::currentDisplayedWarp(const TimelineClip& clip) const
{
    TimelineClip::WarpKeyframe keyframe;
    keyframe.frame = showClipRelativeKeyframes()
                         ? m_selectedKeyframeFrame
                         : clip.startFrame + m_selectedKeyframeFrame;
    keyframe.warpX = m_widgets.warpXSpin ? m_widgets.warpXSpin->value() : 0.0;
    keyframe.warpY = m_widgets.warpYSpin ? m_widgets.warpYSpin->value() : 0.0;
    keyframe.warpPerspective =
        m_widgets.warpPerspectiveSpin ? m_widgets.warpPerspectiveSpin->value() : 0.0;
    keyframe.surfaceMode = m_widgets.surfaceModeCombo
                               ? m_widgets.surfaceModeCombo->currentData().toString()
                               : QStringLiteral("flat");
    keyframe.surfaceAmount =
        m_widgets.surfaceAmountSpin ? m_widgets.surfaceAmountSpin->value() : 0.0;
    keyframe.surfaceRadius =
        m_widgets.surfaceRadiusSpin ? m_widgets.surfaceRadiusSpin->value() : 1.0;
    keyframe.surfacePhase =
        m_widgets.surfacePhaseSpin ? m_widgets.surfacePhaseSpin->value() : 0.0;
    keyframe.surfaceSegments =
        m_widgets.surfaceSegmentsSpin ? m_widgets.surfaceSegmentsSpin->value() : 32.0;
    parseInterpolation(m_widgets.interpolationCombo ? m_widgets.interpolationCombo->currentText() : QStringLiteral("Linear"),
                       &keyframe.linearInterpolation,
                       &keyframe.interpolationMode);
    return keyframe;
}

void WarpKeyframeTab::updateControls(const TimelineClip::WarpKeyframe& keyframe)
{
    QSignalBlocker xBlock(m_widgets.warpXSpin);
    QSignalBlocker yBlock(m_widgets.warpYSpin);
    QSignalBlocker pBlock(m_widgets.warpPerspectiveSpin);
    QSignalBlocker modeBlock(m_widgets.surfaceModeCombo);
    QSignalBlocker amountBlock(m_widgets.surfaceAmountSpin);
    QSignalBlocker radiusBlock(m_widgets.surfaceRadiusSpin);
    QSignalBlocker phaseBlock(m_widgets.surfacePhaseSpin);
    QSignalBlocker segmentsBlock(m_widgets.surfaceSegmentsSpin);
    QSignalBlocker interpBlock(m_widgets.interpolationCombo);
    if (m_widgets.warpXSpin) m_widgets.warpXSpin->setValue(keyframe.warpX);
    if (m_widgets.warpYSpin) m_widgets.warpYSpin->setValue(keyframe.warpY);
    if (m_widgets.warpPerspectiveSpin) m_widgets.warpPerspectiveSpin->setValue(keyframe.warpPerspective);
    if (m_widgets.surfaceModeCombo) {
        const int index = m_widgets.surfaceModeCombo->findData(keyframe.surfaceMode.trimmed().toLower());
        m_widgets.surfaceModeCombo->setCurrentIndex(index >= 0 ? index : 0);
    }
    if (m_widgets.surfaceAmountSpin) m_widgets.surfaceAmountSpin->setValue(keyframe.surfaceAmount);
    if (m_widgets.surfaceRadiusSpin) m_widgets.surfaceRadiusSpin->setValue(keyframe.surfaceRadius);
    if (m_widgets.surfacePhaseSpin) m_widgets.surfacePhaseSpin->setValue(keyframe.surfacePhase);
    if (m_widgets.surfaceSegmentsSpin) m_widgets.surfaceSegmentsSpin->setValue(keyframe.surfaceSegments);
    if (m_widgets.interpolationCombo) {
        const int index = m_widgets.interpolationCombo->findText(interpolationLabel(keyframe));
        m_widgets.interpolationCombo->setCurrentIndex(index >= 0 ? index : 1);
    }
}

void WarpKeyframeTab::populateTable(const TimelineClip& clip)
{
    m_widgets.table->setRowCount(clip.warpKeyframes.size());
    for (int row = 0; row < clip.warpKeyframes.size(); ++row) {
        const TimelineClip::WarpKeyframe displayed = displayedKeyframe(clip, clip.warpKeyframes[row]);
        const QStringList values = {
            QString::number(displayed.frame),
            QString::number(displayed.warpX, 'f', 3),
            QString::number(displayed.warpY, 'f', 3),
            QString::number(displayed.warpPerspective, 'f', 3),
            displayed.surfaceMode,
            QString::number(displayed.surfaceAmount, 'f', 3),
            QString::number(displayed.surfaceRadius, 'f', 3),
            QString::number(displayed.surfacePhase, 'f', 3),
            QString::number(displayed.surfaceSegments, 'f', 0),
            interpolationLabel(displayed)};
        for (int column = 0; column < values.size(); ++column) {
            auto* item = new QTableWidgetItem(values[column]);
            item->setData(Qt::UserRole, QVariant::fromValue(static_cast<qint64>(clip.warpKeyframes[row].frame)));
            if (column == kWarpInterpolationColumn) {
                item->setToolTip(QStringLiteral("Use Step, Linear, or Power Law."));
            }
            m_widgets.table->setItem(row, column, item);
        }
    }
}

void WarpKeyframeTab::refresh()
{
    if (!m_widgets.table || !m_widgets.clipLabel || !m_widgets.detailsLabel) {
        return;
    }
    const TimelineClip* clip = m_deps.getSelectedClip();
    m_updating = true;
    QSignalBlocker tableBlocker(m_widgets.table);
    m_widgets.table->clearContents();
    m_widgets.table->setRowCount(0);
    if (!clip || !m_deps.clipHasVisuals(*clip)) {
        m_widgets.clipLabel->setText(QStringLiteral("No visual clip selected"));
        m_widgets.detailsLabel->setText(QStringLiteral("Select a visual clip to inspect its warp keyframes."));
        updateControls(TimelineClip::WarpKeyframe{});
        m_selectedKeyframeFrame = -1;
        m_selectedKeyframeFrames.clear();
        m_updating = false;
        return;
    }

    m_widgets.clipLabel->setText(QStringLiteral("%1\n%2 | %3")
                                     .arg(clip->label,
                                          clipMediaTypeLabel(clip->mediaType),
                                          mediaSourceKindLabel(clip->sourceKind)));
    populateTable(*clip);
    if (m_selectedKeyframeFrame < 0 || selectedKeyframeIndex(*clip) < 0) {
        const int64_t localFrame = calculateLocalFrame(clip);
        int bestIndex = 0;
        int64_t bestDistance = std::numeric_limits<int64_t>::max();
        for (int i = 0; i < clip->warpKeyframes.size(); ++i) {
            const int64_t distance = std::abs(clip->warpKeyframes[i].frame - localFrame);
            if (distance < bestDistance) {
                bestDistance = distance;
                bestIndex = i;
            }
        }
        m_selectedKeyframeFrame = clip->warpKeyframes.isEmpty() ? 0 : clip->warpKeyframes[bestIndex].frame;
        m_selectedKeyframeFrames = {m_selectedKeyframeFrame};
    }
    const int index = selectedKeyframeIndex(*clip);
    updateControls(index >= 0 ? clip->warpKeyframes[index]
                              : evaluateClipWarpAtFrame(*clip, clip->startFrame + calculateLocalFrame(clip)));
    if (m_widgets.surfaceBackground360CheckBox) {
        QSignalBlocker blocker(m_widgets.surfaceBackground360CheckBox);
        m_widgets.surfaceBackground360CheckBox->setChecked(clip->surfaceBackground360);
    }
    if (m_widgets.skipAwareTimingCheckBox) {
        QSignalBlocker blocker(m_widgets.skipAwareTimingCheckBox);
        m_widgets.skipAwareTimingCheckBox->setChecked(clip->transformSkipAwareTiming);
    }
    editor::restoreSelectionByFrameRole(m_widgets.table, m_selectedKeyframeFrames);
    m_widgets.detailsLabel->setText(QStringLiteral("%1 stored warp keyframe%2")
                                        .arg(clip->warpKeyframes.size())
                                        .arg(clip->warpKeyframes.size() == 1 ? QString() : QStringLiteral("s")));
    m_updating = false;
    syncTableToPlayhead();
}

void WarpKeyframeTab::applyKeyframeFromInspector(bool pushHistory)
{
    if (m_updating || !m_deps.getSelectedClip() || m_selectedKeyframeFrame < 0) {
        return;
    }
    const QString clipId = m_deps.getSelectedClipId();
    if (clipId.isEmpty()) {
        return;
    }
    if (const TimelineClip* selected = m_deps.getSelectedClip();
        selected && warpTabShouldTreatTitleAsReadOnly(*selected)) {
        return;
    }
    const bool updated = m_deps.updateClipById(clipId, [this](TimelineClip& clip) {
        TimelineClip::WarpKeyframe keyframe = storedKeyframe(clip, currentDisplayedWarp(clip));
        keyframe.frame = qBound<int64_t>(
            0,
            m_selectedKeyframeFrame,
            qMax<int64_t>(0, clip.durationFrames - 1));
        jcut::keyframes::upsertByFrame(&clip.warpKeyframes, keyframe);
        normalizeClipWarpKeyframes(clip);
    });
    if (updated) {
        applyPostEditEffects({.pushHistory = pushHistory});
    }
}

void WarpKeyframeTab::upsertKeyframeAtPlayhead()
{
    const TimelineClip* clip = m_deps.getSelectedClip();
    if (!clip || !m_deps.clipHasVisuals(*clip) || warpTabShouldTreatTitleAsReadOnly(*clip)) {
        return;
    }
    m_selectedKeyframeFrame = calculateLocalFrame(clip);
    m_selectedKeyframeFrames = {m_selectedKeyframeFrame};
    applyKeyframeFromInspector(true);
}

void WarpKeyframeTab::removeSelectedKeyframes()
{
    const QString clipId = m_deps.getSelectedClipId();
    if (clipId.isEmpty()) {
        return;
    }
    QList<int64_t> frames = selectedKeyframeFramesFromTable(m_widgets.table);
    frames.erase(std::remove_if(frames.begin(), frames.end(), [](int64_t frame) { return frame <= 0; }),
                 frames.end());
    if (frames.isEmpty()) {
        return;
    }
    const bool updated = m_deps.updateClipById(clipId, [frames](TimelineClip& clip) {
        jcut::keyframes::removeIf(
            &clip.warpKeyframes,
            [&frames](const TimelineClip::WarpKeyframe& keyframe) {
                return frames.contains(keyframe.frame);
            });
        normalizeClipWarpKeyframes(clip);
    });
    if (updated) {
        m_selectedKeyframeFrame = 0;
        m_selectedKeyframeFrames = {0};
        applyPostEditEffects();
    }
}

void WarpKeyframeTab::syncTableToPlayhead()
{
    const TimelineClip* clip = m_deps.getSelectedClip();
    if (!clip || !m_widgets.table || shouldSkipSyncToPlayhead(m_widgets.table, m_widgets.followCurrentCheckBox)) {
        return;
    }
    const int64_t localFrame = calculateLocalFrame(clip);
    int bestRow = -1;
    int64_t bestDistance = std::numeric_limits<int64_t>::max();
    for (int row = 0; row < m_widgets.table->rowCount(); ++row) {
        QTableWidgetItem* item = m_widgets.table->item(row, 0);
        if (!item) {
            continue;
        }
        const int64_t frame = item->data(Qt::UserRole).toLongLong();
        const int64_t distance = std::abs(frame - localFrame);
        if (distance < bestDistance) {
            bestDistance = distance;
            bestRow = row;
        }
    }
    applySyncedRowSelection(m_widgets.table, bestRow,
                            !m_widgets.autoScrollCheckBox || m_widgets.autoScrollCheckBox->isChecked());
}
