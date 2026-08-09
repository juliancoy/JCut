#include "editor_transform_keyframe_ops.h"

#include "editor_shared_keyframes.h"
#include "editor_shared_media.h"
#include "keyframe_sequence.h"

#include <QtGlobal>

#include <algorithm>

int findTransformKeyframeIndex(const TimelineClip& clip, int64_t frame) {
    return jcut::keyframes::findFrameIndex(clip.transformKeyframes, frame);
}

bool upsertStoredTransformKeyframe(TimelineClip& clip,
                                   const TimelineClip::TransformKeyframe& keyframe) {
    if (!clipHasVisuals(clip)) {
        return false;
    }

    TimelineClip::TransformKeyframe stored = keyframe;
    stored.frame = qBound<int64_t>(
        0, stored.frame, qMax<int64_t>(0, clip.durationFrames - 1));

    jcut::keyframes::upsertByFrame(&clip.transformKeyframes, stored);
    normalizeClipTransformKeyframes(clip);
    return true;
}

bool removeStoredTransformKeyframes(TimelineClip& clip, const QList<int64_t>& frames) {
    if (frames.isEmpty()) {
        return false;
    }

    if (!jcut::keyframes::removeIf(
            &clip.transformKeyframes,
            [&frames](const TimelineClip::TransformKeyframe& keyframe) {
                return frames.contains(keyframe.frame);
            })) {
        return false;
    }
    normalizeClipTransformKeyframes(clip);
    return true;
}

QSet<int64_t> duplicateStoredTransformKeyframesByDelta(TimelineClip& clip,
                                                       const QList<int64_t>& sourceFrames,
                                                       int64_t frameDelta) {
    QSet<int64_t> newFrames;
    if (sourceFrames.isEmpty()) {
        return newFrames;
    }

    const int64_t maxFrame = qMax<int64_t>(0, clip.durationFrames - 1);
    const QVector<TimelineClip::TransformKeyframe> originalKeyframes = clip.transformKeyframes;
    for (const TimelineClip::TransformKeyframe& keyframe : originalKeyframes) {
        if (!sourceFrames.contains(keyframe.frame)) {
            continue;
        }
        TimelineClip::TransformKeyframe duplicate = keyframe;
        duplicate.frame = qBound<int64_t>(0, keyframe.frame + frameDelta, maxFrame);
        upsertStoredTransformKeyframe(clip, duplicate);
        newFrames.insert(duplicate.frame);
    }
    return newFrames;
}

bool duplicateStoredTransformKeyframesToFrame(TimelineClip& clip,
                                              const QList<int64_t>& sourceFrames,
                                              int64_t targetFrame) {
    if (sourceFrames.isEmpty()) {
        return false;
    }

    const int index = findTransformKeyframeIndex(clip, sourceFrames.constFirst());
    if (index < 0) {
        return false;
    }

    TimelineClip::TransformKeyframe duplicate = clip.transformKeyframes[index];
    duplicate.frame = qBound<int64_t>(0, targetFrame, qMax<int64_t>(0, clip.durationFrames - 1));
    return upsertStoredTransformKeyframe(clip, duplicate);
}

TimelineClip::TransformKeyframe interpolateStoredTransformKeyframe(
    const TimelineClip::TransformKeyframe& earlier,
    const TimelineClip::TransformKeyframe& later,
    int64_t targetFrame) {
    const int64_t span = later.frame - earlier.frame;
    const qreal t = span > 0
                        ? static_cast<qreal>(targetFrame - earlier.frame) /
                              static_cast<qreal>(span)
                        : 0.0;

    TimelineClip::TransformKeyframe midpoint;
    midpoint.frame = targetFrame;
    midpoint.translationX = earlier.translationX + ((later.translationX - earlier.translationX) * t);
    midpoint.translationY = earlier.translationY + ((later.translationY - earlier.translationY) * t);
    midpoint.rotation = earlier.rotation + ((later.rotation - earlier.rotation) * t);
    midpoint.scaleX = earlier.scaleX + ((later.scaleX - earlier.scaleX) * t);
    midpoint.scaleY = earlier.scaleY + ((later.scaleY - earlier.scaleY) * t);
    midpoint.rotationX = earlier.rotationX + ((later.rotationX - earlier.rotationX) * t);
    midpoint.rotationY = earlier.rotationY + ((later.rotationY - earlier.rotationY) * t);
    midpoint.rotationZ = earlier.rotationZ + ((later.rotationZ - earlier.rotationZ) * t);
    midpoint.depth = earlier.depth + ((later.depth - earlier.depth) * t);
    midpoint.scale3D = earlier.scale3D + ((later.scale3D - earlier.scale3D) * t);
    midpoint.warpX = earlier.warpX + ((later.warpX - earlier.warpX) * t);
    midpoint.warpY = earlier.warpY + ((later.warpY - earlier.warpY) * t);
    midpoint.warpPerspective =
        earlier.warpPerspective + ((later.warpPerspective - earlier.warpPerspective) * t);
    midpoint.maskRepeatDeltaX =
        earlier.maskRepeatDeltaX + ((later.maskRepeatDeltaX - earlier.maskRepeatDeltaX) * t);
    midpoint.maskRepeatDeltaY =
        earlier.maskRepeatDeltaY + ((later.maskRepeatDeltaY - earlier.maskRepeatDeltaY) * t);
    midpoint.linearInterpolation = later.linearInterpolation;
    return midpoint;
}
