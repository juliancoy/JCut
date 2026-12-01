#pragma once

#include <chrono>
#include <functional>
#include <string>
#include <vector>

struct ImDrawList;
struct ImVec2;

namespace joverlay {

struct Style {
    float fontPixels = 42.0f;
    float centerX = -1.0f;
    float centerY = -1.0f;
    float bottomMargin = 72.0f;
    float boxWidth = 900.0f;
    float paddingX = 18.0f;
    float paddingY = 12.0f;
    float cornerRadius = 10.0f;
    unsigned int textColor = 0xffffffffu;
    unsigned int highlightTextColor = 0xff18f2ffu;
    unsigned int backgroundColor = 0xb8000000u;
    unsigned int shadowColor = 0xc8000000u;
};

struct Cue {
    double startSeconds = 0.0;
    double endSeconds = 0.0;
    std::string text;
};

struct Track {
    std::string title;
    std::string artist;
    std::string audioPath;
    std::vector<Cue> cues;
};

struct Texture {
    void* id = nullptr;
    int width = 0;
    int height = 0;
};

struct WindowOptions {
    std::string title;
    int width = 1280;
    int height = 720;
    bool fullscreen = false;
    bool transparent = false;
    bool alwaysOnTop = false;
    bool clickThrough = false;
};

using FrameCallback = std::function<void(double, int, int)>;
inline constexpr int WindowModeChanged = 100;

int runVulkanWindow(const WindowOptions& options, const FrameCallback& frame);
void setWordsOnlyWindowMode(bool enabled);
void requestWindowClose();
Texture loadTexture(const std::string& path);
void drawSubtitle(ImDrawList* drawList,
                  const ImVec2& displaySize,
                  const std::string& text,
                  const Style& style,
                  float progress = -1.0f,
                  const std::vector<std::string>& highlightedTerms = {});

bool loadTrack(const std::string& path, Track* track, std::string* error);
const Cue* activeCue(const Track& track, double seconds);

} // namespace joverlay
