#pragma once
#include <algorithm>
#include <cmath>

namespace jcut {
struct PeriodicSpeakerZoom {
    bool enabled = false;
    double intervalSeconds = 12.0;
    double transitionSeconds = 0.8;
    double holdSeconds = 3.0;
    double zoom = 1.5;
};
inline PeriodicSpeakerZoom sanitizePeriodicSpeakerZoom(PeriodicSpeakerZoom e) {
    auto finite = [](double v, double fallback) { return std::isfinite(v) ? v : fallback; };
    e.intervalSeconds = std::clamp(finite(e.intervalSeconds, 12), 2.0, 120.0);
    e.transitionSeconds = std::clamp(finite(e.transitionSeconds, .8), .1, e.intervalSeconds / 4);
    e.holdSeconds = std::clamp(finite(e.holdSeconds, 3), 0.0, e.intervalSeconds - 2 * e.transitionSeconds);
    e.zoom = std::clamp(finite(e.zoom, 1.5), 1.0, 3.0);
    return e;
}
struct SpeakerZoomEnvelope { double amount = 0; double anchorSeconds = 0; };
inline SpeakerZoomEnvelope periodicSpeakerZoomEnvelope(PeriodicSpeakerZoom settings, double seconds) {
    const auto e = sanitizePeriodicSpeakerZoom(settings);
    if (!e.enabled || !std::isfinite(seconds) || seconds < 0) return {};
    const double cycle = std::floor(seconds / e.intervalSeconds) * e.intervalSeconds;
    const double wide = e.intervalSeconds - 2 * e.transitionSeconds - e.holdSeconds;
    const double t = seconds - cycle - wide;
    auto ease = [](double x) { x = std::clamp(x, 0.0, 1.0); return x * x * (3 - 2 * x); };
    const double amount = t < 0 ? 0 : t < e.transitionSeconds ? ease(t / e.transitionSeconds)
        : t < e.transitionSeconds + e.holdSeconds ? 1
        : ease((2 * e.transitionSeconds + e.holdSeconds - t) / e.transitionSeconds);
    return {amount, cycle + wide};
}
}
