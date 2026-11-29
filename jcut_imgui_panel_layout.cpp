#include "jcut_imgui_panel_layout.h"

#include <algorithm>
#include <string>

namespace jcut::imgui {
namespace {

template <std::size_t N>
std::array<float, N> panelAxisSizes(const std::array<float, N>& weights,
                                  float extent, float minimum, float* flexible)
{
    extent = std::max(0.0f, extent);
    minimum = std::min(minimum, extent / N);
    *flexible = std::max(0.0f, extent - minimum * N);
    std::array<float, N> sizes{};
    for (std::size_t i = 0; i < N; ++i) sizes[i] = minimum + *flexible * weights[i];
    return sizes;
}

} // namespace

ShellLayout computeShellLayout(PanelLayoutSettings& settings,
                               ImVec2 viewportPosition, ImVec2 viewportSize,
                               float menuHeight)
{
    const float top = viewportPosition.y + menuHeight + kShellGap;
    const float left = viewportPosition.x + kShellGap;
    const float height = std::max(1.0f, viewportPosition.y + viewportSize.y -
        kStatusBarHeight - kShellGap - top);
    const float width = std::max(1.0f, viewportSize.x - 2.0f * kShellGap);
    ShellLayout layout;
    float flexibleX = 0.0f, flexibleY = 0.0f;
    if (viewportSize.x < 760.0f) {
        const float gap = kShellGap * 0.6f;
        const auto rows = panelAxisSizes(settings.narrowRows, height - 3 * gap, 70.0f, &flexibleY);
        std::array<PanelLayout*, 4> panels{
            &layout.preview, &layout.timeline, &layout.media, &layout.inspector};
        float y = top;
        for (std::size_t i = 0; i < panels.size(); ++i) {
            *panels[i] = {{left, y}, {width, rows[i]}};
            y += rows[i];
            if (i < 3) {
                layout.dividers[i] = {{{left, y}, {width, gap}}, false,
                    &settings.narrowRows[i], &settings.narrowRows[i + 1], flexibleY};
                y += gap;
            }
        }
    } else if (viewportSize.x < 1040.0f) {
        const auto rows = panelAxisSizes(settings.mediumRows, height - 2 * kShellGap, 90.0f, &flexibleY);
        const auto columns = panelAxisSizes(settings.mediumColumns, width - kShellGap, 160.0f, &flexibleX);
        const float timelineTop = top + rows[0] + kShellGap;
        const float lowerTop = timelineTop + rows[1] + kShellGap;
        layout.preview = {{left, top}, {width, rows[0]}};
        layout.timeline = {{left, timelineTop}, {width, rows[1]}};
        layout.media = {{left, lowerTop}, {columns[0], rows[2]}};
        layout.inspector = {{left + columns[0] + kShellGap, lowerTop}, {columns[1], rows[2]}};
        layout.dividers = {{
            {{{left, top + rows[0]}, {width, kShellGap}}, false,
                &settings.mediumRows[0], &settings.mediumRows[1], flexibleY},
            {{{left, timelineTop + rows[1]}, {width, kShellGap}}, false,
                &settings.mediumRows[1], &settings.mediumRows[2], flexibleY},
            {{{left + columns[0], lowerTop}, {kShellGap, rows[2]}}, true,
                &settings.mediumColumns[0], &settings.mediumColumns[1], flexibleX}
        }};
    } else {
        const auto columns = panelAxisSizes(settings.wideColumns, width - 2 * kShellGap, 180.0f, &flexibleX);
        const auto rows = panelAxisSizes(settings.wideRows, height - kShellGap, 100.0f, &flexibleY);
        const float centerLeft = left + columns[0] + kShellGap;
        const float inspectorLeft = centerLeft + columns[1] + kShellGap;
        layout.media = {{left, top}, {columns[0], rows[0]}};
        layout.preview = {{centerLeft, top}, {columns[1], rows[0]}};
        layout.inspector = {{inspectorLeft, top}, {columns[2], rows[0]}};
        layout.timeline = {{left, top + rows[0] + kShellGap}, {width, rows[1]}};
        layout.dividers = {{
            {{{centerLeft - kShellGap, top}, {kShellGap, rows[0]}}, true,
                &settings.wideColumns[0], &settings.wideColumns[1], flexibleX},
            {{{inspectorLeft - kShellGap, top}, {kShellGap, rows[0]}}, true,
                &settings.wideColumns[1], &settings.wideColumns[2], flexibleX},
            {{{left, top + rows[0]}, {width, kShellGap}}, false,
                &settings.wideRows[0], &settings.wideRows[1], flexibleY}
        }};
    }
    return layout;
}

bool drawPanelDividers(const ShellLayout& layout)
{
    bool saveRequested = false;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    for (std::size_t i = 0; i < layout.dividers.size(); ++i) {
        const auto& divider = layout.dividers[i];
        if (divider.bounds.size.x <= 0 || divider.bounds.size.y <= 0) continue;
        const std::string name = "##PanelDivider" + std::to_string(i);
        ImGui::SetNextWindowPos(divider.bounds.pos);
        ImGui::SetNextWindowSize(divider.bounds.size);
        ImGui::Begin(name.c_str(), nullptr, ImGuiWindowFlags_NoDecoration |
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav |
            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::InvisibleButton("divider", divider.bounds.size);
        const bool active = ImGui::IsItemActive();
        const bool hovered = ImGui::IsItemHovered();
        if (active || hovered) {
            ImGui::SetMouseCursor(divider.vertical ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
        }
        if (active && divider.flexibleExtent > 0.0f) {
            const auto delta = ImGui::GetIO().MouseDelta;
            const float change = std::clamp(
                (divider.vertical ? delta.x : delta.y) / divider.flexibleExtent,
                -*divider.beforeWeight, *divider.afterWeight);
            *divider.beforeWeight += change;
            *divider.afterWeight -= change;
        }
        if (ImGui::IsItemDeactivated()) saveRequested = true;
        ImVec2 from = divider.bounds.pos;
        ImVec2 to = from;
        if (divider.vertical) {
            from.x += divider.bounds.size.x * 0.5f;
            to.x = from.x;
            to.y += divider.bounds.size.y;
        } else {
            from.y += divider.bounds.size.y * 0.5f;
            to.y = from.y;
            to.x += divider.bounds.size.x;
        }
        ImGui::GetWindowDrawList()->AddLine(from, to,
            ImGui::GetColorU32(active ? ImGuiCol_SeparatorActive :
                hovered ? ImGuiCol_SeparatorHovered : ImGuiCol_Separator), active || hovered ? 3.0f : 1.0f);
        ImGui::End();
    }
    ImGui::PopStyleVar(3);
    return saveRequested;
}

} // namespace jcut::imgui
