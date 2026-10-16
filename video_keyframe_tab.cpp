#include "video_keyframe_tab.h"
#include "clip_serialization.h"
#include "editor_shared_keyframes.h"
#include "editor_shared_media.h"
#include "editor_transform_keyframe_ops.h"
#include "keyframe_table_shared.h"

#include <QMenu>
#include <QHeaderView>
#include <QSignalBlocker>
#include <QMessageBox>
#include <QInputDialog>
#include <QApplication>
#include <QDir>
#include <QColor>
#include <QStyledItemDelegate>
#include <cmath>

namespace {

constexpr int kTransformInterpolationColumn = 8;

bool transformTabShouldTreatTitleAsReadOnly(const TimelineClip& clip)
{
    return clip.mediaType == ClipMediaType::Title &&
           clip.clipRole == ClipRole::SpeakerTitle;
}

class TransformInterpolationDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QWidget* createEditor(QWidget* parent,
                          const QStyleOptionViewItem&,
                          const QModelIndex&) const override
    {
        auto* combo = new QComboBox(parent);
        combo->setEditable(false);
        combo->addItems({
            QStringLiteral("Step"),
            QStringLiteral("Linear"),
            QStringLiteral("Perspective Linear"),
            QStringLiteral("Power Law"),
        });
        return combo;
    }

    void setEditorData(QWidget* editor, const QModelIndex& index) const override
    {
        auto* combo = qobject_cast<QComboBox*>(editor);
        if (!combo) {
            QStyledItemDelegate::setEditorData(editor, index);
            return;
        }
        const QString value = index.data(Qt::EditRole).toString();
        const int comboIndex = combo->findText(value);
        combo->setCurrentIndex(comboIndex >= 0 ? comboIndex : 1);
    }

    void setModelData(QWidget* editor,
                      QAbstractItemModel* model,
                      const QModelIndex& index) const override
    {
        auto* combo = qobject_cast<QComboBox*>(editor);
        if (!combo) {
            QStyledItemDelegate::setModelData(editor, model, index);
            return;
        }
        model->setData(index, combo->currentText(), Qt::EditRole);
    }
};

} // namespace

VideoKeyframeTab::VideoKeyframeTab(const Widgets& widgets, const Dependencies& deps, QObject* parent)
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

void VideoKeyframeTab::wire()
{
    if (m_widgets.videoTranslationXSpin) {
        connect(m_widgets.videoTranslationXSpin, qOverload<double>(&QDoubleSpinBox::valueChanged),
                this, &VideoKeyframeTab::onTranslationXChanged);
        connect(m_widgets.videoTranslationXSpin, &QDoubleSpinBox::editingFinished,
                this, &VideoKeyframeTab::onTranslationXEditingFinished);
    }
    if (m_widgets.videoTranslationYSpin) {
        connect(m_widgets.videoTranslationYSpin, qOverload<double>(&QDoubleSpinBox::valueChanged),
                this, &VideoKeyframeTab::onTranslationYChanged);
        connect(m_widgets.videoTranslationYSpin, &QDoubleSpinBox::editingFinished,
                this, &VideoKeyframeTab::onTranslationYEditingFinished);
    }
    if (m_widgets.videoRotationSpin) {
        connect(m_widgets.videoRotationSpin, qOverload<double>(&QDoubleSpinBox::valueChanged),
                this, &VideoKeyframeTab::onRotationChanged);
        connect(m_widgets.videoRotationSpin, &QDoubleSpinBox::editingFinished,
                this, &VideoKeyframeTab::onRotationEditingFinished);
    }
    if (m_widgets.videoScaleXSpin) {
        connect(m_widgets.videoScaleXSpin, qOverload<double>(&QDoubleSpinBox::valueChanged),
                this, &VideoKeyframeTab::onScaleXChanged);
        connect(m_widgets.videoScaleXSpin, &QDoubleSpinBox::editingFinished,
                this, &VideoKeyframeTab::onScaleXEditingFinished);
    }
    if (m_widgets.videoScaleYSpin) {
        connect(m_widgets.videoScaleYSpin, qOverload<double>(&QDoubleSpinBox::valueChanged),
                this, &VideoKeyframeTab::onScaleYChanged);
        connect(m_widgets.videoScaleYSpin, &QDoubleSpinBox::editingFinished,
                this, &VideoKeyframeTab::onScaleYEditingFinished);
    }
    connectTitle3DControls();
    if (m_widgets.videoInterpolationCombo) {
        connect(m_widgets.videoInterpolationCombo, &QComboBox::currentIndexChanged,
                this, &VideoKeyframeTab::onInterpolationChanged);
    }
    if (m_widgets.mirrorHorizontalCheckBox) {
        connect(m_widgets.mirrorHorizontalCheckBox, &QCheckBox::toggled,
                this, &VideoKeyframeTab::onMirrorHorizontalToggled);
    }
    if (m_widgets.mirrorVerticalCheckBox) {
        connect(m_widgets.mirrorVerticalCheckBox, &QCheckBox::toggled,
                this, &VideoKeyframeTab::onMirrorVerticalToggled);
    }
    if (m_widgets.lockVideoScaleCheckBox) {
        connect(m_widgets.lockVideoScaleCheckBox, &QCheckBox::toggled,
                this, &VideoKeyframeTab::onLockScaleToggled);
    }
    if (m_widgets.sourceTransformLockCheckBox) {
        connect(m_widgets.sourceTransformLockCheckBox, &QCheckBox::toggled,
                this, &VideoKeyframeTab::onSourceTransformLockToggled);
    }
    if (m_widgets.keyframeSpaceCheckBox) {
        connect(m_widgets.keyframeSpaceCheckBox, &QCheckBox::toggled,
                this, &VideoKeyframeTab::onKeyframeSpaceToggled);
    }
    if (m_widgets.keyframeSkipAwareTimingCheckBox) {
        connect(m_widgets.keyframeSkipAwareTimingCheckBox, &QCheckBox::toggled,
                this, &VideoKeyframeTab::onSkipAwareTimingToggled);
    }
    if (m_widgets.addVideoKeyframeButton) {
        connect(m_widgets.addVideoKeyframeButton, &QPushButton::clicked,
                this, &VideoKeyframeTab::onAddKeyframeClicked);
    }
    if (m_widgets.removeVideoKeyframeButton) {
        connect(m_widgets.removeVideoKeyframeButton, &QPushButton::clicked,
                this, &VideoKeyframeTab::onRemoveKeyframeClicked);
    }
    if (m_widgets.centerTransformXButton) {
        connect(m_widgets.centerTransformXButton, &QPushButton::clicked,
                this, &VideoKeyframeTab::onCenterTransformXClicked);
    }
    if (m_widgets.centerTransformYButton) {
        connect(m_widgets.centerTransformYButton, &QPushButton::clicked,
                this, &VideoKeyframeTab::onCenterTransformYClicked);
    }
    if (m_widgets.flipHorizontalButton) {
        connect(m_widgets.flipHorizontalButton, &QPushButton::clicked,
                this, &VideoKeyframeTab::onFlipHorizontalClicked);
    }
    if (m_widgets.videoKeyframeTable) {
        connect(m_widgets.videoKeyframeTable, &QTableWidget::itemSelectionChanged,
                this, &VideoKeyframeTab::onTableSelectionChanged);
        connect(m_widgets.videoKeyframeTable, &QTableWidget::itemChanged,
                this, &VideoKeyframeTab::onTableItemChanged);
        connect(m_widgets.videoKeyframeTable, &QTableWidget::itemClicked,
                this, &VideoKeyframeTab::onTableItemClicked);
        connect(m_widgets.videoKeyframeTable, &QTableWidget::itemDoubleClicked,
                this, &VideoKeyframeTab::onTableItemDoubleClicked);
        connect(m_widgets.videoKeyframeTable->horizontalHeader(), &QHeaderView::sectionClicked,
                this, &VideoKeyframeTab::onTableHeaderClicked);
        m_widgets.videoKeyframeTable->setContextMenuPolicy(Qt::CustomContextMenu);
        m_widgets.videoKeyframeTable->setItemDelegateForColumn(
            kTransformInterpolationColumn,
            new TransformInterpolationDelegate(m_widgets.videoKeyframeTable));
        connect(m_widgets.videoKeyframeTable, &QWidget::customContextMenuRequested,
                this, &VideoKeyframeTab::onTableCustomContextMenu);
        installTableHandlers(m_widgets.videoKeyframeTable);
    }
}

bool VideoKeyframeTab::showClipRelativeKeyframes() const
{
    return !m_widgets.keyframeSpaceCheckBox || m_widgets.keyframeSpaceCheckBox->isChecked();
}

int64_t VideoKeyframeTab::keyframeFrameForInspectorDisplay(const TimelineClip& clip, int64_t storedFrame) const
{
    return showClipRelativeKeyframes() ? storedFrame : (clip.startFrame + storedFrame);
}

int64_t VideoKeyframeTab::keyframeFrameFromInspectorDisplay(const TimelineClip& clip, int64_t displayedFrame) const
{
    return showClipRelativeKeyframes() ? displayedFrame : (displayedFrame - clip.startFrame);
}

