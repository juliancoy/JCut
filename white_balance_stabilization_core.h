#pragma once
#include "white_balance_stabilization_types.h"
#include "core/image_buffer.h"
#include <array>
#include <limits>

namespace jcut::white_balance {
inline double linear(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }
inline double encoded(double v) { return v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055; }
inline double median(std::vector<double> values)
{
    if (values.empty()) return 0;
    auto middle = values.begin() + values.size() / 2;
    std::nth_element(values.begin(), middle, values.end());
    return *middle;
}
constexpr int columns = 12, rows = 8;
struct Region {
    bool valid = false;
    double logRed = 0, logBlue = 0;
    double luma = 0;
    std::array<double, 16> shape{};
};
struct Probe {
    std::int64_t sourceFrame = 0;
    std::array<Region, columns * rows> regions;
};
// RGB histogram quantiles in small regions, excluding clipped/dark/transparent
// pixels. Ratios in linear light separate chromatic drift from exposure changes.
inline Probe probe(const core::ImageBuffer& image, std::int64_t sourceFrame)
{
    Probe result;
    result.sourceFrame = sourceFrame;
    if (image.empty()) return result;
    for (int gy = 0; gy < rows; ++gy) for (int gx = 0; gx < columns; ++gx) {
        auto& region = result.regions[gy * columns + gx];
        std::array<std::array<int, 256>, 3> hist{};
        int count = 0, total = 0;
        std::array<int, 16> shapeCounts{};
        const int x0 = gx * image.size.width / columns, x1 = (gx + 1) * image.size.width / columns;
        const int y0 = gy * image.size.height / rows, y1 = (gy + 1) * image.size.height / rows;
        for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) {
            const auto* p = image.bytes.data() + y * image.strideBytes + x * 4;
            ++total;
            const double luma = .2126 * p[0] + .7152 * p[1] + .0722 * p[2];
            const int cell = std::min(3, (y - y0) * 4 / std::max(1, y1 - y0)) * 4 + std::min(3, (x - x0) * 4 / std::max(1, x1 - x0));
            region.shape[cell] += luma;
            ++shapeCounts[cell];
            if (p[3] < 240 || std::min({p[0], p[1], p[2]}) < 12 || std::max({p[0], p[1], p[2]}) > 245) continue;
            for (int c = 0; c < 3; ++c) ++hist[c][p[c]];
            ++count;
        }
        if (count < 16 || count < total / 3) continue;
        double mean = 0;
        for (int k = 0; k < 16; ++k) { region.shape[k] /= std::max(1, shapeCounts[k]); mean += region.shape[k] / 16; }
        region.luma = mean / 255.0;
        for (auto& v : region.shape) v /= std::max(1.0, mean);
        std::vector<double> reds, blues;
        for (double fraction : {.25, .5, .75}) {
            double quantile[3];
            for (int c = 0; c < 3; ++c) {
                int sum = 0, bin = 0;
                for (; bin < 255; ++bin) { sum += hist[c][bin]; if (sum >= count * fraction) break; }
                quantile[c] = std::max(.001, linear(bin / 255.0));
            }
            reds.push_back(std::log(quantile[0] / quantile[1]));
            blues.push_back(std::log(quantile[2] / quantile[1]));
        }
        region.logRed = median(reds); region.logBlue = median(blues); region.valid = true;
    }
    return result;
}
struct Match { double red = 0, blue = 0, confidence = 0; bool cut = false; };
inline Match compare(const Probe& reference, const Probe& current)
{
    std::vector<double> red, blue;
    int eligible = 0;
    for (int gy = 0; gy < rows; ++gy) for (int gx = 0; gx < columns; ++gx) {
        const auto& region = current.regions[gy * columns + gx];
        if (!region.valid) continue;
        ++eligible;
        const Region* best = nullptr;
        double bestError = .08;
        // Small spatial search tolerates camera/subject movement. Texture is
        // normalized for exposure; ties favor the same position.
        for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
            const int x = gx + dx, y = gy + dy;
            if (x < 0 || x >= columns || y < 0 || y >= rows) continue;
            const auto& candidate = reference.regions[y * columns + x];
            if (!candidate.valid) continue;
            double error = .005 * (dx * dx + dy * dy);
            for (int k = 0; k < 16; ++k) error += std::abs(candidate.shape[k] - region.shape[k]) / 16;
            if (error < bestError) { bestError = error; best = &candidate; }
        }
        if (!best) continue;
        red.push_back(best->logRed - region.logRed);
        blue.push_back(best->logBlue - region.logBlue);
    }
    Match result;
    if (eligible < 12) return result; // darkness/clipping: hold, not a cut
    result.cut = red.size() < static_cast<std::size_t>(eligible / 4);
    if (red.size() < 8) return result;
    const double r = median(red), b = median(blue);
    std::vector<double> goodRed, goodBlue;
    for (std::size_t i = 0; i < red.size(); ++i) {
        if (std::abs(red[i] - r) < .10 && std::abs(blue[i] - b) < .10) {
            goodRed.push_back(red[i]); goodBlue.push_back(blue[i]);
        }
    }
    result.cut |= goodRed.size() < red.size() / 3;
    if (goodRed.size() < 8 || goodRed.size() < static_cast<std::size_t>(eligible / 3)) return result;
    result.red = median(goodRed); result.blue = median(goodBlue);
    result.confidence = static_cast<double>(goodRed.size()) / eligible;
    return result;
}
inline std::vector<WhiteBalanceSample> analyze(const std::vector<Probe>& probes, std::int64_t referenceFrame)
{
    std::vector<WhiteBalanceSample> output;
    if (probes.empty()) return output;
    std::size_t start = 0;
    while (start < probes.size()) {
        std::size_t end = start + 1;
        while (end < probes.size() && !compare(probes[end - 1], probes[end]).cut) ++end;
        std::size_t reference = start;
        if (referenceFrame >= probes[start].sourceFrame && referenceFrame <= probes[end - 1].sourceFrame) {
            for (std::size_t i = start; i < end; ++i)
                if (std::abs(probes[i].sourceFrame - referenceFrame) < std::abs(probes[reference].sourceFrame - referenceFrame)) reference = i;
        }
        std::vector<WhiteBalanceSample> segment;
        double heldR = 0, heldB = 0;
        for (std::size_t i = start; i < end; ++i) {
            const auto match = compare(probes[reference], probes[i]);
            if (match.confidence >= .33) { heldR = match.red; heldB = match.blue; }
            segment.push_back({probes[i].sourceFrame, heldR, heldB, match.confidence, i == start});
        }
        // Symmetric three-sample smoothing avoids a causal delay. No blending
        // across cuts; anchor the selected reference exactly at identity.
        auto smoothed = segment;
        for (std::size_t i = 1; i + 1 < segment.size(); ++i) {
            if (segment[i].confidence < .33) continue;
            smoothed[i].logRed = (segment[i - 1].logRed + 2 * segment[i].logRed + segment[i + 1].logRed) / 4;
            smoothed[i].logBlue = (segment[i - 1].logBlue + 2 * segment[i].logBlue + segment[i + 1].logBlue) / 4;
        }
        for (std::size_t i = 1; i < smoothed.size(); ++i) {
            if (smoothed[i].confidence < .33) {
                smoothed[i].logRed = smoothed[i - 1].logRed;
                smoothed[i].logBlue = smoothed[i - 1].logBlue;
            }
        }
        const auto anchor = smoothed[reference - start];
        for (auto s : smoothed) {
            s.logRed -= anchor.logRed; s.logBlue -= anchor.logBlue;
            output.push_back(s);
        }
        start = end;
    }
    WhiteBalanceStabilization sanitized;
    sanitized.samples = std::move(output);
    return sanitizeWhiteBalance(std::move(sanitized)).samples;
}
inline std::array<double, 3> gains(const WhiteBalanceStabilization& effect, double sourceFrame)
{
    if (!effect.enabled || effect.strength <= 0 || effect.samples.empty()) return {1, 1, 1};
    auto next = std::upper_bound(effect.samples.begin(), effect.samples.end(), sourceFrame,
        [](double frame, const auto& s) { return frame < s.sourceFrame; });
    auto sample = next == effect.samples.begin() ? *next : *std::prev(next);
    if (next != effect.samples.end() && next != effect.samples.begin() && !next->sceneStart) {
        double t = (sourceFrame - sample.sourceFrame) / (next->sourceFrame - sample.sourceFrame);
        sample.logRed += t * (next->logRed - sample.logRed);
        sample.logBlue += t * (next->logBlue - sample.logBlue);
    }
    const double r = std::exp(sample.logRed * effect.strength), b = std::exp(sample.logBlue * effect.strength);
    const double luma = .2126 * r + .7152 + .0722 * b;
    return {r / luma, 1.0 / luma, b / luma};
}
inline void apply(core::ImageBuffer* image, const WhiteBalanceStabilization& effect, double sourceFrame)
{
    const auto gain = gains(effect, sourceFrame);
    if (!image || image->empty() || gain == std::array<double, 3>{1, 1, 1}) return;
    std::array<std::array<std::uint8_t, 256>, 3> lut;
    for (int c = 0; c < 3; ++c) for (int v = 0; v < 256; ++v)
        lut[c][v] = static_cast<std::uint8_t>(std::lround(std::clamp(encoded(linear(v / 255.0) * gain[c]), 0.0, 1.0) * 255));
    for (int y = 0; y < image->size.height; ++y) for (int x = 0; x < image->size.width; ++x) {
        auto* p = image->bytes.data() + y * image->strideBytes + x * 4;
        for (int c = 0; c < 3; ++c) p[c] = lut[c][p[c]];
    }
}
}
