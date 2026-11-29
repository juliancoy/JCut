#include "joverlay.h"
#include "RtAudio.h"
#include "imgui.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>

namespace {
struct SharedInput {
    std::mutex textMutex;
    std::string current = "JTranslate is ready.";
    std::mutex audioMutex;
    std::vector<float> audio;
    std::atomic<bool> stop{false};
    std::atomic<float> peak{0.0f};
    std::atomic<unsigned long long> overflows{0};
};
struct Options {
    bool clickThrough = true, microphone = false, listDevices = false, hasInputDevice = false;
    unsigned int inputDevice = 0, sampleRate = 16000, bufferFrames = 512;
    double chunkSeconds = 3.0;
    RtAudio::Api api = RtAudio::UNSPECIFIED;
    std::string speechCommand;
    std::string initial = "JTranslate is ready — send translated lines on standard input.";
};

bool parseApi(const std::string& value, RtAudio::Api* api) {
    if (value == "unspecified") *api = RtAudio::UNSPECIFIED;
    else if (value == "alsa") *api = RtAudio::LINUX_ALSA;
    else if (value == "pulse") *api = RtAudio::LINUX_PULSE;
    else if (value == "jack") *api = RtAudio::UNIX_JACK;
    else return false;
    return true;
}
void printDevices(RtAudio& audio) {
    for (const unsigned int id : audio.getDeviceIds()) {
        const auto info = audio.getDeviceInfo(id);
        if (info.inputChannels == 0) continue;
        std::cout << '[' << id << "] " << info.name << " inputs=" << info.inputChannels;
        if (info.isDefaultInput) std::cout << " default-input";
        std::cout << '\n';
    }
}
int captureCallback(void*, void* inputBuffer, unsigned int frames, double,
                    RtAudioStreamStatus status, void* userData) {
    auto* state = static_cast<SharedInput*>(userData);
    const auto* input = static_cast<const float*>(inputBuffer);
    if (!state || !input) return 0;
    if (status) state->overflows.fetch_add(1, std::memory_order_relaxed);
    float peak = 0.0f;
    for (unsigned int i = 0; i < frames; ++i) peak = std::max(peak, std::abs(input[i]));
    state->peak.store(peak, std::memory_order_relaxed);
    // JTune's callback discipline: never wait on work owned by another thread.
    if (state->audioMutex.try_lock()) {
        state->audio.insert(state->audio.end(), input, input + frames);
        state->audioMutex.unlock();
    } else {
        state->overflows.fetch_add(1, std::memory_order_relaxed);
    }
    return 0;
}
void writeMonoWav(const std::filesystem::path& path, const std::vector<float>& samples,
                  unsigned int sampleRate) {
    std::ofstream out(path, std::ios::binary);
    const uint32_t dataBytes = static_cast<uint32_t>(samples.size() * sizeof(int16_t));
    const uint32_t riffBytes = 36 + dataBytes, fmtBytes = 16;
    const uint16_t format = 1, channels = 1, bits = 16, align = 2;
    const uint32_t byteRate = sampleRate * align;
    auto write = [&](const auto& value) { out.write(reinterpret_cast<const char*>(&value), sizeof(value)); };
    out.write("RIFF", 4); write(riffBytes); out.write("WAVEfmt ", 8); write(fmtBytes);
    write(format); write(channels); write(sampleRate); write(byteRate); write(align); write(bits);
    out.write("data", 4); write(dataBytes);
    for (const float sample : samples) {
        const int16_t pcm = static_cast<int16_t>(std::clamp(sample, -1.0f, 1.0f) * 32767.0f);
        write(pcm);
    }
}
std::string shellQuote(const std::string& value) {
    std::string quoted = "'";
    for (const char ch : value) quoted += ch == '\'' ? "'\\''" : std::string(1, ch);
    return quoted + "'";
}
std::string runSpeechCommand(std::string command, const std::filesystem::path& audioPath) {
    const std::string token = "{audio}", replacement = shellQuote(audioPath.string());
    std::size_t position = 0;
    bool replaced = false;
    while ((position = command.find(token, position)) != std::string::npos) {
        command.replace(position, token.size(), replacement);
        position += replacement.size(); replaced = true;
    }
    if (!replaced) command += ' ' + replacement;
    std::string output;
    if (FILE* pipe = popen(command.c_str(), "r")) {
        char buffer[1024];
        while (fgets(buffer, sizeof(buffer), pipe)) output += buffer;
        pclose(pipe);
    }
    while (!output.empty() && (output.back() == '\n' || output.back() == '\r')) output.pop_back();
    const std::size_t lastLine = output.find_last_of("\r\n");
    return lastLine == std::string::npos ? output : output.substr(lastLine + 1);
}
void microphoneWorker(const std::shared_ptr<SharedInput>& state, const Options& options) {
    const std::size_t chunkSamples = static_cast<std::size_t>(options.sampleRate * options.chunkSeconds);
    unsigned long long chunk = 0;
    while (!state->stop) {
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        std::vector<float> samples;
        {
            std::lock_guard lock(state->audioMutex);
            if (state->audio.size() < chunkSamples) continue;
            samples.assign(state->audio.begin(), state->audio.begin() + chunkSamples);
            state->audio.erase(state->audio.begin(), state->audio.begin() + chunkSamples);
        }
        const auto path = std::filesystem::temp_directory_path() /
            ("jtranslate-" + std::to_string(getpid()) + '-' + std::to_string(chunk++) + ".wav");
        writeMonoWav(path, samples, options.sampleRate);
        const std::string translated = runSpeechCommand(options.speechCommand, path);
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
        if (!translated.empty()) { std::lock_guard lock(state->textMutex); state->current = translated; }
    }
}
void usage() {
    std::cout << "Usage: JTranslate [--mic --speech-command CMD] [options]\n"
                 "  --list-devices\n  --api unspecified|alsa|pulse|jack\n"
                 "  --input-device ID\n  --sample-rate HZ\n  --buffer-frames N\n"
                 "  --chunk-seconds N\n"
                 "  --speech-command CMD  command prints translated text; {audio} is the WAV path\n"
                 "  --interactive         disable mouse pass-through\n"
                 "Without --mic, newline-delimited UTF-8 stdin updates the overlay.\n";
}
} // namespace