qreal VideoKeyframeTab::inspectorScaleWithMirror(qreal magnitude, bool mirrored) const
{
    const qreal sanitized = sanitizeScaleValue(std::abs(magnitude));
    return mirrored ? -sanitized : sanitized;
}

void VideoKeyframeTab::syncScaleSpinPair(QDoubleSpinBox* changedSpin, QDoubleSpinBox* otherSpin)
{
    if (m_syncingScaleControls || !m_widgets.lockVideoScaleCheckBox || !m_widgets.lockVideoScaleCheckBox->isChecked() ||
        !changedSpin || !otherSpin) {
        return;
    }
    m_syncingScaleControls = true;
    otherSpin->setValue(std::abs(changedSpin->value()));
    m_syncingScaleControls = false;
}

VideoKeyframeTab::TransformKeyframeDisplay VideoKeyframeTab::keyframeForInspectorDisplay(
    const TimelineClip& clip, const TimelineClip::TransformKeyframe& keyframe) const
{
    if (showClipRelativeKeyframes()) {
        TransformKeyframeDisplay displayed;
        displayed.frame = keyframe.frame;
        displayed.translationX = keyframe.translationX;
        displayed.translationY = keyframe.translationY;
        displayed.rotation = keyframe.rotation;
        displayed.scaleX = keyframe.scaleX;
        displayed.scaleY = keyframe.scaleY;
        displayed.rotationX = keyframe.rotationX;
        displayed.rotationY = keyframe.rotationY;
        displayed.rotationZ = keyframe.rotationZ;
        displayed.depth = keyframe.depth;
        displayed.scale3D = keyframe.scale3D;
        displayed.warpX = keyframe.warpX;
        displayed.warpY = keyframe.warpY;
        displayed.warpPerspective = keyframe.warpPerspective;
        displayed.surfaceMode = keyframe.surfaceMode;
        displayed.surfaceAmount = keyframe.surfaceAmount;
        displayed.surfaceRadius = keyframe.surfaceRadius;
        displayed.surfacePhase = keyframe.surfacePhase;
        displayed.surfaceSegments = keyframe.surfaceSegments;
        displayed.maskRepeatDeltaX = keyframe.maskRepeatDeltaX;
        displayed.maskRepeatDeltaY = keyframe.maskRepeatDeltaY;
        displayed.linearInterpolation = keyframe.linearInterpolation;
        displayed.interpolationMode = keyframe.interpolationMode;
        return displayed;
    }
    
    TransformKeyframeDisplay displayed;
    displayed.frame = clip.startFrame + keyframe.frame;
    displayed.translationX = clip.baseTranslationX + keyframe.translationX;
    displayed.translationY = clip.baseTranslationY + keyframe.translationY;
    displayed.rotation = clip.baseRotation + keyframe.rotation;
    displayed.scaleX = sanitizeScaleValue(clip.baseScaleX) * sanitizeScaleValue(keyframe.scaleX);
    displayed.scaleY = sanitizeScaleValue(clip.baseScaleY) * sanitizeScaleValue(keyframe.scaleY);
    displayed.rotationX = keyframe.rotationX;
    displayed.rotationY = keyframe.rotationY;
    displayed.rotationZ = keyframe.rotationZ;
    displayed.depth = keyframe.depth;
    displayed.scale3D = keyframe.scale3D;
    displayed.warpX = keyframe.warpX;
    displayed.warpY = keyframe.warpY;
    displayed.warpPerspective = keyframe.warpPerspective;
    displayed.surfaceMode = keyframe.surfaceMode;
    displayed.surfaceAmount = keyframe.surfaceAmount;
    displayed.surfaceRadius = keyframe.surfaceRadius;
    displayed.surfacePhase = keyframe.surfacePhase;
    displayed.surfaceSegments = keyframe.surfaceSegments;
    displayed.maskRepeatDeltaX = clip.maskRepeatDeltaX + keyframe.maskRepeatDeltaX;
    displayed.maskRepeatDeltaY = clip.maskRepeatDeltaY + keyframe.maskRepeatDeltaY;
    displayed.linearInterpolation = keyframe.linearInterpolation;
    displayed.interpolationMode = keyframe.interpolationMode;
    return displayed;
}

TimelineClip::TransformKeyframe VideoKeyframeTab::keyframeFromInspectorDisplay(
    const TimelineClip& clip, const TransformKeyframeDisplay& displayed) const
{
    if (showClipRelativeKeyframes()) {
        TimelineClip::TransformKeyframe stored;
        stored.frame = displayed.frame;
        stored.translationX = displayed.translationX;
        stored.translationY = displayed.translationY;
        stored.rotation = displayed.rotation;
        stored.scaleX = displayed.scaleX;
        stored.scaleY = displayed.scaleY;
        stored.rotationX = displayed.rotationX;
        stored.rotationY = displayed.rotationY;
        stored.rotationZ = displayed.rotationZ;
        stored.depth = displayed.depth;
        stored.scale3D = displayed.scale3D;
        stored.warpX = displayed.warpX;
        stored.warpY = displayed.warpY;
        stored.warpPerspective = displayed.warpPerspective;
        stored.surfaceMode = displayed.surfaceMode;
        stored.surfaceAmount = displayed.surfaceAmount;
        stored.surfaceRadius = displayed.surfaceRadius;
        stored.surfacePhase = displayed.surfacePhase;
        stored.surfaceSegments = displayed.surfaceSegments;
        stored.maskRepeatDeltaX = displayed.maskRepeatDeltaX;
        stored.maskRepeatDeltaY = displayed.maskRepeatDeltaY;
        stored.linearInterpolation = displayed.linearInterpolation;
        stored.interpolationMode = displayed.interpolationMode;
        return stored;
    }
    
    TimelineClip::TransformKeyframe stored;
    stored.frame = displayed.frame - clip.startFrame;
    stored.translationX = displayed.translationX - clip.baseTranslationX;
    stored.translationY = displayed.translationY - clip.baseTranslationY;
    stored.rotation = displayed.rotation - clip.baseRotation;
    stored.scaleX = sanitizeScaleValue(displayed.scaleX / sanitizeScaleValue(clip.baseScaleX));
    stored.scaleY = sanitizeScaleValue(displayed.scaleY / sanitizeScaleValue(clip.baseScaleY));
    stored.rotationX = displayed.rotationX;
    stored.rotationY = displayed.rotationY;
    stored.rotationZ = displayed.rotationZ;
    stored.depth = displayed.depth;
    stored.scale3D = displayed.scale3D;
    stored.warpX = displayed.warpX;
    stored.warpY = displayed.warpY;
    stored.warpPerspective = displayed.warpPerspective;
    stored.surfaceMode = displayed.surfaceMode;
    stored.surfaceAmount = displayed.surfaceAmount;
    stored.surfaceRadius = displayed.surfaceRadius;
    stored.surfacePhase = displayed.surfacePhase;
    stored.surfaceSegments = displayed.surfaceSegments;
    stored.maskRepeatDeltaX = displayed.maskRepeatDeltaX - clip.maskRepeatDeltaX;
    stored.maskRepeatDeltaY = displayed.maskRepeatDeltaY - clip.maskRepeatDeltaY;
    stored.linearInterpolation = displayed.linearInterpolation;
    stored.interpolationMode = displayed.interpolationMode;
    return stored;
}

QString VideoKeyframeTab::videoInterpolationLabel(bool linearInterpolation, const QString& interpolationMode) const
{
    const QString normalized = interpolationMode.trimmed().toLower().replace(QLatin1Char(' '), QLatin1Char('_'));
    if (!linearInterpolation || normalized == QStringLiteral("step") ||
        normalized == QStringLiteral("hold")) {
        return QStringLiteral("Step");
    }
    if (normalized == QStringLiteral("perspective_linear") ||
        normalized == QStringLiteral("perspective") ||
        normalized == QStringLiteral("parallax_linear") ||
        normalized == QStringLiteral("depth_linear")) {
        return QStringLiteral("Perspective Linear");
    }
    if (normalized == QStringLiteral("power_law") ||
        normalized == QStringLiteral("power") ||
        normalized == QStringLiteral("power_ease") ||
        normalized == QStringLiteral("logarithmic") ||
        normalized == QStringLiteral("logarithmic_ease") ||
        normalized == QStringLiteral("log")) {
        return QStringLiteral("Power Law");
    }
    return QStringLiteral("Linear");
}

QString VideoKeyframeTab::nextVideoInterpolationLabel(const QString& text) const
{
    bool linearInterpolation = true;
    QString interpolationMode = QStringLiteral("linear");
    if (!parseVideoInterpolationText(text, &linearInterpolation, &interpolationMode)) {
        linearInterpolation = true;
        interpolationMode = QStringLiteral("linear");
    }
    if (!linearInterpolation) {
        return QStringLiteral("Linear");
    }
    if (interpolationMode == QStringLiteral("perspective_linear")) {
        return QStringLiteral("Power Law");
    }
    return interpolationMode == QStringLiteral("power_law")
               ? QStringLiteral("Step")
               : QStringLiteral("Perspective Linear");
}

