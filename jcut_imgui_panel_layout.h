#pragma once

#include "imgui.h"
#include <array>

namespace jcut::imgui {

inline constexpr float kShellGap = 10.0f;
inline constexpr float kStatusBarHeight = 28.0f;

// Proportions of the space left after each panel's minimum size.
struct PanelLayoutSettings {
    std::array<float, 3> wideColumns{0.13f, 0.72f, 0.15f};
    std::array<float, 2> wideRows{0.70f, 0.30f};
    std::array<float, 3> mediumRows{0.52f, 0.23f, 0.25f};
    std::array<float, 2> mediumColumns{0.50f, 0.50f};
    std::array<float, 4> narrowRows{0.40f, 0.24f, 0.18f, 0.18f};
};

struct PanelLayout {
    ImVec2 pos;
    ImVec2 size;
};

struct PanelDivider {
    PanelLayout bounds;
    bool vertical = false;
    float* beforeWeight = nullptr;
    float* afterWeight = nullptr;
    float flexibleExtent = 0.0f;
};

struct ShellLayout {
    PanelLayout media;
    PanelLayout preview;
    PanelLayout inspector;
    PanelLayout timeline;
    std::array<PanelDivider, 3> dividers;
};

// Divider weight pointers borrow settings; consume the result before moving it.
ShellLayout computeShellLayout(PanelLayoutSettings& settings,
                               ImVec2 viewportPosition, ImVec2 viewportSize,
                               float menuHeight);
// Returns true when a divider drag finishes and preferences should be saved.
bool drawPanelDividers(const ShellLayout& layout);

} // namespace jcut::imgui
