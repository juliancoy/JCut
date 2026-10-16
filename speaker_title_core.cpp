#include "speaker_title_core.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>

namespace jcut {
namespace {

constexpr double kPi = 3.14159265358979323846;

std::string profileString(
    const nlohmann::json& root,
    const std::string& speaker,
    const char* key)
{
    const nlohmann::json& value = root
        .value("speaker_profiles", nlohmann::json::object())
        .value(speaker, nlohmann::json::object())
        .value(key, nlohmann::json{});
    return value.is_string() ? value.get<std::string>() : std::string{};
}

std::int64_t boundedFrame(std::int64_t value, std::int64_t duration)
{
    return std::clamp<std::int64_t>(
        value, 0, std::max<std::int64_t>(0, duration - 1));
}

std::string normalizedTransformInterpolationMode(std::string mode)
{
    std::transform(mode.begin(), mode.end(), mode.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    if (mode == "step") return "step";
    if (mode == "perspective" || mode == "perspective_linear") {
        return "perspective_linear";
    }
    if (mode == "power" || mode == "power_law" || mode == "log" ||
        mode == "logarithmic") {
        return "power_law";
    }
    return "linear";
}

bool generatedTitle3DTransformEnabled(const SpeakerTitleFlyInSettingsCore& settings)
{
    return settings.title3DTransformEnabled ||
           std::abs(settings.rotationStartXDegrees) > 0.001 ||
           std::abs(settings.rotationStartYDegrees) > 0.001 ||
           std::abs(settings.rotationStartZDegrees) > 0.001 ||
           std::abs(settings.rotationEndXDegrees) > 0.001 ||
           std::abs(settings.rotationEndYDegrees) > 0.001 ||
           std::abs(settings.rotationEndZDegrees) > 0.001 ||
           std::abs(settings.depthStart) > 0.001 ||
           std::abs(settings.depthEnd) > 0.001 ||
           std::abs(settings.title3DScaleStart - 1.0) > 0.001 ||
           std::abs(settings.title3DScaleEnd - 1.0) > 0.001;
}

bool generatedTitleWarpEnabled(const SpeakerTitleFlyInSettingsCore& settings)
{
    return std::abs(settings.warpXStart) > 0.001 ||
           std::abs(settings.warpXEnd) > 0.001 ||
           std::abs(settings.warpYStart) > 0.001 ||
           std::abs(settings.warpYEnd) > 0.001 ||
           std::abs(settings.warpPerspectiveStart) > 0.001 ||
           std::abs(settings.warpPerspectiveEnd) > 0.001;
}

void applyGeneratedTitle3DTransform(EditorTransformKeyframe* keyframe,
                                    const SpeakerTitleFlyInSettingsCore& settings,
                                    double t)
{
    if (!keyframe || !generatedTitle3DTransformEnabled(settings)) return;
    const double boundedT = std::clamp(t, 0.0, 1.0);
    const auto mix = [boundedT](double start, double end) {
        return start + (end - start) * boundedT;
    };
    keyframe->rotationX =
        std::clamp(mix(settings.rotationStartXDegrees,
                       settings.rotationEndXDegrees),
                   -720.0, 720.0);
    keyframe->rotationY =
        std::clamp(mix(settings.rotationStartYDegrees,
                       settings.rotationEndYDegrees),
                   -720.0, 720.0);
    keyframe->rotationZ =
        std::clamp(mix(settings.rotationStartZDegrees,
                       settings.rotationEndZDegrees),
                   -720.0, 720.0);
    keyframe->depth =
        std::clamp(mix(settings.depthStart, settings.depthEnd), -4.0, 4.0);
    keyframe->scale3D =
        std::clamp(mix(settings.title3DScaleStart,
                       settings.title3DScaleEnd),
                   0.05, 8.0);
}

void applyGeneratedTitleWarp(EditorWarpKeyframe* keyframe,
                             const SpeakerTitleFlyInSettingsCore& settings,
                             double t)
{
    if (!keyframe || !generatedTitleWarpEnabled(settings)) return;
    const double boundedT = std::clamp(t, 0.0, 1.0);
    const auto mix = [boundedT](double start, double end) {
        return start + (end - start) * boundedT;
    };
    keyframe->warpX = std::clamp(mix(settings.warpXStart, settings.warpXEnd),
                                 -2.0, 2.0);
    keyframe->warpY = std::clamp(mix(settings.warpYStart, settings.warpYEnd),
                                 -2.0, 2.0);
    keyframe->warpPerspective = std::clamp(
        mix(settings.warpPerspectiveStart, settings.warpPerspectiveEnd),
        -2.0,
        2.0);
}

EditorTransformKeyframe generatedTitleTransformKeyframe(
    std::int64_t frame,
    const std::string& title,
    const SpeakerTitleFlyInSettingsCore& settings,
    double t)
{
    EditorTransformKeyframe keyframe;
    keyframe.frame = frame;
    keyframe.title = title;
    keyframe.linearInterpolation =
        normalizedTransformInterpolationMode(settings.transformInterpolationMode) != "step";
    keyframe.interpolationMode =
        normalizedTransformInterpolationMode(settings.transformInterpolationMode);
    applyGeneratedTitle3DTransform(&keyframe, settings, t);
    return keyframe;
}

EditorWarpKeyframe generatedTitleWarpKeyframe(
    std::int64_t frame,
    const std::string& title,
    const SpeakerTitleFlyInSettingsCore& settings,
    double t)
{
    EditorWarpKeyframe keyframe;
    keyframe.frame = frame;
    keyframe.title = title;
    keyframe.linearInterpolation =
        normalizedTransformInterpolationMode(settings.transformInterpolationMode) != "step";
    keyframe.interpolationMode =
        normalizedTransformInterpolationMode(settings.transformInterpolationMode);
    applyGeneratedTitleWarp(&keyframe, settings, t);
    return keyframe;
}

void applyEncircleSurfaceWarp(EditorWarpKeyframe* keyframe,
                              double wrapRadius,
                              double wrapDepth)
{
    if (!keyframe) return;
    keyframe->surfaceMode = "cylinder_y";
    keyframe->surfaceAmount =
        std::clamp(0.55 + std::clamp(wrapDepth, 0.0, 1.0) * 0.65,
                   0.55,
                   1.20);
    keyframe->surfaceRadius = std::clamp(wrapRadius, 0.55, 1.80);
    keyframe->surfacePhase = 0.0;
    keyframe->surfaceSegments = 64.0;
}

std::vector<EditorTransformKeyframe> generatedTitleTransformKeyframes(
    std::int64_t duration,
    const SpeakerTitleFlyInSettingsCore& settings)
{
    if (!generatedTitle3DTransformEnabled(settings)) return {};
    return {
        generatedTitleTransformKeyframe(0, "Generated speaker title start", settings, 0.0),
        generatedTitleTransformKeyframe(
            boundedFrame(duration - 1, duration),
            "Generated speaker title settled",
            settings,
            1.0),
    };
}

std::vector<EditorWarpKeyframe> generatedTitleWarpKeyframes(
    std::int64_t duration,
    const SpeakerTitleFlyInSettingsCore& settings)
{
    if (!generatedTitleWarpEnabled(settings)) return {};
    return {
        generatedTitleWarpKeyframe(0, "Generated speaker title warp start", settings, 0.0),
        generatedTitleWarpKeyframe(
            boundedFrame(duration - 1, duration),
            "Generated speaker title warp settled",
            settings,
            1.0),
    };
}

} // namespace

bool applySpeakerTitleFlyInCore(
    EditorClip* clip,
    const SpeakerTitleFlyInSettingsCore& settings)
{
    if (!clip || clip->mediaKind != "title") return false;
    const std::int64_t duration =
        std::max<std::int64_t>(30, clip->durationFrames);
    const std::int64_t inEnd = std::min<std::int64_t>(
        duration - 1, std::max<std::int64_t>(1, settings.flyInFrames));
    const std::int64_t holdEnd = std::min<std::int64_t>(
        duration - 1,
        std::max<std::int64_t>(
            inEnd + 1,
            duration - std::max<std::int64_t>(1, settings.flyOutFrames)));
    const std::int64_t outEnd = duration - 1;
    EditorTitleKeyframe base = clip->titleKeyframes.empty()
        ? EditorTitleKeyframe{} : clip->titleKeyframes.front();
    if (base.text.empty()) base.text =
        clip->label.empty() ? "Speaker Name" : clip->label;
    constexpr double defaultY = 112.0;
    constexpr double offscreenX = 520.0;
    constexpr double verticalOffset = 190.0;
    if (std::abs(base.translationY) < 4.0) base.translationY = defaultY;
    base.windowEnabled = settings.titleBackgroundEnabled;
    base.windowColor = "#000000";
    base.windowOpacity = 0.75;
    base.windowPadding = std::clamp(base.windowPadding, 14.0, 18.0);
    base.windowFrameEnabled = settings.titleBackgroundEnabled;
    base.windowFrameOpacity = std::clamp(base.windowFrameOpacity, 0.34, 0.64);
    base.windowFrameWidth = std::clamp(base.windowFrameWidth, 1.0, 1.75);
    base.dropShadowEnabled = true;
    base.dropShadowOpacity = std::clamp(base.dropShadowOpacity, 0.50, 0.68);
    base.dropShadowOffsetX = std::clamp(base.dropShadowOffsetX, 2.0, 4.0);
    base.dropShadowOffsetY = std::clamp(base.dropShadowOffsetY, 2.0, 5.0);
    base.textMaterialStyle = settings.titleTextMaterialStyle;
    base.textPatternImagePath = settings.titleTextPatternImagePath;
    base.textPatternScale =
        std::clamp(settings.titlePatternScale, 0.10, 8.0);
    base.windowFrameMaterialStyle = settings.titleBorderMaterialStyle;
    base.windowFramePatternImagePath = settings.titleBorderPatternImagePath;
    base.windowFramePatternScale =
        std::clamp(settings.titlePatternScale, 0.10, 8.0);
    base.vulkan3DExtrudeEnabled = settings.titleExtrude3D;
    base.textExtrudeMode =
        settings.titleExtrude3D ? settings.titleExtrudeMode : "none";
    base.vulkan3DEnabled = settings.titleExtrude3D;
    base.vulkan3DExtrudeDepth =
        std::clamp(settings.titleExtrudeDepth, 0.0, 2.0);
    base.vulkan3DBevelScale =
        std::clamp(settings.titleBevelScale, 0.0, 2.0);
    base.vulkan3DMeshQuality = 3.0;
    if (settings.titleExtrude3D) {
        base.dropShadowEnabled = false;
        base.dropShadowOpacity = 0.0;
    }
    base.linearInterpolation = true;

    if (settings.style == SpeakerTitleFlyInStyleCore::WrapAroundSpeaker) {
        const std::int64_t flyFrames = std::clamp<std::int64_t>(
            settings.flyInFrames, 4, std::max<std::int64_t>(4, duration - 1));
        const std::int64_t arriveFrame = std::clamp<std::int64_t>(
            flyFrames + std::max<std::int64_t>(2, flyFrames / 5),
            std::min<std::int64_t>(duration - 1, flyFrames + 1),
            duration - 1);
        const std::int64_t holdFrame = std::min<std::int64_t>(
            duration - 1,
            std::max<std::int64_t>(
                arriveFrame + 1,
                duration - std::max<std::int64_t>(1, settings.flyOutFrames)));
        const double radius = std::clamp(settings.wrapRadius, 0.24, 1.80);
        const double depth = std::clamp(settings.wrapDepth, 0.0, 1.0);
        const double startAngle =
            settings.wrapStartAngleDegrees * kPi / 180.0;
        const double endAngle =
            settings.wrapEndAngleDegrees * kPi / 180.0;
        const double pitch =
            std::clamp(settings.wrapPitchDegrees, -80.0, 80.0) *
            kPi / 180.0;
        const double roll = settings.wrapRollDegrees * kPi / 180.0;
        std::vector<EditorTitleKeyframe> keyframes;
        std::vector<EditorTransformKeyframe> transformKeyframes;
        std::vector<EditorWarpKeyframe> warpKeyframes;
        constexpr int samples = 19;
        for (int index = 0; index < samples; ++index) {
            const double rawT =
                static_cast<double>(index) / static_cast<double>(samples - 1);
            const double t = rawT * rawT * rawT *
                (rawT * (rawT * 6.0 - 15.0) + 10.0);
            const double angle = startAngle + (endAngle - startAngle) * t;
            double x = std::sin(angle) * radius;
            double y = std::cos(angle) * std::sin(pitch);
            const double z = -std::cos(angle) * std::cos(pitch);
            const double rotatedX = x * std::cos(roll) - y * std::sin(roll);
            const double rotatedY = x * std::sin(roll) + y * std::cos(roll);
            x = rotatedX;
            y = rotatedY;
            const double scale =
                std::clamp(1.0 + z * depth * 0.16, 0.70, 1.10);
            const bool behind = z < -0.42 &&
                std::abs(x) < radius * 0.42;
            const double visibility = behind
                ? std::clamp(0.26 - depth * 0.16, 0.14, 0.26)
                : std::clamp(0.82 + z * depth * 0.12, 0.42, 1.0);
            EditorTitleKeyframe keyframe = base;
            keyframe.frame = boundedFrame(
                static_cast<std::int64_t>(std::llround(rawT * flyFrames)),
                duration);
            keyframe.translationX = std::clamp(x * 300.0, -480.0, 480.0);
            keyframe.translationY =
                std::clamp(y * 120.0 - z * 22.0, -160.0, 160.0);
            keyframe.fontSize = std::min(base.fontSize, 34.0) * scale;
            keyframe.opacity = visibility;
            EditorTransformKeyframe transform = generatedTitleTransformKeyframe(
                keyframe.frame, "Generated speaker title orbit", settings, t);
            transform.rotationY = std::clamp(
                std::clamp(-angle * 180.0 / kPi * 0.52, -62.0, 62.0) +
                    transform.rotationY,
                -720.0, 720.0);
            transform.rotationX = std::clamp(
                settings.wrapPitchDegrees + transform.rotationX,
                -720.0, 720.0);
            transform.rotationZ = std::clamp(
                settings.wrapRollDegrees + transform.rotationZ,
                -720.0, 720.0);
            transform.depth = std::clamp(transform.depth + z * depth, -4.0, 4.0);
            transform.scale3D =
                std::clamp(transform.scale3D * scale, 0.05, 8.0);
            transformKeyframes.push_back(std::move(transform));
            EditorWarpKeyframe warp = generatedTitleWarpKeyframe(
                keyframe.frame, "Generated speaker title orbit warp", settings, t);
            applyEncircleSurfaceWarp(&warp, radius, depth);
            warpKeyframes.push_back(std::move(warp));
            keyframe.windowOpacity *= std::clamp(visibility, 0.35, 1.0);
            keyframe.windowFrameOpacity *= std::clamp(visibility, 0.45, 1.0);
            keyframe.dropShadowOpacity *= std::clamp(visibility, 0.30, 1.0);
            keyframes.push_back(std::move(keyframe));
        }
        keyframes.front().opacity = 0.0;
        keyframes.front().windowOpacity = 0.0;
        keyframes.front().windowFrameOpacity = 0.0;
        EditorTitleKeyframe arrived = base;
        arrived.frame = arriveFrame;
        arrived.translationX = 0.0;
        arrived.opacity = 1.0;
        arrived.vulkan3DEnabled = arrived.vulkan3DExtrudeEnabled;
        EditorTitleKeyframe hold = arrived;
        hold.frame = holdFrame;
        EditorTitleKeyframe after = arrived;
        after.frame = outEnd;
        after.translationX = offscreenX;
        after.opacity = 0.0;
        keyframes.push_back(std::move(arrived));
        keyframes.push_back(std::move(hold));
        keyframes.push_back(std::move(after));
        transformKeyframes.push_back(generatedTitleTransformKeyframe(
            arriveFrame, "Generated speaker title settled", settings, 1.0));
        transformKeyframes.push_back(generatedTitleTransformKeyframe(
            holdFrame, "Generated speaker title hold", settings, 1.0));
        transformKeyframes.push_back(generatedTitleTransformKeyframe(
            outEnd, "Generated speaker title exit", settings, 1.0));
        warpKeyframes.push_back(generatedTitleWarpKeyframe(
            arriveFrame, "Generated speaker title settled warp", settings, 1.0));
        warpKeyframes.push_back(generatedTitleWarpKeyframe(
            holdFrame, "Generated speaker title hold warp", settings, 1.0));
        warpKeyframes.push_back(generatedTitleWarpKeyframe(
            outEnd, "Generated speaker title exit warp", settings, 1.0));
        std::sort(keyframes.begin(), keyframes.end(),
                  [](const auto& lhs, const auto& rhs) {
                      return lhs.frame < rhs.frame;
                  });
        std::sort(transformKeyframes.begin(), transformKeyframes.end(),
                  [](const auto& lhs, const auto& rhs) {
                      return lhs.frame < rhs.frame;
                  });
        std::sort(warpKeyframes.begin(), warpKeyframes.end(),
                  [](const auto& lhs, const auto& rhs) {
                      return lhs.frame < rhs.frame;
                  });
        clip->titleKeyframes = std::move(keyframes);
        clip->transformKeyframes = std::move(transformKeyframes);
        clip->warpKeyframes = std::move(warpKeyframes);
        return true;
    }

    EditorTitleKeyframe before = base;
    before.frame = 0;
    before.opacity = 0.0;
    EditorTitleKeyframe arrived = base;
    arrived.frame = inEnd;
    arrived.translationX = 0.0;
    arrived.opacity = 1.0;
    EditorTitleKeyframe hold = arrived;
    hold.frame = holdEnd;
    EditorTitleKeyframe after = arrived;
    after.frame = outEnd;
    after.opacity = 0.0;
    switch (settings.style) {
    case SpeakerTitleFlyInStyleCore::SlideFromRight:
        before.translationX = offscreenX;
        after.translationX = -offscreenX;
        break;
    case SpeakerTitleFlyInStyleCore::RiseFromBottom:
        before.translationY = arrived.translationY + verticalOffset;
        after.translationY = arrived.translationY + verticalOffset * 0.65;
        break;
    case SpeakerTitleFlyInStyleCore::DropFromTop:
        before.translationY = arrived.translationY - verticalOffset;
        after.translationY = arrived.translationY + verticalOffset * 0.65;
        break;
    case SpeakerTitleFlyInStyleCore::SlideFromLeft:
    default:
        before.translationX = -offscreenX;
        after.translationX = offscreenX;
        break;
    }
    clip->titleKeyframes = {
        std::move(before), std::move(arrived),
        std::move(hold), std::move(after)};
    clip->transformKeyframes.clear();
    if (generatedTitle3DTransformEnabled(settings)) {
        clip->transformKeyframes = {
            generatedTitleTransformKeyframe(0, "Generated speaker title start", settings, 0.0),
            generatedTitleTransformKeyframe(inEnd, "Generated speaker title settled", settings, 1.0),
            generatedTitleTransformKeyframe(holdEnd, "Generated speaker title hold", settings, 1.0),
            generatedTitleTransformKeyframe(outEnd, "Generated speaker title exit", settings, 1.0),
        };
    }
    clip->warpKeyframes.clear();
    if (generatedTitleWarpEnabled(settings)) {
        clip->warpKeyframes = {
            generatedTitleWarpKeyframe(0, "Generated speaker title warp start", settings, 0.0),
            generatedTitleWarpKeyframe(inEnd, "Generated speaker title warp settled", settings, 1.0),
            generatedTitleWarpKeyframe(holdEnd, "Generated speaker title warp hold", settings, 1.0),
            generatedTitleWarpKeyframe(outEnd, "Generated speaker title warp exit", settings, 1.0),
        };
    }
    return true;
}

std::vector<EditorClip> makeSpeakerTitleClipsCore(const EditorClip& sourceClip,
                                                  const TranscriptDocumentCore& transcript, int targetTrackId,
                                                  const SpeakerTitleFlyInSettingsCore& settings) {
    std::vector<EditorClip> clips;
    if (sourceClip.durationFrames <= 0)
        return clips;
    TranscriptRowBuildOptions options;
    options.timing = {30.0, 0, 0, 0};
    options.adjustOverlaps = false;
    options.insertGaps = false;
    options.includeOutsideActiveCut = true;
    std::vector<TranscriptRow> rows = transcript.rows(options);
    const auto profiles = transcript.speakerProfiles();
    const std::int64_t sourceStart = sourceClip.sourceInFrame;
    const std::int64_t sourceDuration =
        sourceClip.sourceDurationFrames > 0
            ? sourceClip.sourceDurationFrames
            : static_cast<std::int64_t>(
                  std::llround(sourceClip.durationFrames * std::max(0.001, sourceClip.playbackRate)));
    const std::int64_t sourceEnd = sourceStart + std::max<std::int64_t>(1, sourceDuration);
    const std::int64_t timelineEnd = sourceClip.startFrame + sourceClip.durationFrames;
    const double rate = std::max(0.001, sourceClip.playbackRate);
    const std::int64_t titleDuration = std::max<std::int64_t>(30, settings.titleDurationFrames);
    std::vector<TranscriptRow> keptRows;
    for (const TranscriptRow& row : rows) {
        if (!row.gap && !row.skipped && !row.text.empty() && !row.speakerId.empty() &&
            row.sourceStartFrame >= sourceStart && row.sourceStartFrame < sourceEnd) {
            keptRows.push_back(row);
        }
    }
    std::sort(keptRows.begin(), keptRows.end(), [](const TranscriptRow& a, const TranscriptRow& b) {
        return a.sourceStartFrame != b.sourceStartFrame ? a.sourceStartFrame < b.sourceStartFrame
                                                        : a.sourceEndFrame < b.sourceEndFrame;
    });
    if (keptRows.empty()) {
        return clips;
    }
    const auto timelineFrameForSource = [&](std::int64_t sourceFrame) {
        return std::clamp<std::int64_t>(sourceClip.startFrame +
                                            static_cast<std::int64_t>(std::llround((sourceFrame - sourceStart) / rate)),
                                        sourceClip.startFrame, timelineEnd - 1);
    };
    struct TitleEvent {
        std::string speakerId;
        std::int64_t startFrame = 0;
        int priority = 0;
    };
    struct SpeakerRun {
        std::string speakerId;
        std::int64_t startFrame = 0;
        std::int64_t endFrame = 0;
    };
    std::vector<TitleEvent> events;
    std::vector<SpeakerRun> speakerRuns;
    std::size_t runStart = 0;
    for (std::size_t index = 1; index <= keptRows.size(); ++index) {
        const bool runEnded = index == keptRows.size() || keptRows[index].speakerId != keptRows[runStart].speakerId;
        if (!runEnded)
            continue;
        const TranscriptRow& first = keptRows[runStart];
        const std::int64_t runStartFrame = timelineFrameForSource(first.sourceStartFrame);
        const std::int64_t runEndFrame =
            index < keptRows.size()
                ? timelineFrameForSource(keptRows[index].sourceStartFrame)
                : timelineEnd;
        speakerRuns.push_back({first.speakerId, runStartFrame, runEndFrame});
        events.push_back({first.speakerId, runStartFrame, 2});
        if (settings.showAtSectionEnd) {
            std::int64_t runEndSourceFrame = first.sourceEndFrame;
            for (std::size_t runIndex = runStart + 1; runIndex < index; ++runIndex) {
                runEndSourceFrame = std::max(runEndSourceFrame, keptRows[runIndex].sourceEndFrame);
            }
            const std::int64_t runEndExclusive = std::clamp<std::int64_t>(
                sourceClip.startFrame +
                    static_cast<std::int64_t>(
                        std::ceil((std::max(first.sourceStartFrame, runEndSourceFrame) - sourceStart + 1) / rate)),
                sourceClip.startFrame + 1, timelineEnd);
            events.push_back({first.speakerId, std::max(runStartFrame, runEndExclusive - titleDuration), 0});
        }
        runStart = index;
    }
    const std::int64_t cadence = std::max<std::int64_t>(0, settings.cadenceFrames);
    if (cadence > 0) {
        for (const SpeakerRun& run : speakerRuns) {
            for (std::int64_t cadenceFrame = run.startFrame + cadence;
                 cadenceFrame < run.endFrame;
                 cadenceFrame += cadence) {
                const bool titleAlreadyScheduled =
                    std::any_of(events.cbegin(), events.cend(), [&](const TitleEvent& event) {
                        return cadenceFrame >= event.startFrame &&
                               cadenceFrame < event.startFrame + titleDuration;
                    });
                if (!titleAlreadyScheduled) {
                    events.push_back({run.speakerId, cadenceFrame, 1});
                }
            }
        }
    }
    std::sort(events.begin(), events.end(), [](const TitleEvent& a, const TitleEvent& b) {
        return a.startFrame != b.startFrame ? a.startFrame < b.startFrame : a.priority > b.priority;
    });
    events.erase(std::unique(events.begin(), events.end(),
                             [](const TitleEvent& a, const TitleEvent& b) { return a.startFrame == b.startFrame; }),
                 events.end());

    for (std::size_t eventIndex = 0; eventIndex < events.size(); ++eventIndex) {
        const TitleEvent& event = events[eventIndex];
        const auto profile = std::find_if(profiles.begin(), profiles.end(),
                                          [&](const auto& candidate) { return candidate.id == event.speakerId; });
        std::vector<std::string> lines;
        if (settings.showSpeakerName) {
            lines.push_back(profile != profiles.end() && !profile->name.empty() ? profile->name : event.speakerId);
        }
        if (settings.showSpeakerOrganization && profile != profiles.end() && !profile->organization.empty()) {
            lines.push_back(profile->organization);
        }
        if (lines.empty())
            continue;
        std::string title = lines.front();
        for (std::size_t index = 1; index < lines.size(); ++index) {
            title += "\n" + lines[index];
        }
        const std::int64_t start = event.startFrame;
        const std::int64_t nextEventFrame =
            eventIndex + 1 < events.size() ? events[eventIndex + 1].startFrame : timelineEnd;
        const std::int64_t duration = std::max<std::int64_t>(
            1, std::min({titleDuration, timelineEnd - start, std::max<std::int64_t>(1, nextEventFrame - start)}));
        EditorClip titleClip;
        titleClip.trackId = targetTrackId;
        titleClip.label = "Speaker: " + title;
        titleClip.startFrame = static_cast<int>(start);
        titleClip.durationFrames = static_cast<int>(duration);
        titleClip.sourceDurationFrames = duration;
        titleClip.mediaKind = "title";
        titleClip.videoEnabled = true;
        titleClip.audioEnabled = false;
        titleClip.audioPresenceKnown = true;
        titleClip.hasAudio = false;
        titleClip.effectSkipAwareTiming = settings.respectSpeechFilterTiming;
        titleClip.clipRole = "speaker_title";
        titleClip.linkedSourceClipId = sourceClip.persistentId;
        titleClip.syncLockedToSource = true;
        titleClip.locked = true;
        EditorTitleKeyframe base;
        base.text = title;
        base.translationY = 0.68;
        base.fontSize = std::clamp(settings.titleFontSize, 12.0, 220.0);
        base.autoFitToOutput = settings.titleAutoFitToOutput;
        base.color = profileString(transcript.root(), event.speakerId, "primary_color");
        if (base.color.empty())
            base.color = "#f7fbff";
        base.logoPath = profileString(transcript.root(), event.speakerId, "logo_path");
        if (base.logoPath.empty()) {
            base.logoPath = profileString(transcript.root(), event.speakerId, "logoPath");
        }
        base.windowEnabled = settings.titleBackgroundEnabled;
        base.windowColor = "#000000";
        base.windowOpacity = 0.75;
        base.windowPadding = 16.0;
        base.windowWidth = std::max(0.0, settings.titleBoxWidth);
        base.windowFrameEnabled = settings.titleBackgroundEnabled;
        base.windowFrameColor = profileString(transcript.root(), event.speakerId, "accent_color");
        if (base.windowFrameColor.empty()) {
            base.windowFrameColor = profileString(transcript.root(), event.speakerId, "secondary_color");
        }
        if (base.windowFrameColor.empty())
            base.windowFrameColor = "#d7b45a";
        base.windowFrameOpacity = 0.58;
        base.windowFrameWidth = 1.25;
        titleClip.titleKeyframes = {base};
        EditorClip animated = titleClip;
        animated.durationFrames = static_cast<int>(std::min<std::int64_t>(
            titleDuration, std::max<std::int64_t>(1, duration - settings.titleStartDelayFrames)));
        applySpeakerTitleFlyInCore(&animated, settings);
        titleClip.titleKeyframes = std::move(animated.titleKeyframes);
        titleClip.transformKeyframes = std::move(animated.transformKeyframes);
        titleClip.warpKeyframes = std::move(animated.warpKeyframes);
        if (settings.titleStartDelayFrames > 0 && !titleClip.titleKeyframes.empty()) {
            EditorTitleKeyframe waiting = titleClip.titleKeyframes.front();
            waiting.frame = 0;
            waiting.opacity = 0.0;
            waiting.windowOpacity = 0.0;
            waiting.windowFrameOpacity = 0.0;
            waiting.dropShadowOpacity = 0.0;
            for (EditorTitleKeyframe& keyframe : titleClip.titleKeyframes) {
                keyframe.frame = std::min<std::int64_t>(duration - 1, keyframe.frame + settings.titleStartDelayFrames);
            }
            for (EditorTransformKeyframe& keyframe : titleClip.transformKeyframes) {
                keyframe.frame = std::min<std::int64_t>(duration - 1, keyframe.frame + settings.titleStartDelayFrames);
            }
            for (EditorWarpKeyframe& keyframe : titleClip.warpKeyframes) {
                keyframe.frame = std::min<std::int64_t>(duration - 1, keyframe.frame + settings.titleStartDelayFrames);
            }
            titleClip.titleKeyframes.insert(titleClip.titleKeyframes.begin(), std::move(waiting));
        }
        if (titleClip.transformKeyframes.empty()) {
            titleClip.transformKeyframes =
                generatedTitleTransformKeyframes(duration, settings);
        }
        if (titleClip.warpKeyframes.empty()) {
            titleClip.warpKeyframes =
                generatedTitleWarpKeyframes(duration, settings);
        }
        clips.push_back(std::move(titleClip));
    }
    return clips;
}

} // namespace jcut
