#include "joverlay.h"

#include "imgui.h"

#include <atomic>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

int main(int argc, char** argv)
{
    bool clickThrough = true;
    std::string initial = "JTranslate is ready — send translated lines on standard input.";
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--interactive") clickThrough = false;
        else if (arg == "--text" && i + 1 < argc) initial = argv[++i];
        else if (arg == "--help") {
            std::cout << "Usage: JTranslate [--interactive] [--text TEXT]\n"
                         "Newline-delimited UTF-8 text on stdin updates the live overlay.\n";
            return 0;
        }
    }

    struct SharedInput {
        std::mutex mutex;
        std::string current;
        std::atomic<bool> stop{false};
    };
    auto input = std::make_shared<SharedInput>();
    input->current = initial;
    std::thread reader([input] {
        std::string line;
        while (!input->stop && std::getline(std::cin, line)) {
            if (!line.empty()) {
                std::lock_guard lock(input->mutex);
                input->current = std::move(line);
            }
        }
    });

    joverlay::WindowOptions options;
    options.title = "JTranslate";
    options.transparent = true;
    options.alwaysOnTop = true;
    options.clickThrough = clickThrough;
    joverlay::Style style;
    const int result = joverlay::runVulkanWindow(options, [&](double, int width, int height) {
        std::string text;
        {
            std::lock_guard lock(input->mutex);
            text = input->current;
        }
        joverlay::drawSubtitle(ImGui::GetBackgroundDrawList(),
            ImVec2(static_cast<float>(width), static_cast<float>(height)), text, style);
    });
    input->stop = true;
    if (reader.joinable()) reader.detach();
    return result;
}
