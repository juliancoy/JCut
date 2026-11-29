#pragma once

struct InspectorIconSpec {
    const char* label;
    const char* tooltip;
};

constexpr InspectorIconSpec kInspectorIcons[] = {
#define JCUT_INSPECTOR_TAB(label, icon, tooltip) {label, tooltip},
#include "inspector_tab_catalog.inc"
#undef JCUT_INSPECTOR_TAB
};

struct InspectorPageSpec {
    const char* key;
    const char* iconLabel;
};

// Preserve the ImGui pages, using the Qt artwork for their corresponding tools.
constexpr InspectorPageSpec kInspectorPages[] = {
    {"Grade", "Grade"}, {"Opacity", "Opacity"}, {"Effects", "Effects"},
    {"Masks", "Masks"}, {"Corrections", "Corrections"}, {"Titles", "Text"},
    {"Sync", "Sync"}, {"Transform", "Transform"}, {"Transcript", "Transcript"},
    {"Speakers", "Speakers"}, {"Properties", "Properties"}, {"Clips", "Clips"},
    {"History", "History"}, {"Tracks", "Tracks"}, {"Preview", "Preview"},
    {"Audio", "Audio"}, {"Jobs", "Jobs"}, {"AI Assist", "AI Assist"},
    {"Access", "Access"}, {"Project", "Projects"}, {"Clip", "Properties"},
    {"Output", "Output"}, {"Scopes", "Grade"}, {"Pipeline", "Pipeline"},
    {"System", "System"}, {"Projects", "Projects"}, {"Preferences", "Preferences"},
};

// Returns the width reserved for the right-hand rail. The content and rail have
// independent scrolling, so the navigation remains reachable on long pages.
float drawInspectorNavigation(ShellState* state, const ImVec2& origin,
                              const ImVec2& available, bool revealSelection)
{
    const float scale = ImGui::GetFontSize() / kDefaultUiFontSize;
    const float previousWidth = (state->inspectorRailExpanded ? 156.0f : 48.0f) * scale;
    const ImVec2 end(origin.x + available.x, origin.y + available.y);
    // Keep the expanded rail under a pressed button/scrollbar until release;
    // otherwise it would collapse between mouse-down and mouse-up.
    const ImGuiHoveredFlags hoverFlags = ImGuiHoveredFlags_ChildWindows |
        (state->inspectorRailExpanded ? ImGuiHoveredFlags_AllowWhenBlockedByActiveItem : 0);
    state->inspectorRailExpanded = ImGui::IsWindowHovered(hoverFlags) &&
        ImGui::IsMouseHoveringRect(ImVec2(end.x - previousWidth, origin.y), end);
    const float width = std::min(available.x,
        (state->inspectorRailExpanded ? 156.0f : 48.0f) * scale);
    ImGui::SetCursorScreenPos(ImVec2(end.x - width, origin.y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    if (ImGui::BeginChild("InspectorNavigation", ImVec2(width, available.y))) {
        for (const auto& page : kInspectorPages) {
            const bool selected = state->activeInspectorTab == page.key;
            std::size_t iconIndex = 0;
            while (iconIndex + 1 < std::size(kInspectorIcons) &&
                   std::strcmp(kInspectorIcons[iconIndex].label, page.iconLabel) != 0) {
                ++iconIndex;
            }
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            const ImVec2 size(ImGui::GetContentRegionAvail().x, 42.0f * scale);
            ImGui::PushID(page.key);
            ImGui::PushStyleColor(ImGuiCol_Button, selected
                ? IM_COL32(38, 56, 74, 255) : IM_COL32(18, 25, 34, 255));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(33, 48, 68, 255));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(38, 56, 74, 255));
            ImGui::PushStyleColor(ImGuiCol_Border, selected
                ? IM_COL32(67, 86, 108, 255) : IM_COL32(46, 59, 74, 255));
            if (ImGui::Button("##InspectorPage", size)) {
                state->activeInspectorTab = page.key;
                saveUiPreferences(*state);
            }
            ImGui::PopStyleColor(4);
            const float iconSize = 20.0f * scale;
            const float left = state->inspectorRailExpanded
                ? pos.x + 10.0f * scale : pos.x + (size.x - iconSize) * 0.5f;
            const ImVec2 iconPos(left, pos.y + (size.y - iconSize) * 0.5f);
            auto* draw = ImGui::GetWindowDrawList();
            if (state->inspectorIconTextureId) {
                const float count = static_cast<float>(std::size(kInspectorIcons));
                draw->AddImage(state->inspectorIconTextureId, iconPos,
                    ImVec2(iconPos.x + iconSize, iconPos.y + iconSize),
                    ImVec2(iconIndex / count, 0), ImVec2((iconIndex + 1) / count, 1));
            } else {
                // Still identifiable if GPU texture allocation fails.
                draw->AddText(iconPos, IM_COL32_WHITE, page.key, page.key + 1);
            }
            if (state->inspectorRailExpanded) {
                const char* label = std::strcmp(page.key, "Titles") == 0 ? "Text" : page.key;
                draw->AddText(ImVec2(left + iconSize + 9.0f * scale,
                    pos.y + (size.y - ImGui::GetFontSize()) * 0.5f), IM_COL32_WHITE, label);
            }
            if (ImGui::IsItemHovered()) {
                draw->AddLine(ImVec2(pos.x + size.x - 3, pos.y + 10 * scale),
                    ImVec2(pos.x + size.x - 3, pos.y + size.y - 10 * scale),
                    IM_COL32(143, 184, 232, 255), 2.0f);
                const char* tooltip = kInspectorIcons[iconIndex].tooltip;
                if (std::strcmp(page.key, "Scopes") == 0)
                    tooltip = "Scopes: preview luma and RGB histograms";
                else if (std::strcmp(page.key, "Project") == 0)
                    tooltip = "Project: current project settings";
                else if (std::strcmp(page.key, "Clip") == 0)
                    tooltip = "Clip: selected clip settings";
                ImGui::SetTooltip("%s", tooltip);
            }
            if (revealSelection && selected) ImGui::SetScrollHereY(0.5f);
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(4);
    return width;
}
