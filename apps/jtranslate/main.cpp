#include "joverlay.h"
#include "RtAudio.h"
#include "imgui.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <csignal>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
struct TranslatedText {
    std::string english;
    std::string spanish;
    std::string chinese;
};
enum class TranscriptionBackend { LocalLargeV3, OpenAI };
struct SharedInput {
    std::mutex textMutex;
    TranslatedText current{"JTranslate is ready.", {}, {}};
    std::mutex audioMutex;
    std::vector<float> audio;
    std::atomic<bool> stop{false};
    std::atomic<float> peak{0.0f};
    std::atomic<unsigned long long> overflows{0};
    std::atomic<unsigned long long> captureDrops{0};
    std::atomic<bool> monitor{false};
    std::atomic<int> visibleWords{18};
    std::atomic<float> processingSeconds{1.25f};
    std::atomic<TranscriptionBackend> transcriptionBackend{TranscriptionBackend::LocalLargeV3};
    std::mutex backendMutex;
    std::string openaiApiKey;
    std::string openaiRealtimeScript;
    std::string backendStatus = "Local service ready";
    std::atomic<bool> backendConnected{false};
    std::atomic<bool> openaiConnectionRequested{false};
    std::atomic<bool> voiceActive{false};
    std::atomic<bool> voiceCalibrating{true};
    std::atomic<bool> audioSending{false};
    std::atomic<unsigned long long> sentSamples{0};
    std::atomic<unsigned long long> withheldSamples{0};
    std::atomic<float> voiceRms{0.0f};
    std::atomic<float> voiceThreshold{0.0f};
    std::mutex spectrumMutex;
    std::vector<float> spectrumSamples;
};
struct Options {
    bool clickThrough = true, microphone = false, listDevices = false;
    bool hasInputDevice = false, hasOutputDevice = false;
    unsigned int inputDevice = 0, outputDevice = 0, sampleRate = 16000, bufferFrames = 512;
    double chunkSeconds = 1.25;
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
int captureCallback(void* outputBuffer, void* inputBuffer, unsigned int frames, double,
                    RtAudioStreamStatus status, void* userData) {
    auto* state = static_cast<SharedInput*>(userData);
    const auto* input = static_cast<const float*>(inputBuffer);
    if (!state || !input) return 0;
    if (status) state->overflows.fetch_add(1, std::memory_order_relaxed);
    float peak = 0.0f;
    for (unsigned int i = 0; i < frames; ++i) peak = std::max(peak, std::abs(input[i]));
    state->peak.store(peak, std::memory_order_relaxed);
    auto* output = static_cast<float*>(outputBuffer);
    if (output) {
        if (state->monitor.load(std::memory_order_relaxed)) {
            std::copy(input, input + frames, output);
        } else {
            std::fill(output, output + frames, 0.0f);
        }
    }
    // JTune's callback discipline: never wait on work owned by another thread.
    if (state->audioMutex.try_lock()) {
        state->audio.insert(state->audio.end(), input, input + frames);
        state->audioMutex.unlock();
    } else {
        state->captureDrops.fetch_add(1, std::memory_order_relaxed);
    }
    if (state->spectrumMutex.try_lock()) {
        state->spectrumSamples.insert(state->spectrumSamples.end(), input, input + frames);
        constexpr std::size_t kSpectrumWindow = 2048;
        if (state->spectrumSamples.size() > kSpectrumWindow) {
            state->spectrumSamples.erase(
                state->spectrumSamples.begin(),
                state->spectrumSamples.end() - kSpectrumWindow);
        }
        state->spectrumMutex.unlock();
    }
    return 0;
}

struct DeviceEntry { unsigned int id; std::string name; unsigned int inputs; unsigned int outputs; };
std::vector<DeviceEntry> enumerateDevices(RtAudio::Api api) {
    RtAudio audio(api);
    std::vector<DeviceEntry> devices;
    for (const unsigned int id : audio.getDeviceIds()) {
        const auto info = audio.getDeviceInfo(id);
        devices.push_back({id, "[" + std::to_string(id) + "] " + info.name,
                           info.inputChannels, info.outputChannels});
    }
    return devices;
}
RtAudio::Api effectiveApi(RtAudio::Api requested) {
#ifdef __linux__
    if (requested == RtAudio::UNSPECIFIED) {
        std::vector<RtAudio::Api> compiled;
        RtAudio::getCompiledApi(compiled);
        if (std::find(compiled.begin(), compiled.end(), RtAudio::LINUX_PULSE) != compiled.end())
            return RtAudio::LINUX_PULSE;
    }
#endif
    return requested;
}
std::vector<float> spectrumForDisplay(SharedInput& state, unsigned int sampleRate) {
    std::vector<float> samples;
    { std::lock_guard lock(state.spectrumMutex); samples = state.spectrumSamples; }
    constexpr int bins = 64;
    std::vector<float> spectrum(bins, 0.0f);
    if (samples.size() < 128) return spectrum;
    const double nyquist = sampleRate * 0.5;
    for (int bin = 0; bin < bins; ++bin) {
        const double t = static_cast<double>(bin) / (bins - 1);
        const double frequency = 50.0 * std::pow(std::max(1.0, nyquist / 50.0), t);
        double real = 0.0, imaginary = 0.0;
        for (std::size_t i = 0; i < samples.size(); ++i) {
            const double window = 0.5 - 0.5 * std::cos(2.0 * M_PI * i / (samples.size() - 1));
            const double phase = 2.0 * M_PI * frequency * i / sampleRate;
            real += samples[i] * window * std::cos(phase);
            imaginary -= samples[i] * window * std::sin(phase);
        }
        const double magnitude = std::sqrt(real * real + imaginary * imaginary) / samples.size();
        spectrum[bin] = static_cast<float>(std::clamp((20.0 * std::log10(magnitude + 1e-7) + 80.0) / 80.0, 0.0, 1.0));
    }
    return spectrum;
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
void openExternalUrl(const std::string& url) {
    std::thread([url] {
        const std::string command = "xdg-open " + shellQuote(url) + " >/dev/null 2>&1";
        const int exitCode = std::system(command.c_str());
        (void)exitCode;
    }).detach();
}
std::filesystem::path apiKeyPath() {
    if (const char* config = std::getenv("XDG_CONFIG_HOME"))
        return std::filesystem::path(config) / "JCut/jtranslate-openai-key";
    if (const char* home = std::getenv("HOME"))
        return std::filesystem::path(home) / ".config/JCut/jtranslate-openai-key";
    return {};
}
std::string loadApiKey() {
    std::ifstream input(apiKeyPath());
    std::string key;
    std::getline(input, key);
    return key;
}
bool saveApiKey(const std::string& key) {
    const auto path = apiKeyPath();
    if (path.empty()) return false;
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) return false;
    const int descriptor = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (descriptor < 0) return false;
    const std::string contents = key + '\n';
    const bool written = write(descriptor, contents.data(), contents.size()) ==
        static_cast<ssize_t>(contents.size());
    const bool secured = fchmod(descriptor, 0600) == 0;
    const bool closed = close(descriptor) == 0;
    return written && secured && closed;
}
void removeSavedApiKey() {
    std::error_code ignored;
    std::filesystem::remove(apiKeyPath(), ignored);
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
TranslatedText parseTranslation(const std::string& output) {
    try {
        const auto json = nlohmann::json::parse(output);
        return {json.value("english", ""), json.value("spanish", ""), json.value("chinese", "")};
    } catch (...) {
        return {output, {}, {}};
    }
}
struct RealtimeProcess {
    pid_t pid = -1;
    int input = -1;
    int output = -1;
    std::string pending;

    bool start(const std::string& script, const std::string& key) {
        int inputPipe[2], outputPipe[2];
        if (pipe(inputPipe) || pipe(outputPipe)) return false;
        pid = fork();
        if (pid == 0) {
            dup2(inputPipe[0], STDIN_FILENO);
            dup2(outputPipe[1], STDOUT_FILENO);
            close(inputPipe[0]); close(inputPipe[1]);
            close(outputPipe[0]); close(outputPipe[1]);
            setenv("OPENAI_API_KEY", key.c_str(), 1);
            execlp("python3", "python3", script.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }
        close(inputPipe[0]); close(outputPipe[1]);
        input = inputPipe[1]; output = outputPipe[0];
        fcntl(input, F_SETFL, fcntl(input, F_GETFL) | O_NONBLOCK);
        fcntl(output, F_SETFL, fcntl(output, F_GETFL) | O_NONBLOCK);
        return pid > 0;
    }

    void stop() {
        if (input >= 0) close(input);
        input = -1;
        if (pid > 0) {
            for (int i = 0; i < 30 && waitpid(pid, nullptr, WNOHANG) == 0; ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (waitpid(pid, nullptr, WNOHANG) == 0) { kill(pid, SIGTERM); waitpid(pid, nullptr, 0); }
        }
        if (output >= 0) close(output);
        output = -1; pid = -1; pending.clear();
    }

    bool send(const std::vector<float>& samples, unsigned int sampleRate) {
        if (input < 0 || samples.empty()) return false;
        const std::size_t count = samples.size() * 24000ULL / sampleRate;
        std::vector<int16_t> pcm(count);
        for (std::size_t i = 0; i < count; ++i) {
            const double source = static_cast<double>(i) * sampleRate / 24000.0;
            const std::size_t first = std::min(static_cast<std::size_t>(source), samples.size() - 1);
            const std::size_t second = std::min(first + 1, samples.size() - 1);
            const float value = samples[first] + static_cast<float>(source - first) * (samples[second] - samples[first]);
            pcm[i] = static_cast<int16_t>(std::clamp(value, -1.0f, 1.0f) * 32767.0f);
        }
        const auto bytes = reinterpret_cast<const char*>(pcm.data());
        const auto size = static_cast<ssize_t>(pcm.size() * sizeof(int16_t));
        return write(input, bytes, size) == size;
    }

    void receive(SharedInput& state) {
        char buffer[4096];
        for (ssize_t count; output >= 0 && (count = read(output, buffer, sizeof(buffer))) > 0;)
            pending.append(buffer, static_cast<std::size_t>(count));
        for (std::size_t newline; (newline = pending.find('\n')) != std::string::npos;) {
            const std::string line = pending.substr(0, newline);
            pending.erase(0, newline + 1);
            try {
                const auto json = nlohmann::json::parse(line);
                if (json.contains("status")) {
                    const std::string status = json.value("status", "disconnected");
                    state.backendConnected.store(status == "connected");
                    std::lock_guard lock(state.backendMutex);
                    state.backendStatus = json.value("message", status);
                    continue;
                }
                std::lock_guard lock(state.textMutex);
                state.current = {json.value("english", ""), json.value("spanish", ""),
                                 json.value("chinese", "")};
            } catch (...) {}
        }
    }
};
struct VoiceActivityGate {
    std::vector<float> preRoll;
    float noiseFloor = 0.0f;
    float lastRms = 0.0f;
    float lastThreshold = 0.0015f;
    std::size_t calibrationSamples = 0;
    std::size_t attackSamples = 0;
    std::size_t silenceSamples = 0;
    bool active = false;

    bool calibrating(unsigned int sampleRate) const {
        return calibrationSamples < sampleRate;
    }

    void remember(const std::vector<float>& samples, unsigned int sampleRate) {
        preRoll.insert(preRoll.end(), samples.begin(), samples.end());
        const std::size_t limit = static_cast<std::size_t>(sampleRate * 0.3f);
        if (preRoll.size() > limit)
            preRoll.erase(preRoll.begin(), preRoll.end() - limit);
    }

    std::vector<float> process(const std::vector<float>& samples, unsigned int sampleRate) {
        if (samples.empty()) return {};
        double energy = 0.0;
        float peak = 0.0f;
        for (const float sample : samples) {
            energy += sample * sample;
            peak = std::max(peak, std::abs(sample));
        }
        const float rms = static_cast<float>(std::sqrt(energy / samples.size()));
        lastRms = rms;
        if (calibrating(sampleRate)) {
            const double total = static_cast<double>(calibrationSamples + samples.size());
            noiseFloor = static_cast<float>((noiseFloor * calibrationSamples + rms * samples.size()) / total);
            calibrationSamples += samples.size();
            lastThreshold = std::max(0.0015f, noiseFloor * 2.5f);
            remember(samples, sampleRate);
            return {};
        }

        const float startThreshold = std::max(0.0015f, noiseFloor * 2.5f);
        const float releaseThreshold = std::max(0.0009f, noiseFloor * 1.5f);
        lastThreshold = active ? releaseThreshold : startThreshold;

        if (active) {
            const bool quiet = rms < releaseThreshold &&
                peak < std::max(0.003f, releaseThreshold * 2.0f);
            silenceSamples = quiet ? silenceSamples + samples.size() : 0;
            if (silenceSamples >= static_cast<std::size_t>(sampleRate * 0.5f)) {
                active = false;
                silenceSamples = 0;
                attackSamples = 0;
            }
            return samples;
        }

        const bool candidate = rms >= startThreshold &&
            peak >= std::max(0.004f, noiseFloor * 5.0f);
        if (candidate) {
            attackSamples += samples.size();
            if (attackSamples >= static_cast<std::size_t>(sampleRate * 0.15f)) {
                active = true;
                attackSamples = 0;
                std::vector<float> result;
                result.reserve(preRoll.size() + samples.size());
                result.insert(result.end(), preRoll.begin(), preRoll.end());
                result.insert(result.end(), samples.begin(), samples.end());
                preRoll.clear();
                return result;
            }
        } else {
            attackSamples = 0;
            noiseFloor = std::clamp(noiseFloor * 0.995f + rms * 0.005f, 0.0001f, 0.03f);
        }
        remember(samples, sampleRate);
        return {};
    }

    void reset() {
        preRoll.clear();
        noiseFloor = 0.0f;
        calibrationSamples = 0;
        attackSamples = 0;
        silenceSamples = 0;
        active = false;
    }
};
std::string tailWords(const std::string& text, int count) {
    std::istringstream stream(text);
    std::vector<std::string> words;
    for (std::string word; stream >> word;) words.push_back(std::move(word));
    const auto first = words.size() > static_cast<std::size_t>(count)
        ? words.size() - static_cast<std::size_t>(count) : 0;
    std::string result;
    for (std::size_t i = first; i < words.size(); ++i) {
        if (!result.empty()) result += ' ';
        result += words[i];
    }
    return result;
}
std::string tailUtf8Characters(const std::string& text, int count) {
    if (count <= 0) return {};
    std::size_t position = text.size();
    while (position > 0 && count-- > 0) {
        --position;
        while (position > 0 && (static_cast<unsigned char>(text[position]) & 0xc0) == 0x80) --position;
    }
    return text.substr(position);
}
void microphoneWorker(const std::shared_ptr<SharedInput>& state, const Options& options) {
    unsigned long long chunk = 0;
    RealtimeProcess realtime;
    VoiceActivityGate voiceGate;
    std::string activeKey;
    signal(SIGPIPE, SIG_IGN);
    while (!state->stop) {
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        const bool cloud = state->transcriptionBackend.load() == TranscriptionBackend::OpenAI;
        const std::size_t chunkSamples = cloud ? options.sampleRate / 10 : static_cast<std::size_t>(
            options.sampleRate * state->processingSeconds.load(std::memory_order_relaxed));
        if (cloud) {
            if (!state->openaiConnectionRequested.load()) {
                if (realtime.pid > 0) realtime.stop();
                voiceGate.reset();
                state->backendConnected.store(false);
                state->voiceActive.store(false);
                state->voiceCalibrating.store(true);
                state->audioSending.store(false);
                {
                    std::lock_guard lock(state->audioMutex);
                    state->audio.clear();
                }
                std::lock_guard lock(state->backendMutex);
                state->backendStatus = "Ready — press Connect GPT";
                continue;
            }
            std::string key, script;
            {
                std::lock_guard lock(state->backendMutex);
                key = state->openaiApiKey;
                script = state->openaiRealtimeScript;
            }
            if (key.empty() || script.empty()) {
                if (realtime.pid > 0) realtime.stop();
                voiceGate.reset();
                state->backendConnected.store(false);
                state->voiceCalibrating.store(true);
                state->audioSending.store(false);
                std::lock_guard lock(state->backendMutex);
                state->backendStatus = key.empty() ? "Enter an OpenAI API key" : "Realtime helper unavailable";
                continue;
            }
            if (realtime.pid <= 0 || key != activeKey) {
                realtime.stop();
                state->backendConnected.store(false);
                if (!realtime.start(script, key)) {
                    std::lock_guard lock(state->backendMutex);
                    state->backendStatus = "Could not start realtime translation";
                    continue;
                }
                activeKey = key;
                std::lock_guard lock(state->backendMutex);
                state->backendStatus = "Connecting three realtime translation sessions…";
            }
            realtime.receive(*state);
        } else if (realtime.pid > 0) {
            realtime.stop(); activeKey.clear();
            voiceGate.reset();
            state->backendConnected.store(false);
            state->voiceActive.store(false);
            state->audioSending.store(false);
            std::lock_guard lock(state->backendMutex);
            state->backendStatus = "Local service ready";
        }
        std::vector<float> samples;
        {
            std::lock_guard lock(state->audioMutex);
            if (state->audio.size() < chunkSamples) continue;
            samples.assign(state->audio.end() - chunkSamples, state->audio.end());
            state->audio.clear();
        }
        if (cloud) {
            std::vector<float> gated = voiceGate.process(samples, options.sampleRate);
            state->voiceActive.store(voiceGate.active);
            state->voiceCalibrating.store(voiceGate.calibrating(options.sampleRate));
            state->voiceRms.store(voiceGate.lastRms);
            state->voiceThreshold.store(voiceGate.lastThreshold);
            if (gated.empty()) {
                state->audioSending.store(false);
                state->withheldSamples.fetch_add(samples.size());
                realtime.receive(*state);
                continue;
            }
            if (gated.size() > samples.size())
                state->withheldSamples.fetch_sub(gated.size() - samples.size());
            state->sentSamples.fetch_add(gated.size());
            if (!realtime.send(gated, options.sampleRate)) {
                state->audioSending.store(false);
                const bool wasConnected = state->backendConnected.exchange(false);
                if (wasConnected) {
                    std::lock_guard lock(state->backendMutex);
                    state->backendStatus = "WebSocket audio stream disconnected";
                }
            } else {
                state->audioSending.store(true);
            }
            realtime.receive(*state);
            continue;
        }
        const auto path = std::filesystem::temp_directory_path() /
            ("jtranslate-" + std::to_string(getpid()) + '-' + std::to_string(chunk++) + ".wav");
        writeMonoWav(path, samples, options.sampleRate);
        const TranslatedText translated = parseTranslation(
            runSpeechCommand(options.speechCommand, path));
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
        if (!translated.english.empty()) {
            std::lock_guard lock(state->textMutex);
            state->current = translated;
        }
    }
    realtime.stop();
}
void usage() {
    std::cout << "Usage: JTranslate [--mic --speech-command CMD] [options]\n"
                 "  --list-devices\n  --api unspecified|alsa|pulse|jack\n"
                 "  --input-device ID\n  --output-device ID\n  --sample-rate HZ\n  --buffer-frames N\n"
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
        else if (arg == "--output-device") { options.outputDevice = std::stoul(value()); options.hasOutputDevice = true; }
        else if (arg == "--sample-rate") options.sampleRate = std::stoul(value());
        else if (arg == "--buffer-frames") options.bufferFrames = std::stoul(value());
        else if (arg == "--chunk-seconds") options.chunkSeconds = std::stod(value());
        else if (arg == "--api") { if (!parseApi(value(), &options.api)) { std::cerr << "Unknown audio API\n"; return 1; } }
        else if (arg == "--help") { usage(); return 0; }
        else { std::cerr << "Unknown option: " << arg << '\n'; usage(); return 1; }
    }
    auto state = std::make_shared<SharedInput>();
    state->current.english = options.initial;
    state->processingSeconds.store(static_cast<float>(options.chunkSeconds));
    std::unique_ptr<RtAudio> audio;
    std::thread inputThread, speechThread;
    std::vector<DeviceEntry> devices;
    int inputChoice = options.hasInputDevice ? static_cast<int>(options.inputDevice) : -1;
    int outputChoice = options.hasOutputDevice ? static_cast<int>(options.outputDevice) : -1;
    RtAudio::Api selectedApi = options.api;
    std::string audioStatus;
    auto stopAudio = [&] {
        if (audio && audio->isStreamRunning()) audio->stopStream();
        if (audio && audio->isStreamOpen()) audio->closeStream();
        audio.reset();
    };
    auto startAudio = [&]() -> bool {
        stopAudio();
        try {
            audio = std::make_unique<RtAudio>(effectiveApi(selectedApi));
            RtAudio::StreamParameters input, output;
            input.deviceId = inputChoice < 0 ? audio->getDefaultInputDevice() : static_cast<unsigned int>(inputChoice);
            output.deviceId = outputChoice < 0 ? audio->getDefaultOutputDevice() : static_cast<unsigned int>(outputChoice);
            input.nChannels = output.nChannels = 1;
            input.firstChannel = output.firstChannel = 0;
            unsigned int frames = options.bufferFrames;
            if (audio->openStream(&output, &input, RTAUDIO_FLOAT32, options.sampleRate,
                                  &frames, &captureCallback, state.get()) != RTAUDIO_NO_ERROR ||
                audio->startStream() != RTAUDIO_NO_ERROR) {
                audioStatus = "Could not open selected RtAudio stream";
                stopAudio(); return false;
            }
            audioStatus = "Running input " + std::to_string(input.deviceId) +
                " → output " + std::to_string(output.deviceId) +
                " (monitoring off)";
            return true;
        } catch (const std::exception& exception) {
            audioStatus = exception.what(); stopAudio(); return false;
        }
    };
    try {
        if (options.listDevices || options.microphone) {
            audio = std::make_unique<RtAudio>(effectiveApi(options.api));
            if (options.listDevices) { printDevices(*audio); return 0; }
            audio.reset();
            if (options.speechCommand.empty()) {
                std::error_code executableError;
                const auto executable =
                    std::filesystem::read_symlink("/proc/self/exe", executableError);
                const auto adapter = executable.parent_path().parent_path() /
                    "scripts/jtranslate_whisper_rest.sh";
                if (executableError || !std::filesystem::exists(adapter)) {
                    std::cerr << "No --speech-command and bundled Whisper REST adapter was not found\n";
                    return 1;
                }
                options.speechCommand = shellQuote(adapter.string()) + " {audio}";
                std::cerr << "Using local GPU Faster-Whisper Large-v3 at 127.0.0.1:8094\n";
            }
            {
                std::error_code executableError;
                const auto executable = std::filesystem::read_symlink("/proc/self/exe", executableError);
                const auto adapter = executable.parent_path().parent_path() /
                    "scripts/jtranslate_openai_realtime.py";
                if (!executableError && std::filesystem::exists(adapter))
                    state->openaiRealtimeScript = adapter.string();
                state->openaiApiKey = loadApiKey();
                if (const char* key = std::getenv("OPENAI_API_KEY")) state->openaiApiKey = key;
            }
            {
                std::lock_guard lock(state->textMutex);
                state->current = {"Listening for speech…", "Escuchando…", "正在聆听…"};
            }
            state->audio.reserve(static_cast<std::size_t>(options.sampleRate * options.chunkSeconds * 2.0));
            devices = enumerateDevices(effectiveApi(selectedApi));
            if (!startAudio()) { std::cerr << audioStatus << '\n'; return 2; }
            speechThread = std::thread(microphoneWorker, state, options);
            std::cerr << "JTranslate " << audioStatus << '\n';
        } else {
            inputThread = std::thread([state] { std::string line;
                while (!state->stop && std::getline(std::cin, line)) if (!line.empty()) {
                    std::lock_guard lock(state->textMutex); state->current = {std::move(line), {}, {}};
                }
            });
        }
    } catch (const std::exception& exception) {
        std::cerr << "JTranslate audio error: " << exception.what() << '\n'; return 2;
    }
    if (options.microphone) options.clickThrough = false;
    joverlay::WindowOptions window{"JTranslate", 1280, 720, false, false, false, options.clickThrough};
    joverlay::Style style;
    bool wordsOnly = false;
    float subtitleFontPixels = style.fontPixels;
    std::array<char, 512> apiKeyInput{};
    {
        std::lock_guard lock(state->backendMutex);
        std::strncpy(apiKeyInput.data(), state->openaiApiKey.c_str(), apiKeyInput.size() - 1);
    }
    int result = 0;
    do {
        window.transparent = wordsOnly;
        result = joverlay::runVulkanWindow(window, [&](double, int width, int height) {
        TranslatedText text; { std::lock_guard lock(state->textMutex); text = state->current; }
        const int visibleWords = state->visibleWords.load(std::memory_order_relaxed);
        text.english = tailWords(text.english, visibleWords);
        text.spanish = tailWords(text.spanish, visibleWords);
        text.chinese = tailUtf8Characters(text.chinese, visibleWords * 3);
        if (wordsOnly) {
            const bool grow = ImGui::GetIO().KeyCtrl &&
                (ImGui::IsKeyPressed(ImGuiKey_Equal) || ImGui::IsKeyPressed(ImGuiKey_KeypadAdd));
            const bool shrink = ImGui::GetIO().KeyCtrl &&
                (ImGui::IsKeyPressed(ImGuiKey_Minus) || ImGui::IsKeyPressed(ImGuiKey_KeypadSubtract));
            if (grow) subtitleFontPixels = std::min(96.0f, subtitleFontPixels + 4.0f);
            if (shrink) subtitleFontPixels = std::max(24.0f, subtitleFontPixels - 4.0f);
            auto englishStyle = style;
            englishStyle.fontPixels = subtitleFontPixels;
            englishStyle.textColor = IM_COL32(255, 225, 0, 255);
            englishStyle.backgroundColor = englishStyle.shadowColor = 0;
            auto spanishStyle = englishStyle;
            spanishStyle.textColor = IM_COL32(255, 255, 255, 255);
            auto chineseStyle = englishStyle;
            chineseStyle.textColor = IM_COL32(190, 100, 255, 255);
            const float columnWidth = std::max(180.0f, static_cast<float>(width) / 3.0f);
            englishStyle.boxWidth = spanishStyle.boxWidth = chineseStyle.boxWidth =
                std::max(140.0f, columnWidth - 48.0f);
            englishStyle.centerX = columnWidth * 0.5f;
            spanishStyle.centerX = columnWidth * 1.5f;
            chineseStyle.centerX = columnWidth * 2.5f;
            englishStyle.centerY = spanishStyle.centerY = chineseStyle.centerY =
                static_cast<float>(height) * 0.5f;
            auto* draw = ImGui::GetBackgroundDrawList();
            const ImVec2 display(static_cast<float>(width), static_cast<float>(height));
            joverlay::drawSubtitle(draw, display, text.english, englishStyle);
            joverlay::drawSubtitle(draw, display, text.spanish, spanishStyle);
            joverlay::drawSubtitle(draw, display, text.chinese, chineseStyle);
            constexpr const char* hint = "F11 to Quit";
            const float hintSize = 20.0f;
            const ImVec2 hintBounds = ImGui::GetFont()->CalcTextSizeA(
                hintSize, FLT_MAX, 0.0f, hint);
            const ImVec2 hintPosition(static_cast<float>(width) - hintBounds.x - 18.0f, 16.0f);
            draw->AddText(ImGui::GetFont(), hintSize,
                          ImVec2(hintPosition.x + 1.0f, hintPosition.y + 2.0f),
                          IM_COL32(0, 0, 0, 210), hint);
            draw->AddText(ImGui::GetFont(), hintSize, hintPosition,
                          IM_COL32(255, 255, 255, 220), hint);
        } else if (options.microphone) {
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(static_cast<float>(width), static_cast<float>(height)),
                                     ImGuiCond_Always);
            ImGui::SetNextWindowBgAlpha(0.96f);
            ImGui::Begin("JTranslate Audio", nullptr,
                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoBringToFrontOnFocus);
            ImGui::TextUnformatted("JTranslate");
            ImGui::SameLine();
            if (ImGui::Button("F11 Overlay")) {
                wordsOnly = true;
                joverlay::setWordsOnlyWindowMode(true);
            }
            ImGui::SameLine();
            if (ImGui::Button("Quit JTranslate")) joverlay::requestWindowClose();
            ImGui::Separator();
            ImGui::BeginTable("JTranslate control columns", 2,
                ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp,
                ImGui::GetContentRegionAvail());
            ImGui::TableSetupColumn("Live", ImGuiTableColumnFlags_WidthStretch, 1.35f);
            ImGui::TableSetupColumn("Settings", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(1);
            ImGui::BeginChild("Settings column", ImVec2(0, 0), false);
            ImGui::SeparatorText("Settings");
            ImGui::SeparatorText("Transcription backend");
            auto backend = state->transcriptionBackend.load();
            const char* backendPreview = backend == TranscriptionBackend::LocalLargeV3
                ? "Local GPU — Faster-Whisper Large-v3" : "OpenAI API — GPT Realtime Translate";
            ImGui::TextColored(backend == TranscriptionBackend::LocalLargeV3
                                   ? ImVec4(0.35f, 1.0f, 0.45f, 1.0f)
                                   : ImVec4(0.35f, 0.75f, 1.0f, 1.0f),
                               "ACTIVE: %s", backendPreview);
            if (ImGui::BeginCombo("Speech recognizer", backendPreview)) {
                if (ImGui::Selectable("Local GPU — Faster-Whisper Large-v3",
                                      backend == TranscriptionBackend::LocalLargeV3)) {
                    state->openaiConnectionRequested.store(false);
                    state->transcriptionBackend.store(TranscriptionBackend::LocalLargeV3);
                }
                if (ImGui::Selectable("OpenAI API — GPT Realtime Translate",
                                      backend == TranscriptionBackend::OpenAI)) {
                    state->transcriptionBackend.store(TranscriptionBackend::OpenAI);
                    std::lock_guard lock(state->audioMutex);
                    state->audio.clear();
                }
                ImGui::EndCombo();
            }
            ImGui::SetNextItemWidth(430.0f);
            ImGui::InputText("OpenAI API key", apiKeyInput.data(), apiKeyInput.size(),
                             ImGuiInputTextFlags_Password);
            const bool requested = state->openaiConnectionRequested.load();
            if (!requested && ImGui::Button("Save key and Connect GPT")) {
                const std::string key = apiKeyInput.data();
                {
                    std::lock_guard lock(state->backendMutex);
                    state->openaiApiKey = key;
                    state->backendStatus = key.empty() ? "Enter an OpenAI API key" : "Starting connection…";
                }
                if (!key.empty()) {
                    if (!saveApiKey(key)) {
                        std::lock_guard lock(state->backendMutex);
                        state->backendStatus = "Could not save API key";
                    } else {
                        state->transcriptionBackend.store(TranscriptionBackend::OpenAI);
                        state->openaiConnectionRequested.store(true);
                    }
                }
            } else if (requested && ImGui::Button("Disconnect GPT")) {
                state->openaiConnectionRequested.store(false);
                state->backendConnected.store(false);
            }
            ImGui::SameLine();
            if (ImGui::Button("Clear key")) {
                std::fill(apiKeyInput.begin(), apiKeyInput.end(), '\0');
                state->openaiConnectionRequested.store(false);
                state->backendConnected.store(false);
                {
                    std::lock_guard lock(state->backendMutex);
                    state->openaiApiKey.clear();
                }
                removeSavedApiKey();
                unsetenv("OPENAI_API_KEY");
            }
            {
                std::lock_guard lock(state->backendMutex);
                ImGui::TextDisabled("Key: %s (saved with owner-only permissions)",
                                    state->openaiApiKey.empty() ? "not configured" : "configured");
                if (backend == TranscriptionBackend::OpenAI) {
                    const bool connected = state->backendConnected.load();
                    ImGui::TextColored(connected ? ImVec4(0.25f, 1.0f, 0.35f, 1.0f)
                                                 : ImVec4(1.0f, 0.3f, 0.25f, 1.0f),
                                       "● WEBSOCKET %s",
                                       connected ? "CONNECTED" : "NOT CONNECTED");
                }
                ImGui::TextWrapped("Status: %s", state->backendStatus.c_str());
            }
            if (backend == TranscriptionBackend::OpenAI) {
                const bool calibrating = state->voiceCalibrating.load();
                const bool speaking = state->voiceActive.load();
                ImGui::TextColored(speaking ? ImVec4(0.25f, 1.0f, 0.35f, 1.0f)
                                            : ImVec4(0.7f, 0.7f, 0.7f, 1.0f),
                                   "Local voice gate: %s", calibrating ? "CALIBRATING — stay quiet" :
                                       (speaking ? "SPEECH" : "SILENCE — audio withheld"));
                const bool sending = state->audioSending.load();
                ImGui::TextColored(sending ? ImVec4(0.25f, 1.0f, 0.35f, 1.0f)
                                           : ImVec4(1.0f, 0.75f, 0.2f, 1.0f),
                                   "● API AUDIO: %s",
                                   sending ? "SENDING NOW" : "NOT SENDING — DEAD AIR WITHHELD");
                const double sent = static_cast<double>(state->sentSamples.load()) / options.sampleRate;
                const double withheld = static_cast<double>(state->withheldSamples.load()) / options.sampleRate;
                ImGui::TextDisabled("Source audio sent: %.1fs × 3 sessions    silence withheld: %.1fs",
                                    sent, withheld);
                ImGui::TextDisabled("Voice level: %.1f dBFS    gate: %.1f dBFS",
                    20.0f * std::log10(std::max(state->voiceRms.load(), 0.000001f)),
                    20.0f * std::log10(std::max(state->voiceThreshold.load(), 0.000001f)));
            }
            ImGui::TextDisabled("Uses an OpenAI API key, not a ChatGPT subscription login.");
            ImGui::TextDisabled("Streams through three billable translation sessions: EN, ES, ZH.");
            if (ImGui::Button("Create API key"))
                openExternalUrl("https://platform.openai.com/api-keys");
            ImGui::SameLine();
            if (ImGui::Button("Add API funds"))
                openExternalUrl("https://platform.openai.com/settings/organization/billing/overview");
            ImGui::Separator();
            if (ImGui::Button("Enter words-only mode (F11)")) {
                wordsOnly = true;
                joverlay::setWordsOnlyWindowMode(true);
            }
            ImGui::SameLine();
            ImGui::TextDisabled("Ctrl +/- changes subtitle size");
            ImGui::Separator();
            int wordCount = state->visibleWords.load(std::memory_order_relaxed);
            if (ImGui::SliderInt("Maximum sentence words", &wordCount, 4, 60, "%d words"))
                state->visibleWords.store(wordCount, std::memory_order_relaxed);
            float processingSeconds = state->processingSeconds.load(std::memory_order_relaxed);
            if (ImGui::SliderFloat("Speech processing window", &processingSeconds,
                                   0.6f, 3.0f, "%.2f seconds"))
                state->processingSeconds.store(processingSeconds, std::memory_order_relaxed);
            ImGui::TextDisabled("Shorter = faster updates; longer = steadier, more accurate phrases.");
            if (ImGui::Button("Fast")) state->processingSeconds.store(0.7f);
            ImGui::SameLine();
            if (ImGui::Button("Balanced")) state->processingSeconds.store(1.25f);
            ImGui::SameLine();
            if (ImGui::Button("Accurate")) state->processingSeconds.store(2.25f);
            ImGui::Separator();
            const std::pair<const char*, RtAudio::Api> apis[] = {
                {"System default", RtAudio::UNSPECIFIED}, {"PulseAudio", RtAudio::LINUX_PULSE},
                {"ALSA", RtAudio::LINUX_ALSA}, {"JACK", RtAudio::UNIX_JACK}};
            const char* apiLabel = "System default";
            for (const auto& entry : apis) if (entry.second == selectedApi) apiLabel = entry.first;
            if (ImGui::BeginCombo("Audio backend", apiLabel)) {
                for (const auto& entry : apis) if (ImGui::Selectable(entry.first, entry.second == selectedApi)) {
                    selectedApi = entry.second;
                    try { devices = enumerateDevices(effectiveApi(selectedApi)); audioStatus = "Choose devices, then Apply"; }
                    catch (const std::exception& e) { audioStatus = e.what(); }
                    inputChoice = outputChoice = -1;
                }
                ImGui::EndCombo();
            }
            auto deviceCombo = [&](const char* label, int& choice, bool input) {
                std::string preview = "System default";
                for (const auto& device : devices) if (static_cast<int>(device.id) == choice) preview = device.name;
                if (ImGui::BeginCombo(label, preview.c_str())) {
                    if (ImGui::Selectable("System default", choice < 0)) choice = -1;
                    for (const auto& device : devices) {
                        if ((input ? device.inputs : device.outputs) == 0) continue;
                        if (ImGui::Selectable(device.name.c_str(), choice == static_cast<int>(device.id)))
                            choice = static_cast<int>(device.id);
                    }
                    ImGui::EndCombo();
                }
            };
            deviceCombo("Audio input", inputChoice, true);
            deviceCombo("Audio output", outputChoice, false);
            if (ImGui::Button("Apply audio selection")) startAudio();
            ImGui::SameLine();
            bool monitor = state->monitor.load(std::memory_order_relaxed);
            if (ImGui::Checkbox("Monitor input", &monitor)) state->monitor.store(monitor);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off by default to prevent microphone feedback");
            ImGui::TextWrapped("%s", audioStatus.c_str());
            ImGui::EndChild();
            ImGui::TableSetColumnIndex(0);
            ImGui::BeginChild("Live column", ImVec2(0, 0), false);
            ImGui::SeparatorText("Live input and subtitles");
            ImGui::ProgressBar(std::min(1.0f, state->peak.load() * 4.0f), ImVec2(220, 0));
            const auto spectrum = spectrumForDisplay(*state, options.sampleRate);
            ImGui::PlotHistogram("Live spectrum", spectrum.data(), static_cast<int>(spectrum.size()),
                                 0, "50 Hz — Nyquist", 0.0f, 1.0f, ImVec2(520, 150));
            ImGui::Text("Dropped callbacks: %llu", state->overflows.load());
            ImGui::SameLine();
            ImGui::Text("Capture contention: %llu", state->captureDrops.load());
            ImGui::SeparatorText("Live words");
            ImGui::TextColored(ImVec4(1.0f, 0.88f, 0.0f, 1.0f), "English: %s", text.english.c_str());
            ImGui::TextColored(ImVec4(1.0f, 1.0f, 1.0f, 1.0f), "Spanish: %s", text.spanish.c_str());
            ImGui::TextColored(ImVec4(0.75f, 0.4f, 1.0f, 1.0f), "Chinese: %s", text.chinese.c_str());
            ImGui::EndChild();
            ImGui::EndTable();
            ImGui::End();
        } else {
            joverlay::drawSubtitle(ImGui::GetBackgroundDrawList(),
                ImVec2(static_cast<float>(width), static_cast<float>(height)), text.english, style);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F11)) {
            wordsOnly = !wordsOnly;
            joverlay::setWordsOnlyWindowMode(wordsOnly);
        }
        });
    } while (result == joverlay::WindowModeChanged);
    state->stop = true;
    stopAudio();
    if (speechThread.joinable()) speechThread.join();
    if (inputThread.joinable()) inputThread.detach();
    return result;
}