bool VideoKeyframeTab::parseVideoInterpolationText(const QString& text,
                                                   bool* linearInterpolationOut,
                                                   QString* interpolationModeOut) const
{
    const QString normalized = text.trimmed().toLower().replace(QLatin1Char(' '), QLatin1Char('_'));
    if (normalized.isEmpty() || normalized == QStringLiteral("step")) {
        *linearInterpolationOut = false;
        if (interpolationModeOut) *interpolationModeOut = QStringLiteral("step");
        return true;
    }
    if (normalized == QStringLiteral("linear") || normalized == QStringLiteral("smooth")) {
        *linearInterpolationOut = true;
        if (interpolationModeOut) *interpolationModeOut = QStringLiteral("linear");
        return true;
    }
    if (normalized == QStringLiteral("perspective_linear") ||
        normalized == QStringLiteral("perspective") ||
        normalized == QStringLiteral("parallax_linear") ||
        normalized == QStringLiteral("depth_linear")) {
        *linearInterpolationOut = true;
        if (interpolationModeOut) *interpolationModeOut = QStringLiteral("perspective_linear");
        return true;
    }
    if (normalized == QStringLiteral("power_law") ||
        normalized == QStringLiteral("power") ||
        normalized == QStringLiteral("power_ease") ||
        normalized == QStringLiteral("logarithmic") ||
        normalized == QStringLiteral("logarithmic_ease") ||
        normalized == QStringLiteral("log")) {
        *linearInterpolationOut = true;
        if (interpolationModeOut) *interpolationModeOut = QStringLiteral("power_law");
        return true;
    }
    return false;
}

int VideoKeyframeTab::selectedKeyframeIndex(const TimelineClip& clip) const
{
    for (int i = 0; i < clip.transformKeyframes.size(); ++i) {
        if (clip.transformKeyframes[i].frame == m_selectedKeyframeFrame) {
            return i;
        }
    }
    return -1;
}

QList<int64_t> VideoKeyframeTab::selectedKeyframeFramesForClip(const TimelineClip& clip) const
{
    QList<int64_t> frames;
    for (const TimelineClip::TransformKeyframe& keyframe : clip.transformKeyframes) {
        if (m_selectedKeyframeFrames.contains(keyframe.frame)) {
            frames.push_back(keyframe.frame);
        }
    }
    return frames;
}

int VideoKeyframeTab::nearestKeyframeIndex(const TimelineClip& clip) const
{
    if (!m_deps.getSelectedClip() || clip.transformKeyframes.isEmpty()) {
        return -1;
    }
    const int64_t localFrame = qBound<int64_t>(0,
                                               m_deps.getCurrentTimelineFrame() - clip.startFrame,
                                               qMax<int64_t>(0, clip.durationFrames - 1));
    int nearestIndex = 0;
    int64_t nearestDistance = std::numeric_limits<int64_t>::max();
    for (int i = 0; i < clip.transformKeyframes.size(); ++i) {
        const int64_t distance = std::abs(clip.transformKeyframes[i].frame - localFrame);
        if (distance < nearestDistance) {
            nearestDistance = distance;
            nearestIndex = i;
        }
    }
    return nearestIndex;
}

bool VideoKeyframeTab::hasRemovableKeyframeSelection(const TimelineClip& clip) const
{
    for (const int64_t frame : selectedKeyframeFramesForClip(clip)) {
        if (frame > 0) {
            return true;
        }
    }
    return false;
}

VideoKeyframeTab::TransformKeyframeDisplay VideoKeyframeTab::evaluateDisplayedTransform(const TimelineClip& clip, int64_t localFrame) const
{
    TransformKeyframeDisplay result;
    const TimelineClip::TransformKeyframe evaluated =
        evaluateClipTransformAtFrame(clip, clip.startFrame + qBound<int64_t>(0, localFrame, qMax<int64_t>(0, clip.durationFrames - 1)));
    result.translationX = evaluated.translationX;
    result.translationY = evaluated.translationY;
    result.rotation = evaluated.rotation;
    result.scaleX = evaluated.scaleX;
    result.scaleY = evaluated.scaleY;
    result.rotationX = evaluated.rotationX;
    result.rotationY = evaluated.rotationY;
    result.rotationZ = evaluated.rotationZ;
    result.depth = evaluated.depth;
    result.scale3D = evaluated.scale3D;
    result.warpX = evaluated.warpX;
    result.warpY = evaluated.warpY;
    result.warpPerspective = evaluated.warpPerspective;
    result.surfaceMode = evaluated.surfaceMode;
    result.surfaceAmount = evaluated.surfaceAmount;
    result.surfaceRadius = evaluated.surfaceRadius;
    result.surfacePhase = evaluated.surfacePhase;
    result.surfaceSegments = evaluated.surfaceSegments;
    result.maskRepeatDeltaX = evaluated.maskRepeatDeltaX;
    result.maskRepeatDeltaY = evaluated.maskRepeatDeltaY;
    result.linearInterpolation = evaluated.linearInterpolation;
    result.interpolationMode = evaluated.interpolationMode;
    return result;
}

void VideoKeyframeTab::updateSpinBoxesFromKeyframe(const TransformKeyframeDisplay& keyframe)
{
    QSignalBlocker txBlock(m_widgets.videoTranslationXSpin);
    QSignalBlocker tyBlock(m_widgets.videoTranslationYSpin);
    QSignalBlocker rotBlock(m_widgets.videoRotationSpin);
    QSignalBlocker sxBlock(m_widgets.videoScaleXSpin);
    QSignalBlocker syBlock(m_widgets.videoScaleYSpin);
    QSignalBlocker rxBlock(m_widgets.titleRotationXSpin);
    QSignalBlocker ryBlock(m_widgets.titleRotationYSpin);
    QSignalBlocker rzBlock(m_widgets.titleRotationZSpin);
    QSignalBlocker depthBlock(m_widgets.titleDepthSpin);
    QSignalBlocker scale3DBlock(m_widgets.title3DScaleSpin);
    QSignalBlocker warpXBlock(m_widgets.titleWarpXSpin);
    QSignalBlocker warpYBlock(m_widgets.titleWarpYSpin);
    QSignalBlocker warpPBlock(m_widgets.titleWarpPerspectiveSpin);
    QSignalBlocker surfaceModeBlock(m_widgets.surfaceWarpModeCombo);
    QSignalBlocker surfaceAmountBlock(m_widgets.surfaceWarpAmountSpin);
    QSignalBlocker surfaceRadiusBlock(m_widgets.surfaceWarpRadiusSpin);
    QSignalBlocker surfacePhaseBlock(m_widgets.surfaceWarpPhaseSpin);
    QSignalBlocker surfaceSegmentsBlock(m_widgets.surfaceWarpSegmentsSpin);
    QSignalBlocker enabledBlock(m_widgets.title3DTransformCheckBox);

    m_widgets.videoTranslationXSpin->setValue(keyframe.translationX);
    m_widgets.videoTranslationYSpin->setValue(keyframe.translationY);
    m_widgets.videoRotationSpin->setValue(keyframe.rotation);
    m_widgets.videoScaleXSpin->setValue(std::abs(keyframe.scaleX));
    m_widgets.videoScaleYSpin->setValue(std::abs(keyframe.scaleY));
    if (m_widgets.titleRotationXSpin) m_widgets.titleRotationXSpin->setValue(keyframe.rotationX);
    if (m_widgets.titleRotationYSpin) m_widgets.titleRotationYSpin->setValue(keyframe.rotationY);
    if (m_widgets.titleRotationZSpin) m_widgets.titleRotationZSpin->setValue(keyframe.rotationZ);
    if (m_widgets.titleDepthSpin) m_widgets.titleDepthSpin->setValue(keyframe.depth);
    if (m_widgets.title3DScaleSpin) m_widgets.title3DScaleSpin->setValue(keyframe.scale3D);
    if (m_widgets.titleWarpXSpin) m_widgets.titleWarpXSpin->setValue(keyframe.warpX);
    if (m_widgets.titleWarpYSpin) m_widgets.titleWarpYSpin->setValue(keyframe.warpY);
    if (m_widgets.titleWarpPerspectiveSpin) m_widgets.titleWarpPerspectiveSpin->setValue(keyframe.warpPerspective);
    if (m_widgets.surfaceWarpModeCombo) {
        const QString mode = keyframe.surfaceMode.trimmed().isEmpty()
            ? QStringLiteral("flat")
            : keyframe.surfaceMode.trimmed().toLower();
        const int index = m_widgets.surfaceWarpModeCombo->findData(mode);
        m_widgets.surfaceWarpModeCombo->setCurrentIndex(index >= 0 ? index : 0);
    }
    if (m_widgets.surfaceWarpAmountSpin) m_widgets.surfaceWarpAmountSpin->setValue(keyframe.surfaceAmount);
    if (m_widgets.surfaceWarpRadiusSpin) m_widgets.surfaceWarpRadiusSpin->setValue(keyframe.surfaceRadius);
    if (m_widgets.surfaceWarpPhaseSpin) m_widgets.surfaceWarpPhaseSpin->setValue(keyframe.surfacePhase);
    if (m_widgets.surfaceWarpSegmentsSpin) m_widgets.surfaceWarpSegmentsSpin->setValue(keyframe.surfaceSegments);
    if (m_widgets.title3DTransformCheckBox) {
        const bool enabled =
            std::abs(keyframe.rotationX) > 0.001 ||
            std::abs(keyframe.rotationY) > 0.001 ||
            std::abs(keyframe.rotationZ) > 0.001 ||
            std::abs(keyframe.depth) > 0.001 ||
            std::abs(keyframe.scale3D - 1.0) > 0.001 ||
            std::abs(keyframe.warpX) > 0.001 ||
            std::abs(keyframe.warpY) > 0.001 ||
            std::abs(keyframe.warpPerspective) > 0.001 ||
            (keyframe.surfaceMode.trimmed().toLower() != QStringLiteral("flat") &&
             std::abs(keyframe.surfaceAmount) > 0.001);
        m_widgets.title3DTransformCheckBox->setChecked(enabled);
    }
}

