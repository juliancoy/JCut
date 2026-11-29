// HDR10+ scene curve interpretation (SMPTE ST 2094-40).
// The display adaptation in adaptHdr10PlusCurve is adapted from libplacebo's
// src/tone_mapping.c (https://github.com/haasn/libplacebo).
// This file is distributed under LGPL-2.1-or-later; see
// docs/libplacebo-LGPL-2.1.txt. It comes WITHOUT ANY WARRANTY,
// including MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>

extern "C" {
#include <libavutil/hdr_dynamic_metadata.h>
}

namespace jcut::color {

struct Hdr10PlusParameters {
    int mode = 0; // 0: static fallback, 1: scene peak, 2: authored Bezier curve
    float peakNits = 1000.0f;
    float kneeX = 0.0f;
    float kneeY = 0.0f;
    int degree = 1;
    std::array<float, 17> points{}; // Includes the implicit endpoints 0 and 1.
};

inline bool hdr10PlusRational(AVRational value, float maximum, float& out)
{
    if (value.den <= 0 || value.num < 0) return false;
    out = static_cast<float>(av_q2d(value));
    return std::isfinite(out) && out <= maximum;
}

// Adapt the authored display curve to a black-zero, 100-nit SDR display.
// libplacebo's ST 2094-40 display adaptation, evaluated once per frame.
inline void adaptHdr10PlusCurve(Hdr10PlusParameters& p, float targetNits)
{
    const float display = 100.0f;
    const float target = std::min(targetNits, p.peakNits);
    auto intercept = [&] {
        if (p.kneeX <= 0.0f || p.kneeY >= 1.0f) return 1.0f / p.degree;
        return std::min(p.kneeY * (1.0f - p.kneeX) /
            (p.kneeX * (1.0f - p.kneeY) * p.degree), 1.0f);
    };
    auto mix = [](float a, float b, float t) { return a + (b - a) * t; };
    if (display < target) {
        const float ratio = display / target;
        p.kneeX *= ratio;
        p.kneeY *= ratio;
        const float beta = p.degree * p.kneeX / (1.0f - p.kneeX);
        const float clipKnee = std::min(p.kneeX * p.peakNits / display, beta / (beta + 1.0f));
        p.kneeY = mix(clipKnee, p.kneeY, ratio);
        for (int i = 2; i <= p.degree; ++i) p.points[i] = mix(1.0f, p.points[i], ratio);
        p.points[1] = mix(intercept(), p.points[1], ratio);
    } else if (display > target && p.peakNits > target) {
        const float weight = std::pow(std::clamp(1.0f - (display - target) /
            (p.peakNits - target), 0.0f, 1.0f), 1.4f);
        p.kneeY *= target / display;
        p.kneeY = mix(p.kneeX * display / p.peakNits, p.kneeY, weight);
        for (int i = 2; i < p.degree; ++i)
            p.points[i] = mix(float(i) / p.degree, p.points[i], weight);
        p.points[1] = mix(intercept(), p.points[1], weight);
    }
    // A degree-one curve has no intermediate anchors to adapt.
    p.points[0] = 0.0f;
    p.points[p.degree] = 1.0f;
}

inline Hdr10PlusParameters hdr10PlusParameters(const AVFrame* frame)
{
    Hdr10PlusParameters p;
    if (!frame || frame->color_trc != AVCOL_TRC_SMPTE2084) return p;
    const auto* side = av_frame_get_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS);
    if (!side || side->size < sizeof(AVDynamicHDRPlus)) return p;
    const auto& metadata = *reinterpret_cast<const AVDynamicHDRPlus*>(side->data);
    // Regional windows and display peak grids require spatial processing.
    // Do not silently apply their first window as a whole-frame transform.
    if (metadata.application_version > 1 || metadata.num_windows != 1 ||
        metadata.targeted_system_display_actual_peak_luminance_flag ||
        metadata.mastering_display_actual_peak_luminance_flag) return p;
    const auto& window = metadata.params[0];
    if (window.color_saturation_mapping_flag) return p;
    float peak = 0.0f;
    for (const auto& value : window.maxscl) {
        float channel = 0.0f;
        if (!hdr10PlusRational(value, 1.0f, channel)) return p;
        peak = std::max(peak, channel);
    }
    if (window.num_distribution_maxrgb_percentiles > 15) return p;
    if (peak == 0.0f) {
        int lastPercentage = -1;
        for (int i = 0; i < window.num_distribution_maxrgb_percentiles; ++i) {
            const auto& percentile = window.distribution_maxrgb[i];
            float value = 0.0f;
            if (percentile.percentage > 100 || percentile.percentage <= lastPercentage ||
                !hdr10PlusRational(percentile.percentile, 1.0f, value) || value < peak) return p;
            lastPercentage = percentile.percentage;
            peak = value;
        }
    }
    if (peak <= 0.0f) return p;
    p.peakNits = std::max(100.0f, peak * 10000.0f);
    p.mode = 1;
    if (!window.tone_mapping_flag) return p;
    float target = 0.0f;
    if (!hdr10PlusRational(metadata.targeted_system_display_maximum_luminance, 10000.0f, target) ||
        target <= 0.0f || !hdr10PlusRational(window.knee_point_x, 1.0f, p.kneeX) ||
        !hdr10PlusRational(window.knee_point_y, 1.0f, p.kneeY) ||
        window.num_bezier_curve_anchors > (metadata.application_version == 1 ? 9 : 15)) return {};
    p.degree = window.num_bezier_curve_anchors + 1;
    float previous = 0.0f;
    for (int i = 1; i < p.degree; ++i) {
        if (!hdr10PlusRational(window.bezier_curve_anchors[i - 1], 1.0f, p.points[i]) ||
            p.points[i] < previous) return {};
        previous = p.points[i];
    }
    p.points[p.degree] = 1.0f;
    p.mode = 2;
    adaptHdr10PlusCurve(p, target);
    return p;
}

inline float hdr10PlusCurve(float normalized, const Hdr10PlusParameters& p)
{
    const float x = std::clamp(normalized, 0.0f, 1.0f);
    if (x <= p.kneeX && p.kneeX > 0.0f) return x * p.kneeY / p.kneeX;
    if (p.kneeX >= 1.0f) return p.kneeY;
    const float t = (x - p.kneeX) / (1.0f - p.kneeX);
    auto points = p.points;
    // de Casteljau evaluation avoids the cancellation of power-basis polynomials.
    for (int remaining = p.degree; remaining > 0; --remaining)
        for (int i = 0; i < remaining; ++i)
            points[i] += (points[i + 1] - points[i]) * t;
    return p.kneeY + (1.0f - p.kneeY) * points[0];
}

} // namespace jcut::color