int main(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (arg == "--mic") options.microphone = true;
        else if (arg == "--list-devices") options.listDevices = true;
        else if (arg == "--interactive") options.clickThrough = false;
        else if (arg == "--text") options.initial = value();
        else if (arg == "--speech-command") options.speechCommand = value();
        else if (arg == "--input-device") { options.inputDevice = std::stoul(value()); options.hasInputDevice = true; }
        else if (arg == "--sample-rate") options.sampleRate = std::stoul(value());
        else if (arg == "--buffer-frames") options.bufferFrames = std::stoul(value());
        else if (arg == "--chunk-seconds") options.chunkSeconds = std::stod(value());
        else if (arg == "--api") { if (!parseApi(value(), &options.api)) { std::cerr << "Unknown audio API\n"; return 1; } }
        else if (arg == "--help") { usage(); return 0; }
        else { std::cerr << "Unknown option: " << arg << '\n'; usage(); return 1; }
    }
    auto state = std::make_shared<SharedInput>(); state->current = options.initial;
    std::unique_ptr<RtAudio> audio;
    std::thread inputThread, speechThread;
    try {
        if (options.listDevices || options.microphone) {
            audio = std::make_unique<RtAudio>(options.api);
            if (options.listDevices) { printDevices(*audio); return 0; }
            if (options.speechCommand.empty()) {
                std::error_code executableError;
                const auto executable =
                    std::filesystem::read_symlink("/proc/self/exe", executableError);
                const auto adapter = executable.parent_path().parent_path() /
                    "scripts/jtranslate_whisperx_docker.sh";
                if (executableError || !std::filesystem::exists(adapter)) {
                    std::cerr << "No --speech-command and bundled WhisperX adapter was not found\n";
                    return 1;
                }
                options.speechCommand = shellQuote(adapter.string()) + " {audio}";
                std::cerr << "Using bundled Docker WhisperX English translation adapter\n";
            }
            RtAudio::StreamParameters input;
            input.deviceId = options.hasInputDevice ? options.inputDevice : audio->getDefaultInputDevice();
            input.nChannels = 1; input.firstChannel = 0;
            unsigned int frames = options.bufferFrames;
            if (audio->openStream(nullptr, &input, RTAUDIO_FLOAT32, options.sampleRate,
                                  &frames, &captureCallback, state.get()) != RTAUDIO_NO_ERROR ||
                audio->startStream() != RTAUDIO_NO_ERROR) {
                std::cerr << "Could not open the RtAudio microphone stream\n"; return 2;
            }
            speechThread = std::thread(microphoneWorker, state, options);
            std::cerr << "JTranslate microphone device=" << input.deviceId
                      << " sample-rate=" << options.sampleRate << " buffer=" << frames << '\n';
        } else {
            inputThread = std::thread([state] { std::string line;
                while (!state->stop && std::getline(std::cin, line)) if (!line.empty()) {
                    std::lock_guard lock(state->textMutex); state->current = std::move(line);
                }
            });
        }
    } catch (const std::exception& exception) {
        std::cerr << "JTranslate audio error: " << exception.what() << '\n'; return 2;
    }
    joverlay::WindowOptions window{"JTranslate", 1280, 720, false, true, true, options.clickThrough};
    joverlay::Style style;
    const int result = joverlay::runVulkanWindow(window, [&](double, int width, int height) {
        std::string text; { std::lock_guard lock(state->textMutex); text = state->current; }
        joverlay::drawSubtitle(ImGui::GetBackgroundDrawList(),
            ImVec2(static_cast<float>(width), static_cast<float>(height)), text, style);
        if (options.microphone && !options.clickThrough) {
            ImGui::SetNextWindowBgAlpha(0.7f); ImGui::Begin("Microphone");
            ImGui::ProgressBar(std::min(1.0f, state->peak.load() * 4.0f), ImVec2(220, 0));
            ImGui::Text("Dropped callbacks: %llu", state->overflows.load()); ImGui::End();
        }
    });
    state->stop = true;
    if (audio && audio->isStreamRunning()) audio->stopStream();
    if (audio && audio->isStreamOpen()) audio->closeStream();
    if (speechThread.joinable()) speechThread.join();
    if (inputThread.joinable()) inputThread.detach();
    return result;
}
