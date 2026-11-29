#pragma once

#include "core/image_buffer.h"
#include <algorithm>
#include <array>
#include <cstdint>

struct PreviewHistogram {
    static constexpr std::size_t kBinCount = 64;
    std::array<float, kBinCount> red{};
    std::array<float, kBinCount> green{};
    std::array<float, kBinCount> blue{};
    std::array<float, kBinCount> luma{};
    bool valid = false;
};

inline PreviewHistogram computePreviewHistogram(const jcut::core::ImageBuffer& image)
{
    PreviewHistogram histogram;
    if (image.empty() || image.strideBytes < image.size.width * 4) {
        return histogram;
    }
    const int sampleStep = std::max(1, std::min(image.size.width, image.size.height) / 256);
    float peak = 0.0f;
    for (int y = 0; y < image.size.height; y += sampleStep) {
        const std::size_t row = static_cast<std::size_t>(y) * image.strideBytes;
        for (int x = 0; x < image.size.width; x += sampleStep) {
            const std::size_t offset = row + static_cast<std::size_t>(x) * 4;
            if (offset + 2 >= image.bytes.size()) {
                continue;
            }
            const std::uint8_t red = image.bytes[offset];
            const std::uint8_t green = image.bytes[offset + 1];
            const std::uint8_t blue = image.bytes[offset + 2];
            const std::uint8_t luma = static_cast<std::uint8_t>(
                (2126u * red + 7152u * green + 722u * blue) / 10000u);
            const auto bin = [](std::uint8_t value) {
                return std::min<std::size_t>(PreviewHistogram::kBinCount - 1,
                                             static_cast<std::size_t>(value) *
                                                 PreviewHistogram::kBinCount / 256);
            };
            peak = std::max(peak, ++histogram.red[bin(red)]);
            peak = std::max(peak, ++histogram.green[bin(green)]);
            peak = std::max(peak, ++histogram.blue[bin(blue)]);
            peak = std::max(peak, ++histogram.luma[bin(luma)]);
        }
    }
    if (peak <= 0.0f) {
        return histogram;
    }
    for (std::size_t index = 0; index < PreviewHistogram::kBinCount; ++index) {
        histogram.red[index] /= peak;
        histogram.green[index] /= peak;
        histogram.blue[index] /= peak;
        histogram.luma[index] /= peak;
    }
    histogram.valid = true;
    return histogram;
}