void VideoKeyframeTab::connectTitle3DControls()
{
    auto connectSpin = [this](QDoubleSpinBox* spin) {
        if (!spin) return;
        connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged),
                this, [this](double) {
                    if (!m_updating) applyKeyframeFromInspector(false);
                });
        connect(spin, &QDoubleSpinBox::editingFinished,
                this, [this]() {
                    if (!m_updating) applyKeyframeFromInspector(true);
                });
    };
    connectSpin(m_widgets.titleRotationXSpin);
    connectSpin(m_widgets.titleRotationYSpin);
    connectSpin(m_widgets.titleRotationZSpin);
    connectSpin(m_widgets.titleDepthSpin);
    connectSpin(m_widgets.title3DScaleSpin);
    connectSpin(m_widgets.titleWarpXSpin);
    connectSpin(m_widgets.titleWarpYSpin);
    connectSpin(m_widgets.titleWarpPerspectiveSpin);
    connectSpin(m_widgets.surfaceWarpAmountSpin);
    connectSpin(m_widgets.surfaceWarpRadiusSpin);
    connectSpin(m_widgets.surfaceWarpPhaseSpin);
    connectSpin(m_widgets.surfaceWarpSegmentsSpin);
    if (m_widgets.surfaceWarpModeCombo) {
        connect(m_widgets.surfaceWarpModeCombo, &QComboBox::currentIndexChanged,
                this, [this](int) {
                    if (!m_updating) applyKeyframeFromInspector(true);
                });
    }
}

void VideoKeyframeTab::updateMirrorCheckboxesFromScale(double scaleX, double scaleY)
{
    QSignalBlocker mirrorHBlock(m_widgets.mirrorHorizontalCheckBox);
    QSignalBlocker mirrorVBlock(m_widgets.mirrorVerticalCheckBox);
    
    m_widgets.mirrorHorizontalCheckBox->setChecked(scaleX < 0.0);
    m_widgets.mirrorVerticalCheckBox->setChecked(scaleY < 0.0);
}

void VideoKeyframeTab::populateTable(const TimelineClip& clip)
{
    QList<int64_t> frames;
    if (clip.transformKeyframes.isEmpty()) {
        frames.push_back(0);
    } else {
        frames.reserve(clip.transformKeyframes.size());
        for (const TimelineClip::TransformKeyframe& keyframe : clip.transformKeyframes) {
            frames.push_back(keyframe.frame);
        }
        std::sort(frames.begin(), frames.end());
    }

    m_widgets.videoKeyframeTable->setRowCount(frames.size());
    
    for (int row = 0; row < frames.size(); ++row) {
        const int64_t frame = frames[row];
        TransformKeyframeDisplay displayedFrame;
        
        if (clip.transformKeyframes.isEmpty()) {
            displayedFrame = evaluateDisplayedTransform(clip, clip.startFrame);
            displayedFrame.frame = 0;
        } else {
            for (const TimelineClip::TransformKeyframe& keyframe : clip.transformKeyframes) {
                if (keyframe.frame == frame) {
                    displayedFrame = keyframeForInspectorDisplay(clip, keyframe);
                    break;
                }
            }
        }

        const QStringList rowValues = {
            QString::number(frame),
            QString::number(displayedFrame.translationX, 'f', 3),
            QString::number(displayedFrame.translationY, 'f', 3),
            QString::number(displayedFrame.rotation, 'f', 3),
            QString::number(displayedFrame.scaleX, 'f', 3),
            QString::number(displayedFrame.scaleY, 'f', 3),
            QString::number(displayedFrame.maskRepeatDeltaX, 'f', 3),
            QString::number(displayedFrame.maskRepeatDeltaY, 'f', 3),
            videoInterpolationLabel(displayedFrame.linearInterpolation,
                                    displayedFrame.interpolationMode)};

        for (int column = 0; column < rowValues.size(); ++column) {
            auto* item = new QTableWidgetItem(rowValues[column]);
            item->setData(Qt::UserRole, QVariant::fromValue(static_cast<qint64>(frame)));
            if (clip.transformKeyframes.isEmpty()) {
                item->setToolTip(QStringLiteral("Base transform (no stored keyframes yet)"));
            }
            m_widgets.videoKeyframeTable->setItem(row, column, item);
        }
    }
}

void VideoKeyframeTab::refresh()
{
    if (!m_widgets.videoKeyframeTable || !m_widgets.keyframesInspectorClipLabel || 
        !m_widgets.keyframesInspectorDetailsLabel) {
        return;
    }
    
    // (Removed early return to ensure the UI updates to reflect truth when a row is modified)

    const TimelineClip* clip = m_deps.getSelectedClip();
    m_updating = true;

    QSignalBlocker tableBlocker(m_widgets.videoKeyframeTable);
    QSignalBlocker txBlocker(m_widgets.videoTranslationXSpin);
    QSignalBlocker tyBlocker(m_widgets.videoTranslationYSpin);
    QSignalBlocker rotBlocker(m_widgets.videoRotationSpin);
    QSignalBlocker sxBlocker(m_widgets.videoScaleXSpin);
    QSignalBlocker syBlocker(m_widgets.videoScaleYSpin);
    QSignalBlocker interpBlocker(m_widgets.videoInterpolationCombo);
    QSignalBlocker mirrorHBlocker(m_widgets.mirrorHorizontalCheckBox);
    QSignalBlocker mirrorVBlocker(m_widgets.mirrorVerticalCheckBox);
    QSignalBlocker sourceLockBlocker(m_widgets.sourceTransformLockCheckBox);
    QSignalBlocker skipAwareBlocker(m_widgets.keyframeSkipAwareTimingCheckBox);

    m_widgets.videoKeyframeTable->clearContents();
    m_widgets.videoKeyframeTable->setRowCount(0);

    if (!clip || !m_deps.clipHasVisuals(*clip)) {
        m_widgets.keyframesInspectorClipLabel->setText(QStringLiteral("No visual clip selected"));
        m_widgets.keyframesInspectorDetailsLabel->setText(
            QStringLiteral("Select a visual clip to inspect its keyframes."));
        m_widgets.videoTranslationXSpin->setValue(0.0);
        m_widgets.videoTranslationYSpin->setValue(0.0);
        m_widgets.videoRotationSpin->setValue(0.0);
        m_widgets.videoScaleXSpin->setValue(1.0);
        m_widgets.videoScaleYSpin->setValue(1.0);
        m_widgets.videoInterpolationCombo->setCurrentIndex(1);
        m_widgets.mirrorHorizontalCheckBox->setChecked(false);
        m_widgets.mirrorVerticalCheckBox->setChecked(false);
        if (m_widgets.keyframeSkipAwareTimingCheckBox) {
            m_widgets.keyframeSkipAwareTimingCheckBox->setChecked(false);
        }
        if (m_widgets.sourceTransformLockCheckBox) {
            m_widgets.sourceTransformLockCheckBox->setChecked(false);
            m_widgets.sourceTransformLockCheckBox->setEnabled(false);
        }
        if (m_widgets.centerTransformXButton) {
            m_widgets.centerTransformXButton->setEnabled(false);
        }
        if (m_widgets.centerTransformYButton) {
            m_widgets.centerTransformYButton->setEnabled(false);
        }
        m_selectedKeyframeFrame = -1;
        m_selectedKeyframeFrames.clear();
        m_updating = false;
        return;
    }
    const bool generatedTitleChild =
        clip->mediaType == ClipMediaType::Title && clip->clipRole == ClipRole::SpeakerTitle;
    const QString sourcePath = QDir::toNativeSeparators(m_deps.getClipFilePath(*clip));
    const QString sourceLabel = QStringLiteral("%1 | %2")
                                    .arg(clipMediaTypeLabel(clip->mediaType),
                                         mediaSourceKindLabel(clip->sourceKind));
    m_widgets.keyframesInspectorClipLabel->setText(QStringLiteral("%1\n%2").arg(clip->label, sourceLabel));

    populateTable(*clip);

    if (m_selectedKeyframeFrame < 0) {
        const int selectedIndex = clip->transformKeyframes.isEmpty() ? 0 : nearestKeyframeIndex(*clip);
        m_selectedKeyframeFrame = selectedIndex >= 0 && selectedIndex < clip->transformKeyframes.size()
                                     ? clip->transformKeyframes[selectedIndex].frame
                                     : 0;
        m_selectedKeyframeFrames = {m_selectedKeyframeFrame};
    } else if (m_selectedKeyframeFrames.isEmpty()) {
        m_selectedKeyframeFrames = {m_selectedKeyframeFrame};
    }

    m_suppressSyncForTimelineFrame = -1;

    TransformKeyframeDisplay displayed;
    if (clip->transformKeyframes.isEmpty()) {
        displayed = evaluateDisplayedTransform(*clip, calculateLocalFrame(clip));
        displayed.frame = 0;
    } else {
        int selectedIndex = selectedKeyframeIndex(*clip);
        if (selectedIndex < 0) {
            selectedIndex = nearestKeyframeIndex(*clip);
        }
        if (selectedIndex < 0) {
            selectedIndex = 0;
        }
        displayed = keyframeForInspectorDisplay(*clip, clip->transformKeyframes[selectedIndex]);
    }

    updateSpinBoxesFromKeyframe(displayed);
    updateMirrorCheckboxesFromScale(displayed.scaleX, displayed.scaleY);
    const QString interpolationLabel =
        videoInterpolationLabel(displayed.linearInterpolation, displayed.interpolationMode);
    const int interpolationIndex = m_widgets.videoInterpolationCombo->findText(interpolationLabel);
    m_widgets.videoInterpolationCombo->setCurrentIndex(
        interpolationIndex >= 0 ? interpolationIndex : 1);
    if (m_widgets.keyframeSkipAwareTimingCheckBox) {
        m_widgets.keyframeSkipAwareTimingCheckBox->setChecked(clip->transformSkipAwareTiming);
    }
    if (m_widgets.sourceTransformLockCheckBox) {
        const bool hasLinkedSource = !clip->linkedSourceClipId.trimmed().isEmpty();
        const bool canLockToSourceTransform =
            hasLinkedSource && clip->clipRole != ClipRole::TranscriptSubtitle;
        m_widgets.sourceTransformLockCheckBox->setEnabled(canLockToSourceTransform);
        m_widgets.sourceTransformLockCheckBox->setChecked(
            canLockToSourceTransform && clip->sourceTransformLocked);
    }
    const bool canEditTransform = !transformTabShouldTreatTitleAsReadOnly(*clip);
    if (m_widgets.centerTransformXButton) {
        m_widgets.centerTransformXButton->setEnabled(canEditTransform);
    }
    if (m_widgets.centerTransformYButton) {
        m_widgets.centerTransformYButton->setEnabled(canEditTransform);
    }

    editor::restoreSelectionByFrameRole(m_widgets.videoKeyframeTable, m_selectedKeyframeFrames);

    const QString keyframeSummary =
        generatedTitleChild
            ? QStringLiteral("Generated transcript speaker title: edit generation settings on the transcript/source, not this child clip")
            : (clip->transformKeyframes.isEmpty()
                   ? QStringLiteral("Using base transform only")
                   : QStringLiteral("%1 stored transform keyframe%2")
                         .arg(clip->transformKeyframes.size())
                         .arg(clip->transformKeyframes.size() == 1 ? QString() : QStringLiteral("s")));
    m_widgets.keyframesInspectorDetailsLabel->setText(
        QStringLiteral("%1\nSource: %2")
            .arg(keyframeSummary, sourcePath));
    m_widgets.keyframesInspectorDetailsLabel->setToolTip(sourcePath);
    m_updating = false;
    syncTableToPlayhead();
}

