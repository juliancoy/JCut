#include "jcut_imgui_panel_layout.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace jcut::imgui;

void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}
bool near(float a, float b) { return std::abs(a - b) < 0.01f; }
float right(const PanelLayout& panel) { return panel.pos.x + panel.size.x; }
float bottom(const PanelLayout& panel) { return panel.pos.y + panel.size.y; }

void checkBoundaries(const ShellLayout& layout, float width)
{
    const PanelLayout panels[]{layout.media, layout.preview, layout.inspector, layout.timeline};
    for (const auto& panel : panels) {
        require(panel.size.x > 0 && panel.size.y > 0, "panel collapsed");
    }
    for (int a = 0; a < 4; ++a) {
        for (int b = a + 1; b < 4; ++b) {
            require(right(panels[a]) <= panels[b].pos.x || right(panels[b]) <= panels[a].pos.x ||
                    bottom(panels[a]) <= panels[b].pos.y || bottom(panels[b]) <= panels[a].pos.y,
                    "panels overlap");
        }
    }
    if (width >= 1040) {
        require(near(bottom(layout.media), bottom(layout.preview)) &&
                near(bottom(layout.preview), bottom(layout.inspector)), "upper panels lost common boundary");
        require(near(layout.timeline.pos.x, layout.media.pos.x) &&
                near(right(layout.timeline), right(layout.inspector)), "timeline must span all columns");
        require(near(layout.dividers[2].bounds.size.x, layout.timeline.size.x), "divider must span all columns");
    } else if (width >= 760) {
        require(near(layout.preview.size.x, layout.timeline.size.x), "upper rows lost common width");
        require(near(layout.media.pos.y, layout.inspector.pos.y) &&
                near(bottom(layout.media), bottom(layout.inspector)), "lower panels lost common boundary");
    } else {
        for (const auto& panel : panels) {
            require(near(panel.pos.x, layout.preview.pos.x) &&
                    near(panel.size.x, layout.preview.size.x), "stacked panels lost common width");
        }
    }
}
} // namespace

int main()
{
    try {
        for (float width : {650.0f, 759.0f, 760.0f, 900.0f, 1039.0f, 1040.0f, 1600.0f}) {
            for (float height : {320.0f, 960.0f}) {
                jcut::imgui::PanelLayoutSettings settings;
                auto layout = jcut::imgui::computeShellLayout(settings, {20, 30}, {width, height}, 28);
                checkBoundaries(layout, width);
                // Drive every divider to both limits: neighboring panels must
                // remain aligned even when all flexible space belongs to one side.
                for (int i = 0; i < 3; ++i) {
                    const auto divider = layout.dividers[i];
                    const float sum = *divider.beforeWeight + *divider.afterWeight;
                    *divider.beforeWeight = sum;
                    *divider.afterWeight = 0;
                    layout = jcut::imgui::computeShellLayout(settings, {20, 30}, {width, height}, 28);
                    checkBoundaries(layout, width);
                    *divider.beforeWeight = 0;
                    *divider.afterWeight = sum;
                    layout = jcut::imgui::computeShellLayout(settings, {20, 30}, {width, height}, 28);
                    checkBoundaries(layout, width);
                }
            }
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "Panel boundaries hold across breakpoints and divider limits.\n";
}
