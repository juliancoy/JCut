#pragma once

#include "core/geometry.h"
#include <memory>
#include <string>

struct AVBufferRef;
struct AVFrame;

namespace jcut::standalone_render {
struct TimelineRenderResult;

// Video pixels remain device-resident: CUDA decode -> Vulkan grade/compose ->
// Vulkan NV12 -> CUDA encoder frame. Only rasterized text overlays are
// uploaded.
class GpuExportPipeline {
public:
  GpuExportPipeline();
  ~GpuExportPipeline();
  bool initialize(core::SizeI size, std::string *error);
  AVBufferRef *framesContext() const; // Borrowed; caller takes av_buffer_ref.
  bool render(const TimelineRenderResult &primary,
              const TimelineRenderResult *secondary, float secondaryOpacity,
              AVFrame *output, std::string *error);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
} // namespace jcut::standalone_render