void VideoKeyframeTab::applyKeyframeFromInspector(bool pushHistory)
{
    if (m_updating || !m_deps.getSelectedClip()) {
        return;
    }

    const QString clipId = m_deps.getSelectedClipId();
    if (clipId.isEmpty() || m_selectedKeyframeFrame < 0) {
        return;
    }
    if (const TimelineClip* selected = m_deps.getSelectedClip();
        selected && transformTabShouldTreatTitleAsReadOnly(*selected)) {
        return;
    }

    const bool updated = m_deps.updateClipById(clipId, [this](TimelineClip& clip) {
        const int index = selectedKeyframeIndex(clip);
        TimelineClip::TransformKeyframe keyframe =
            index >= 0
                ? clip.transformKeyframes[index]
                : evaluateClipTransformAtFrame(
                      clip,
                      clip.startFrame +
                          qBound<int64_t>(0,
                                          m_selectedKeyframeFrame,
                                          qMax<int64_t>(0, clip.durationFrames - 1)));
        keyframe.frame = qBound<int64_t>(
            0,
            m_selectedKeyframeFrame,
            qMax<int64_t>(0, clip.durationFrames - 1));
        TransformKeyframeDisplay displayed = keyframeForInspectorDisplay(clip, keyframe);
        
        displayed.translationX = m_widgets.videoTranslationXSpin->value();
        displayed.translationY = m_widgets.videoTranslationYSpin->value();
        displayed.rotation = m_widgets.videoRotationSpin->value();
        displayed.scaleX = inspectorScaleWithMirror(m_widgets.videoScaleXSpin->value(),
                                                    m_widgets.mirrorHorizontalCheckBox && m_widgets.mirrorHorizontalCheckBox->isChecked());
        displayed.scaleY = inspectorScaleWithMirror(m_widgets.videoScaleYSpin->value(),
                                                    m_widgets.mirrorVerticalCheckBox && m_widgets.mirrorVerticalCheckBox->isChecked());
        if (m_widgets.titleRotationXSpin) displayed.rotationX = m_widgets.titleRotationXSpin->value();
        if (m_widgets.titleRotationYSpin) displayed.rotationY = m_widgets.titleRotationYSpin->value();
        if (m_widgets.titleRotationZSpin) displayed.rotationZ = m_widgets.titleRotationZSpin->value();
        if (m_widgets.titleDepthSpin) displayed.depth = m_widgets.titleDepthSpin->value();
        if (m_widgets.title3DScaleSpin) displayed.scale3D = m_widgets.title3DScaleSpin->value();
        if (m_widgets.titleWarpXSpin) displayed.warpX = m_widgets.titleWarpXSpin->value();
        if (m_widgets.titleWarpYSpin) displayed.warpY = m_widgets.titleWarpYSpin->value();
        if (m_widgets.titleWarpPerspectiveSpin) displayed.warpPerspective = m_widgets.titleWarpPerspectiveSpin->value();
        if (m_widgets.surfaceWarpModeCombo) {
            displayed.surfaceMode = m_widgets.surfaceWarpModeCombo->currentData().toString();
        }
        if (m_widgets.surfaceWarpAmountSpin) displayed.surfaceAmount = m_widgets.surfaceWarpAmountSpin->value();
        if (m_widgets.surfaceWarpRadiusSpin) displayed.surfaceRadius = m_widgets.surfaceWarpRadiusSpin->value();
        if (m_widgets.surfaceWarpPhaseSpin) displayed.surfacePhase = m_widgets.surfaceWarpPhaseSpin->value();
        if (m_widgets.surfaceWarpSegmentsSpin) displayed.surfaceSegments = m_widgets.surfaceWarpSegmentsSpin->value();
        
        const TimelineClip::TransformKeyframe stored = keyframeFromInspectorDisplay(clip, displayed);
        TimelineClip::TransformKeyframe updatedKeyframe = stored;
        if (!parseVideoInterpolationText(m_widgets.videoInterpolationCombo->currentText(),
                                         &updatedKeyframe.linearInterpolation,
                                         &updatedKeyframe.interpolationMode)) {
            updatedKeyframe.linearInterpolation = true;
            updatedKeyframe.interpolationMode = QStringLiteral("linear");
        }
        if (index >= 0) {
            clip.transformKeyframes[index] = updatedKeyframe;
        } else {
            clip.transformKeyframes.push_back(updatedKeyframe);
        }
        normalizeClipTransformKeyframes(clip);
    });

    if (!updated) {
        return;
    }

    applyPostEditEffects({.pushHistory = pushHistory});
    emit keyframeApplied();
}

