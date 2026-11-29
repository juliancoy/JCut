#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace jcut {
struct WhiteBalanceSample {
    std::int64_t sourceFrame = 0;
    double logRed = 0.0;
    double logBlue = 0.0;
    double confidence = 0.0;
    bool sceneStart = false;
};
struct WhiteBalanceStabilization {
    bool enabled = false;
    double strength = 1.0;
    std::int64_t referenceSourceFrame = 0;
    std::string analyzedSourcePath;
    bool analyzedIgnoreHdr10Plus = false;
    std::vector<WhiteBalanceSample> samples;
};
inline WhiteBalanceStabilization sanitizeWhiteBalance(WhiteBalanceStabilization value)
{
    value.strength = std::isfinite(value.strength) ? std::clamp(value.strength, 0.0, 1.0) : 1.0;
    value.referenceSourceFrame = std::max<std::int64_t>(0, value.referenceSourceFrame);
    std::erase_if(value.samples, [](const auto& s) {
        return s.sourceFrame < 0 || !std::isfinite(s.logRed) || !std::isfinite(s.logBlue) || !std::isfinite(s.confidence);
    });
    std::stable_sort(value.samples.begin(), value.samples.end(), [](const auto& a, const auto& b) { return a.sourceFrame < b.sourceFrame; });
    value.samples.erase(std::unique(value.samples.begin(), value.samples.end(), [](const auto& a, const auto& b) { return a.sourceFrame == b.sourceFrame; }), value.samples.end());
    for (auto& s : value.samples) {
        // Strong tungsten/AWB casts can exceed a 2x channel ratio. Keep a
        // finite safety bound without silently truncating valid corrections.
        s.logRed = std::clamp(s.logRed, -std::log(4.0), std::log(4.0));
        s.logBlue = std::clamp(s.logBlue, -std::log(4.0), std::log(4.0));
        s.confidence = std::clamp(s.confidence, 0.0, 1.0);
    }
    return value;
}
}
