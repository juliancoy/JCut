#include "standalone_preview_renderer.h"
#include "standalone_timeline_renderer.h"

#include <filesystem>

namespace {

std::string resolvePathForRoot(const std::string& path, const std::string& rootDirectory)
{
    if (path.empty()) {
        return {};
    }

    std::filesystem::path resolved(path);
    if (resolved.is_relative() && !rootDirectory.empty()) {
        resolved = std::filesystem::path(rootDirectory) / resolved;
    }
    return resolved.lexically_normal().string();
}

jcut::EditorDocumentCore documentWithResolvedMediaPaths(
    jcut::EditorDocumentCore document,
    const std::string& rootDirectory)
{
    for (jcut::EditorMediaItem& mediaItem : document.mediaItems) {
        mediaItem.id = resolvePathForRoot(mediaItem.id, rootDirectory);
    }
    for (jcut::EditorClip& clip : document.clips) {
        clip.sourcePath = resolvePathForRoot(clip.sourcePath, rootDirectory);
        clip.whiteBalanceStabilization.analyzedSourcePath = resolvePathForRoot(
            clip.whiteBalanceStabilization.analyzedSourcePath, rootDirectory);
    }
    return document;
}

} // namespace

namespace jcut::standalone_render {

PreviewRenderResult renderPreviewFrame(const PreviewRenderRequest& request,
                                       TimelineRenderer* renderer)
{
    const EditorDocumentCore renderDocument =
        documentWithResolvedMediaPaths(request.document, request.rootDirectory);

    const core::SizeI outputSize = request.outputSize.valid()
        ? request.outputSize
        : renderDocument.exportRequest.outputSize;
    const TimelineRenderRequest timelineRequest{
        renderDocument,
        outputSize,
        static_cast<double>(request.timelineFrame),
        request.rootDirectory,
        request.decoderPolicy,
        request.preferVulkanFrame,
        request.allowCpuFallback};
    const TimelineRenderResult timelineResult = renderer
        ? renderer->renderFrame(timelineRequest)
        : renderTimelineFrame(timelineRequest);

    PreviewRenderResult result;
    result.success = timelineResult.success;
    result.message =
        request.preferVulkanFrame &&
            timelineResult.success &&
            !timelineResult.hardwareFrame
        ? "Qt-free CPU preview fallback: " + timelineResult.message
        : timelineResult.message;
    result.image = timelineResult.image;
    result.hardwareFrame = timelineResult.hardwareFrame;
    result.hardwareDirectEligible =
        timelineResult.hardwareDirectEligible;
    result.hardwareDirectFallbackReason =
        timelineResult.hardwareDirectFallbackReason;
    result.hardwarePresentationTransformValid =
        timelineResult.hardwarePresentationTransformValid;
    result.hardwarePresentationTransform =
        timelineResult.hardwarePresentationTransform;
    result.hardwarePresentationOpacity =
        timelineResult.hardwarePresentationOpacity;
    result.hardwarePresentationGrade =
        timelineResult.hardwarePresentationGrade;
    result.hardwareWhiteBalanceGain = timelineResult.hardwareWhiteBalanceGain;
    result.hardwareOverlayImage =
        timelineResult.hardwareOverlayImage;
    result.hardwareOverlayX =
        timelineResult.hardwareOverlayX;
    result.hardwareOverlayY =
        timelineResult.hardwareOverlayY;
    result.sourcePath = timelineResult.sourcePath;
    result.requestedDecodePreference =
        timelineResult.requestedDecodePreference;
    result.effectiveDecodePreference =
        timelineResult.effectiveDecodePreference;
    result.hardwareAccelerated =
        timelineResult.hardwareAccelerated;
    result.hardwareDeviceLabel =
        timelineResult.hardwareDeviceLabel;
    result.hardwareFallbackReason =
        timelineResult.hardwareFallbackReason;
    return result;
}

} // namespace jcut::standalone_render