void VideoKeyframeTab::upsertKeyframeAtPlayhead()
{
    const TimelineClip* clip = m_deps.getSelectedClip();
    if (!clip || !m_deps.clipHasVisuals(*clip)) {
        return;
    }
    if (transformTabShouldTreatTitleAsReadOnly(*clip)) {
        return;
    }

    const int64_t keyframeFrame = qBound<int64_t>(0,
                                                  m_deps.getCurrentTimelineFrame() - clip->startFrame,
                                                  qMax<int64_t>(0, clip->durationFrames - 1));
    m_selectedKeyframeFrame = keyframeFrame;
    m_selectedKeyframeFrames = {keyframeFrame};

    const bool updated = m_deps.updateClipById(clip->id, [this, keyframeFrame](TimelineClip& editableClip) {
        TransformKeyframeDisplay displayed;
        displayed.frame = keyframeFrame;
        displayed.translationX = m_widgets.videoTranslationXSpin->value();
        displayed.translationY = m_widgets.videoTranslationYSpin->value();
        displayed.rotation = m_widgets.videoRotationSpin->value();
        displayed.scaleX = inspectorScaleWithMirror(
            m_widgets.videoScaleXSpin->value(),
            m_widgets.mirrorHorizontalCheckBox && m_widgets.mirrorHorizontalCheckBox->isChecked());
        displayed.scaleY = inspectorScaleWithMirror(
            m_widgets.videoScaleYSpin->value(),
            m_widgets.mirrorVerticalCheckBox && m_widgets.mirrorVerticalCheckBox->isChecked());
        if (m_widgets.titleRotationXSpin) displayed.rotationX = m_widgets.titleRotationXSpin->value();
        if (m_widgets.titleRotationYSpin) displayed.rotationY = m_widgets.titleRotationYSpin->value();
        if (m_widgets.titleRotationZSpin) displayed.rotationZ = m_widgets.titleRotationZSpin->value();
        if (m_widgets.titleDepthSpin) displayed.depth = m_widgets.titleDepthSpin->value();
        if (m_widgets.title3DScaleSpin) displayed.scale3D = m_widgets.title3DScaleSpin->value();
        if (m_widgets.titleWarpXSpin) displayed.warpX = m_widgets.titleWarpXSpin->value();
        if (m_widgets.titleWarpYSpin) displayed.warpY = m_widgets.titleWarpYSpin->value();
        if (m_widgets.titleWarpPerspectiveSpin) displayed.warpPerspective = m_widgets.titleWarpPerspectiveSpin->value();
        if (m_widgets.surfaceWarpModeCombo) {
            displayed.surfaceMode = m_widgets.surfaceWarpModeCombo->currentData().toString();
        }
        if (m_widgets.surfaceWarpAmountSpin) displayed.surfaceAmount = m_widgets.surfaceWarpAmountSpin->value();
        if (m_widgets.surfaceWarpRadiusSpin) displayed.surfaceRadius = m_widgets.surfaceWarpRadiusSpin->value();
        if (m_widgets.surfaceWarpPhaseSpin) displayed.surfacePhase = m_widgets.surfaceWarpPhaseSpin->value();
        if (m_widgets.surfaceWarpSegmentsSpin) displayed.surfaceSegments = m_widgets.surfaceWarpSegmentsSpin->value();
        const TimelineClip::TransformKeyframe evaluated =
            evaluateClipTransformAtFrame(editableClip, editableClip.startFrame + keyframeFrame);
        displayed.maskRepeatDeltaX = evaluated.maskRepeatDeltaX;
        displayed.maskRepeatDeltaY = evaluated.maskRepeatDeltaY;
        TimelineClip::TransformKeyframe keyframe = keyframeFromInspectorDisplay(editableClip, displayed);
        keyframe.frame = keyframeFrame;
        if (!parseVideoInterpolationText(m_widgets.videoInterpolationCombo->currentText(),
                                         &keyframe.linearInterpolation,
                                         &keyframe.interpolationMode)) {
            keyframe.linearInterpolation = true;
            keyframe.interpolationMode = QStringLiteral("linear");
        }

        upsertStoredTransformKeyframe(editableClip, keyframe);
    });

    if (!updated) {
        return;
    }

    applyPostEditEffects();
    emit keyframeAdded();
}

void VideoKeyframeTab::removeSelectedKeyframes()
{
    if (m_selectedKeyframeFrames.isEmpty()) {
        return;
    }

    const QString clipId = m_deps.getSelectedClipId();
    if (clipId.isEmpty()) {
        return;
    }

    const TimelineClip* selectedClip = m_deps.getSelectedClip();
    if (!selectedClip) {
        return;
    }
    if (transformTabShouldTreatTitleAsReadOnly(*selectedClip)) {
        return;
    }

    QList<int64_t> selectedFrames = selectedKeyframeFramesFromTable(m_widgets.videoKeyframeTable);
    selectedFrames.erase(std::remove_if(selectedFrames.begin(),
                                        selectedFrames.end(),
                                        [](int64_t frame) { return frame <= 0; }),
                         selectedFrames.end());

    if (selectedFrames.isEmpty()) {
        m_deps.refreshInspector();
        return;
    }

    const bool updated = m_deps.updateClipById(clipId, [selectedFrames](TimelineClip& clip) {
        removeStoredTransformKeyframes(clip, selectedFrames);
    });

    if (!updated) {
        return;
    }

    m_selectedKeyframeFrame = 0;
    m_selectedKeyframeFrames = {0};
    applyPostEditEffects();
    emit keyframesRemoved();
}

void VideoKeyframeTab::duplicateSelectedKeyframes(int frameDelta)
{
    if (!m_deps.getSelectedClip() || frameDelta == 0) {
        return;
    }

    const TimelineClip* selectedClip = m_deps.getSelectedClip();
    if (!selectedClip || !m_deps.clipHasVisuals(*selectedClip)) {
        return;
    }
    if (transformTabShouldTreatTitleAsReadOnly(*selectedClip)) {
        return;
    }

    const QList<int64_t> selectedFrames = selectedKeyframeFramesFromTable(m_widgets.videoKeyframeTable);
    if (selectedFrames.isEmpty()) {
        return;
    }

    QSet<int64_t> newFrames;

    const bool updated = m_deps.updateClipById(selectedClip->id, [frameDelta, selectedFrames, &newFrames](TimelineClip& clip) {
        newFrames = duplicateStoredTransformKeyframesByDelta(clip, selectedFrames, frameDelta);
    });

    if (!updated || newFrames.isEmpty()) {
        return;
    }

    m_selectedKeyframeFrames = newFrames;
    m_selectedKeyframeFrame = *std::min_element(newFrames.begin(), newFrames.end());
    applyPostEditEffects();
}

void VideoKeyframeTab::duplicateSelectedKeyframesToFrame(int64_t targetFrame)
{
    if (!m_deps.getSelectedClip()) {
        return;
    }

    const TimelineClip* selectedClip = m_deps.getSelectedClip();
    if (!selectedClip || !m_deps.clipHasVisuals(*selectedClip)) {
        return;
    }
    if (transformTabShouldTreatTitleAsReadOnly(*selectedClip)) {
        return;
    }

    const QList<int64_t> selectedFrames = selectedKeyframeFramesFromTable(m_widgets.videoKeyframeTable);
    if (selectedFrames.isEmpty()) {
        return;
    }

    const int64_t maxFrame = qMax<int64_t>(0, selectedClip->durationFrames - 1);
    const int64_t boundedTarget = qBound<int64_t>(0, targetFrame, maxFrame);

    const bool updated = m_deps.updateClipById(selectedClip->id,
                                               [boundedTarget, selectedFrames](TimelineClip& clip) {
        duplicateStoredTransformKeyframesToFrame(clip, selectedFrames, boundedTarget);
    });

    if (!updated) {
        return;
    }

    m_selectedKeyframeFrames = {boundedTarget};
    m_selectedKeyframeFrame = boundedTarget;
    applyPostEditEffects();
}

bool VideoKeyframeTab::insertInterpolatedKeyframeBetween(int64_t earlierFrame, int64_t laterFrame)
{
    if (!m_deps.getSelectedClip() || earlierFrame < 0 || laterFrame < 0 || laterFrame <= earlierFrame) {
        return false;
    }

    const TimelineClip* selectedClip = m_deps.getSelectedClip();
    if (!selectedClip || !m_deps.clipHasVisuals(*selectedClip)) {
        return false;
    }
    if (transformTabShouldTreatTitleAsReadOnly(*selectedClip)) {
        return false;
    }

    const int64_t midpointFrame = earlierFrame + ((laterFrame - earlierFrame) / 2);
    if (midpointFrame <= earlierFrame || midpointFrame >= laterFrame) {
        return false;
    }

    const int earlierIndex = findTransformKeyframeIndex(*selectedClip, earlierFrame);
    const int laterIndex = findTransformKeyframeIndex(*selectedClip, laterFrame);
    if (earlierIndex < 0 || laterIndex < 0) {
        return false;
    }
    const TimelineClip::TransformKeyframe midpoint = interpolateStoredTransformKeyframe(
        selectedClip->transformKeyframes[earlierIndex],
        selectedClip->transformKeyframes[laterIndex],
        midpointFrame);

    const bool updated = m_deps.updateClipById(selectedClip->id, [midpoint](TimelineClip& clip) {
        upsertStoredTransformKeyframe(clip, midpoint);
    });

    if (!updated) {
        return false;
    }

    m_selectedKeyframeFrame = midpoint.frame;
    m_selectedKeyframeFrames = {midpoint.frame};
    applyPostEditEffects({.pushHistory = false});
    m_deps.seekToTimelineFrame(selectedClip->startFrame + midpoint.frame);
    if (m_deps.pushHistorySnapshot) {
        m_deps.pushHistorySnapshot();
    }
    return true;
}

