#include "joverlay.h"

#include "imgui.h"

#include <algorithm>
#include <iostream>
#include <string>

int main(int argc, char** argv)
{
    if (argc < 2 || std::string(argv[1]) == "--help") {
        std::cout << "Usage: JKaraoke TRACK.json [--windowed]\n"
                     "Track schema: {title, artist, audio, cues:[{start,end,text}]}\n";
        return argc < 2 ? 1 : 0;
    }
    bool fullscreen = true;
    for (int i = 2; i < argc; ++i) if (std::string(argv[i]) == "--windowed") fullscreen = false;
    joverlay::Track track;
    std::string error;
    if (!joverlay::loadTrack(argv[1], &track, &error)) {
        std::cerr << "JKaraoke: " << error << '\n';
        return 1;
    }
    joverlay::WindowOptions options;
    options.title = track.title.empty() ? "JKaraoke" : "JKaraoke — " + track.title;
    options.fullscreen = fullscreen;
    joverlay::Style style;
    style.fontPixels = 52.0f;
    style.bottomMargin = 120.0f;
    style.boxWidth = 1200.0f;
    return joverlay::runVulkanWindow(options, [&](double elapsed, int width, int height) {
        ImDrawList* draw = ImGui::GetBackgroundDrawList();
        const ImVec2 display(static_cast<float>(width), static_cast<float>(height));
        if (const joverlay::Cue* cue = joverlay::activeCue(track, elapsed)) {
            const double duration = std::max(0.001, cue->endSeconds - cue->startSeconds);
            const float progress = static_cast<float>((elapsed - cue->startSeconds) / duration);
            joverlay::drawSubtitle(draw, display, cue->text, style, progress);
        }
        const std::string heading = track.artist.empty() ? track.title : track.title + " — " + track.artist;
        draw->AddText(ImVec2(32, 28), IM_COL32(220, 230, 245, 210), heading.c_str());
        const std::string clock = std::to_string(static_cast<int>(elapsed / 60.0)) + ":" +
            (static_cast<int>(elapsed) % 60 < 10 ? "0" : "") + std::to_string(static_cast<int>(elapsed) % 60);
        draw->AddText(ImVec2(32, 52), IM_COL32(150, 165, 185, 190), clock.c_str());
    });
}
