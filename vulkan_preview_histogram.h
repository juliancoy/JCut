#pragma once

#include "preview_histogram.h"
#include <memory>
#include <string>
#include <vulkan/vulkan.h>

namespace jcut::vulkan {

// Samples the presented texture on its owning queue. Only 256 histogram
// counters (1 KiB), never image pixels, are transferred to the CPU.
// Call on the queue's owning thread; release before destroying the device.
class PreviewHistogramGpu {
public:
    PreviewHistogramGpu();
    ~PreviewHistogramGpu();
    PreviewHistogramGpu(const PreviewHistogramGpu&) = delete;
    PreviewHistogramGpu& operator=(const PreviewHistogramGpu&) = delete;
    bool compute(VkPhysicalDevice physicalDevice, VkDevice device, VkQueue queue,
                 std::uint32_t queueFamily, VkImageView view, VkImageLayout layout,
                 core::SizeI size, const std::string& shaderDirectory,
                 PreviewHistogram* result, std::string* error = nullptr);
    void release();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