void VideoKeyframeTab::syncTableToPlayhead()
{
    if (shouldSkipSyncToPlayhead(m_widgets.videoKeyframeTable, m_widgets.keyframesFollowCurrentCheckBox)) {
        return;
    }

    const TimelineClip* clip = m_deps.getSelectedClip();
    if (!clip || !m_deps.clipHasVisuals(*clip) || m_widgets.videoKeyframeTable->rowCount() <= 0) {
        m_widgets.videoKeyframeTable->clearSelection();
        return;
    }

    const int64_t localFrame = calculateLocalFrame(clip);

    int matchingRow = -1;
    int64_t matchingFrame = -1;
    for (int row = 0; row < m_widgets.videoKeyframeTable->rowCount(); ++row) {
        QTableWidgetItem* item = m_widgets.videoKeyframeTable->item(row, 0);
        if (!item) continue;
        const int64_t frame = item->data(Qt::UserRole).toLongLong();
        if (frame <= localFrame && frame >= matchingFrame) {
            matchingFrame = frame;
            matchingRow = row;
        }
    }
    
    if (matchingRow < 0) {
        matchingRow = 0;
    }

    applySyncedRowSelection(m_widgets.videoKeyframeTable,
                            matchingRow,
                            m_widgets.keyframesAutoScrollCheckBox &&
                                m_widgets.keyframesAutoScrollCheckBox->isChecked());
}

void VideoKeyframeTab::promptMultiplySelectedKeyframeScale(bool scaleX)
{
    const TimelineClip* selectedClip = m_deps.getSelectedClip();
    if (!selectedClip || !m_deps.clipHasVisuals(*selectedClip)) {
        QMessageBox::warning(nullptr,
                             QStringLiteral("Multiply Keyframe Scale"),
                             QStringLiteral("Select a visual clip first."));
        return;
    }
    if (transformTabShouldTreatTitleAsReadOnly(*selectedClip)) {
        QMessageBox::warning(nullptr,
                             QStringLiteral("Multiply Keyframe Scale"),
                             QStringLiteral("Generated title clips must be changed from their source settings."));
        return;
    }
    
    if (selectedClip->transformKeyframes.isEmpty()) {
        QMessageBox::warning(nullptr,
                             QStringLiteral("Multiply Keyframe Scale"),
                             QStringLiteral("This clip has no stored keyframes to modify."));
        return;
    }

    bool ok = false;
    const double multiplier = QInputDialog::getDouble(
        nullptr,
        scaleX ? QStringLiteral("Multiply Scale X") : QStringLiteral("Multiply Scale Y"),
        scaleX ? QStringLiteral("Multiply all keyframe Scale X values by:")
               : QStringLiteral("Multiply all keyframe Scale Y values by:"),
        1.0,
        0.001,
        1000.0,
        3,
        &ok);
    
    if (!ok) {
        return;
    }

    const bool updated = m_deps.updateClipById(selectedClip->id, [multiplier, scaleX](TimelineClip& clip) {
        for (TimelineClip::TransformKeyframe& keyframe : clip.transformKeyframes) {
            if (scaleX) {
                keyframe.scaleX *= multiplier;
            } else {
                keyframe.scaleY *= multiplier;
            }
        }
        normalizeClipTransformKeyframes(clip);
    });

    if (!updated) {
        return;
    }

    m_deps.setPreviewTimelineClips();
    refresh();
    m_deps.scheduleSaveState();
    m_deps.pushHistorySnapshot();
}

void VideoKeyframeTab::onTranslationXChanged(double value)
{
    Q_UNUSED(value);
    if (m_updating) return;
    applyKeyframeFromInspector(false);
}

void VideoKeyframeTab::onTranslationYChanged(double value)
{
    Q_UNUSED(value);
    if (m_updating) return;
    applyKeyframeFromInspector(false);
}

void VideoKeyframeTab::onRotationChanged(double value)
{
    Q_UNUSED(value);
    if (m_updating) return;
    applyKeyframeFromInspector(false);
}

void VideoKeyframeTab::onScaleXChanged(double value)
{
    Q_UNUSED(value);
    if (m_updating) return;
    syncScaleSpinPair(m_widgets.videoScaleXSpin, m_widgets.videoScaleYSpin);
    applyKeyframeFromInspector(false);
}

void VideoKeyframeTab::onScaleYChanged(double value)
{
    Q_UNUSED(value);
    if (m_updating) return;
    syncScaleSpinPair(m_widgets.videoScaleYSpin, m_widgets.videoScaleXSpin);
    applyKeyframeFromInspector(false);
}

void VideoKeyframeTab::onTranslationXEditingFinished()
{
    if (m_updating) return;
    applyKeyframeFromInspector(true);
}

void VideoKeyframeTab::onTranslationYEditingFinished()
{
    if (m_updating) return;
    applyKeyframeFromInspector(true);
}

void VideoKeyframeTab::onRotationEditingFinished()
{
    if (m_updating) return;
    applyKeyframeFromInspector(true);
}

void VideoKeyframeTab::onScaleXEditingFinished()
{
    if (m_updating) return;
    applyKeyframeFromInspector(true);
}

void VideoKeyframeTab::onScaleYEditingFinished()
{
    if (m_updating) return;
    applyKeyframeFromInspector(true);
}

void VideoKeyframeTab::onInterpolationChanged(int index)
{
    Q_UNUSED(index);
    if (m_updating) return;
    applyKeyframeFromInspector(true);
}

void VideoKeyframeTab::onMirrorHorizontalToggled(bool checked)
{
    Q_UNUSED(checked);
    if (m_updating) return;
    applyKeyframeFromInspector(true);
}

void VideoKeyframeTab::onMirrorVerticalToggled(bool checked)
{
    Q_UNUSED(checked);
    if (m_updating) return;
    applyKeyframeFromInspector(true);
}

void VideoKeyframeTab::onLockScaleToggled(bool checked)
{
    Q_UNUSED(checked);
    if (m_updating) return;
    m_deps.scheduleSaveState();
}

void VideoKeyframeTab::onSourceTransformLockToggled(bool checked)
{
    if (m_updating) return;
    const QString clipId = m_deps.getSelectedClipId();
    if (clipId.isEmpty()) {
        return;
    }
    if (const TimelineClip* selected = m_deps.getSelectedClip();
        selected && selected->clipRole == ClipRole::TranscriptSubtitle) {
        refresh();
        return;
    }
    const bool updated = m_deps.updateClipById(clipId, [checked](TimelineClip& clip) {
        clip.sourceTransformLocked = checked && !clip.linkedSourceClipId.trimmed().isEmpty();
    });
    if (!updated) {
        return;
    }
    m_deps.setPreviewTimelineClips();
    refresh();
    m_deps.refreshInspector();
    m_deps.scheduleSaveState();
    m_deps.pushHistorySnapshot();
}

void VideoKeyframeTab::onKeyframeSpaceToggled(bool checked)
{
    Q_UNUSED(checked);
    if (m_updating) return;
    refresh();
    m_deps.scheduleSaveState();
}

void VideoKeyframeTab::onSkipAwareTimingToggled(bool checked)
{
    if (m_updating) return;
    const QString clipId = m_deps.getSelectedClipId();
    if (clipId.isEmpty()) {
        return;
    }
    const bool updated = m_deps.updateClipById(clipId, [checked](TimelineClip& clip) {
        clip.transformSkipAwareTiming = checked;
    });
    if (!updated) {
        return;
    }
    m_deps.setPreviewTimelineClips();
    refresh();
    m_deps.refreshInspector();
    m_deps.scheduleSaveState();
    m_deps.pushHistorySnapshot();
}

void VideoKeyframeTab::onAutoScrollToggled(bool checked)
{
    Q_UNUSED(checked);
    if (m_updating) return;
    m_deps.scheduleSaveState();
}

void VideoKeyframeTab::onFollowCurrentToggled(bool checked)
{
    Q_UNUSED(checked);
    if (m_updating) return;
    if (m_widgets.keyframesFollowCurrentCheckBox && m_widgets.keyframesFollowCurrentCheckBox->isChecked()) {
        syncTableToPlayhead();
    }
    m_deps.scheduleSaveState();
}

void VideoKeyframeTab::onAddKeyframeClicked()
{
    upsertKeyframeAtPlayhead();
}

void VideoKeyframeTab::onRemoveKeyframeClicked()
{
    removeSelectedKeyframes();
}

void VideoKeyframeTab::onCenterTransformXClicked()
{
    if (m_updating || !m_widgets.videoTranslationXSpin) return;
    m_widgets.videoTranslationXSpin->setValue(0.0);
    applyKeyframeFromInspector(true);
}

void VideoKeyframeTab::onCenterTransformYClicked()
{
    if (m_updating || !m_widgets.videoTranslationYSpin) return;
    m_widgets.videoTranslationYSpin->setValue(0.0);
    applyKeyframeFromInspector(true);
}

void VideoKeyframeTab::onTableSelectionChanged()
{
    onTableSelectionChangedBase(m_widgets.videoKeyframeTable, &m_deferredSeekTimer, &m_pendingSeekTimelineFrame);
    if (m_updating || m_syncingTableSelection) return;

    const TimelineClip* clip = m_deps.getSelectedClip();
    if (clip && m_selectedKeyframeFrame >= 0) {
        int selectedIndex = selectedKeyframeIndex(*clip);
        if (selectedIndex >= 0) {
            TransformKeyframeDisplay displayed = keyframeForInspectorDisplay(*clip, clip->transformKeyframes[selectedIndex]);
            m_updating = true;
            updateSpinBoxesFromKeyframe(displayed);
            updateMirrorCheckboxesFromScale(displayed.scaleX, displayed.scaleY);
            if (m_widgets.videoInterpolationCombo) {
                const QString label =
                    videoInterpolationLabel(displayed.linearInterpolation, displayed.interpolationMode);
                const int index = m_widgets.videoInterpolationCombo->findText(label);
                m_widgets.videoInterpolationCombo->setCurrentIndex(index >= 0 ? index : 1);
            }
            m_updating = false;
        }
    }
}

void VideoKeyframeTab::onTableItemChanged(QTableWidgetItem* changedItem)
{
    if (m_updating || !changedItem) {
        if (m_deps.onKeyframeItemChanged && changedItem) {
            m_deps.onKeyframeItemChanged(changedItem);
        }
        return;
    }

    const TimelineClip* selectedClip = m_deps.getSelectedClip();
    if (!selectedClip || !m_deps.clipHasVisuals(*selectedClip)) return;
    if (transformTabShouldTreatTitleAsReadOnly(*selectedClip)) {
        refresh();
        return;
    }

    const int row = changedItem->row();
    if (row < 0 || row >= m_widgets.videoKeyframeTable->rowCount()) return;

    auto tableText = [this, row](int column) -> QString {
        QTableWidgetItem* item = m_widgets.videoKeyframeTable->item(row, column);
        return item ? item->text().trimmed() : QString();
    };

    bool ok = false;
    TransformKeyframeDisplay displayed;
    displayed.frame = tableText(0).toLongLong(&ok);
    if (!ok) { refresh(); return; }
    displayed.translationX = tableText(1).toDouble(&ok);
    if (!ok) { refresh(); return; }
    displayed.translationY = tableText(2).toDouble(&ok);
    if (!ok) { refresh(); return; }
    displayed.rotation = tableText(3).toDouble(&ok);
    if (!ok) { refresh(); return; }
    displayed.scaleX = tableText(4).toDouble(&ok);
    if (!ok) { refresh(); return; }
    displayed.scaleY = tableText(5).toDouble(&ok);
    if (!ok) { refresh(); return; }
    displayed.maskRepeatDeltaX = tableText(6).toDouble(&ok);
    if (!ok) { refresh(); return; }
    displayed.maskRepeatDeltaY = tableText(7).toDouble(&ok);
    if (!ok) { refresh(); return; }
    if (!parseVideoInterpolationText(
            tableText(8), &displayed.linearInterpolation, &displayed.interpolationMode)) {
        refresh();
        return;
    }

    displayed.frame = qBound<int64_t>(0, displayed.frame, qMax<int64_t>(0, selectedClip->durationFrames - 1));
    const TimelineClip::TransformKeyframe stored = keyframeFromInspectorDisplay(*selectedClip, displayed);
    const int64_t originalFrame = changedItem->data(Qt::UserRole).toLongLong();

    const bool updated = m_deps.updateClipById(selectedClip->id, [stored, originalFrame](TimelineClip& clip) {
        bool replaced = false;
        for (TimelineClip::TransformKeyframe& existing : clip.transformKeyframes) {
            if (existing.frame == originalFrame) {
                existing = stored;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            clip.transformKeyframes.push_back(stored);
        }
        std::sort(clip.transformKeyframes.begin(), clip.transformKeyframes.end(),
                  [](const TimelineClip::TransformKeyframe& a, const TimelineClip::TransformKeyframe& b) {
                      return a.frame < b.frame;
                  });
        normalizeClipTransformKeyframes(clip);
    });

    if (!updated) {
        refresh();
        return;
    }

    m_selectedKeyframeFrame = stored.frame;
    m_selectedKeyframeFrames = {stored.frame};
    m_deps.setPreviewTimelineClips();
    if (m_deps.onKeyframeItemChanged) {
        m_deps.onKeyframeItemChanged(changedItem);
    }
    refresh();
    m_deps.scheduleSaveState();
    m_deps.pushHistorySnapshot();
}

void VideoKeyframeTab::onTableItemClicked(QTableWidgetItem* item)
{
    if (m_updating || !item) return;
    if (item->column() != 6) return;
    item->setText(nextVideoInterpolationLabel(item->text()));
}

void VideoKeyframeTab::onTableItemDoubleClicked(QTableWidgetItem* item)
{
    Q_UNUSED(item);
    m_deferredSeekTimer.stop();
    m_pendingSeekTimelineFrame = -1;
}

void VideoKeyframeTab::onTableHeaderClicked(int section)
{
    if (section == 4 || section == 5) {
        promptMultiplySelectedKeyframeScale(section == 4);
    }
}

void VideoKeyframeTab::onTableCustomContextMenu(const QPoint& pos)
{
    if (!m_widgets.videoKeyframeTable) return;

    int row = -1;
    QTableWidgetItem* item =
        editor::ensureContextRowSelected(m_widgets.videoKeyframeTable, pos, &row);
    if (!item) return;

    const int64_t anchorFrame = item->data(Qt::UserRole).toLongLong();
    const int64_t previousFrame = editor::rowFrameRole(m_widgets.videoKeyframeTable, row - 1);
    const int64_t nextFrame = editor::rowFrameRole(m_widgets.videoKeyframeTable, row + 1);
    const int64_t localFrame = calculateLocalFrame(m_deps.getSelectedClip());
    
    QMenu menu;
    ContextMenuActions actions = buildStandardContextMenu(menu, m_widgets.videoKeyframeTable, row, m_deps.getSelectedClip());
    
    QAction* chosen = menu.exec(m_widgets.videoKeyframeTable->viewport()->mapToGlobal(pos));
    if (chosen == actions.addAbove && actions.addAbove->isEnabled()) {
        insertInterpolatedKeyframeBetween(previousFrame, anchorFrame);
    } else if (chosen == actions.addBelow && actions.addBelow->isEnabled()) {
        insertInterpolatedKeyframeBetween(anchorFrame, nextFrame);
    } else if (chosen == actions.copyToNext && actions.copyToNext->isEnabled()) {
        m_selectedKeyframeFrame = anchorFrame;
        m_selectedKeyframeFrames = {anchorFrame};
        duplicateSelectedKeyframes(1);
    } else if (chosen == actions.copyToPlayhead && actions.copyToPlayhead->isEnabled()) {
        m_selectedKeyframeFrame = anchorFrame;
        m_selectedKeyframeFrames = {anchorFrame};
        duplicateSelectedKeyframesToFrame(localFrame);
    } else if (chosen == actions.deleteRows && actions.deleteRows->isEnabled()) {
        removeSelectedKeyframes();
    }
}

void VideoKeyframeTab::onFlipHorizontalClicked()
{
    const TimelineClip* clip = m_deps.getSelectedClip();
    if (!clip || !m_deps.clipHasVisuals(*clip)) {
        return;
    }

    // Get current position within the clip
    const int64_t currentLocalFrame = qBound<int64_t>(0,
                                                      m_deps.getCurrentTimelineFrame() - clip->startFrame,
                                                      qMax<int64_t>(0, clip->durationFrames - 1));
    
    // Calculate the end frame one timeline second later.
    static constexpr int64_t kOneSecondFrames = kTimelineFps;
    const int64_t endLocalFrame = qMin<int64_t>(currentLocalFrame + kOneSecondFrames, 
                                                qMax<int64_t>(0, clip->durationFrames - 1));

    // Get current transform values at current position
    const TransformKeyframeDisplay currentTransform = evaluateDisplayedTransform(*clip, currentLocalFrame);

    // Calculate flipped X values (flip across center line means negate translation X and scale X)
    TransformKeyframeDisplay flippedTransform = currentTransform;
    flippedTransform.translationX = -currentTransform.translationX;
    flippedTransform.scaleX = -currentTransform.scaleX;

    const bool updated = m_deps.updateClipById(clip->id, [this, currentLocalFrame, endLocalFrame, 
                                                          &currentTransform, &flippedTransform](TimelineClip& editableClip) {
        // Helper to add or update keyframe
        auto upsertKeyframe = [this, &editableClip](int64_t frame, const TransformKeyframeDisplay& transform) {
            TimelineClip::TransformKeyframe keyframe = keyframeFromInspectorDisplay(editableClip, transform);
            keyframe.frame = frame;
            keyframe.linearInterpolation = true; // Use linear interpolation for smooth flip
            keyframe.interpolationMode = QStringLiteral("linear");

            bool replaced = false;
            for (TimelineClip::TransformKeyframe& existing : editableClip.transformKeyframes) {
                if (existing.frame == frame) {
                    existing = keyframe;
                    replaced = true;
                    break;
                }
            }
            if (!replaced) {
                editableClip.transformKeyframes.push_back(keyframe);
            }
        };

        // Add keyframe at current position with current values
        upsertKeyframe(currentLocalFrame, currentTransform);

        // Add keyframe 1 second later with flipped X values
        upsertKeyframe(endLocalFrame, flippedTransform);

        normalizeClipTransformKeyframes(editableClip);
    });

    if (!updated) {
        return;
    }

    // Select the end keyframe
    m_selectedKeyframeFrame = endLocalFrame;
    m_selectedKeyframeFrames = {endLocalFrame};

    m_deps.setPreviewTimelineClips();
    m_deps.refreshInspector();
    m_deps.scheduleSaveState();
    m_deps.pushHistorySnapshot();
    emit keyframeAdded();
}
