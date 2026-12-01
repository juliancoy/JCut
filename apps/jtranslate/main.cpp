#include "joverlay.h"
#include "RtAudio.h"
#include "imgui.h"
#include <nlohmann/json.hpp>
#include <unicode/brkiter.h>
#include <unicode/normalizer2.h>
#include <unicode/uchar.h>
#include <unicode/translit.h>
#include <unicode/unistr.h>
#include <unicode/utf8.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cfloat>
#include <cmath>
#include <cctype>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <csignal>
#include <fcntl.h>
#include <cerrno>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <poll.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

namespace {
struct TranslatedText {
    std::string english;
    std::string spanish;
    std::string chinese;
};
struct VocabularyEntry {
    std::string english;
    std::string spanish;
    std::string chinese;
};
struct VocabularyEdit {
    std::array<char, 256> english{};
    std::array<char, 256> spanish{};
    std::array<char, 256> chinese{};
};
struct LanguageChoice {
    std::string code;
    std::string name;
};
struct CaptionScrollPrediction {
    float previousContentHeight = 0.0f;
    float growthPixelsPerSecond = 0.0f;
    float targetPosition = 0.0f;
    float scrollPosition = 0.0f;
};
struct CaptionLayoutAnimation {
    std::map<std::string, float> lineJustification;
};
enum class TranscriptionBackend { LocalLargeV3, OpenAI, SpeechmaticsStandard, SpeechmaticsEnhanced };
struct BackendInfo {
    const char* model;
    const char* label;
    double hourlyRate;
};
constexpr BackendInfo backends[] = {
    {"local", "Local GPU · Faster-Whisper Large-v3", 0.0},
    {"gpt-realtime-translate", "OpenAI · GPT Realtime Translate", 2.04},
    {"standard", "Speechmatics · Standard", 0.30},
    {"enhanced", "Speechmatics · Enhanced", 0.54},
};
constexpr auto backendInfo(TranscriptionBackend backend) {
    return backends[static_cast<std::size_t>(backend)];
}
constexpr bool usesSpeechmatics(TranscriptionBackend backend) {
    return backend == TranscriptionBackend::SpeechmaticsStandard ||
           backend == TranscriptionBackend::SpeechmaticsEnhanced;
}
constexpr double ratePerMinute(TranscriptionBackend backend, bool translation) {
    return (backendInfo(backend).hourlyRate + (usesSpeechmatics(backend) && translation ? 0.65 : 0.0)) / 60.0;
}
constexpr std::size_t keySlot(TranscriptionBackend backend) { return usesSpeechmatics(backend) ? 1 : 0; }
constexpr const char* keyVariables[] = {"OPENAI_API_KEY", "SPEECHMATICS_API_KEY"};
struct SharedInput {
    std::mutex textMutex;
    TranslatedText current{"JTranslate is ready.", {}, {}};
    std::mutex audioMutex;
    std::deque<float> audio;
    std::atomic<std::size_t> audioBufferLimitSamples{48000};
    std::atomic<unsigned long long> audioBacklogDroppedSamples{0};
    std::atomic<bool> stop{false};
    std::atomic<float> peak{0.0f};
    std::atomic<unsigned long long> overflows{0};
    std::atomic<unsigned long long> captureDrops{0};
    std::atomic<bool> monitor{false};
    std::atomic<int> visibleWords{18};
    std::atomic<float> processingSeconds{1.25f};
    std::atomic<bool> overlayBlackBackground{false};
    std::atomic<bool> keepWordsTogether{true};
    std::atomic<bool> justifyPastText{false};
    std::atomic<bool> showPinyin{false};
    std::atomic<float> textScale{1.0f};
    std::atomic<float> captionInset{12.0f};
    std::atomic<TranscriptionBackend> transcriptionBackend{TranscriptionBackend::LocalLargeV3};
    std::mutex backendMutex;
    std::array<std::string, 2> apiKeys;
    std::string openaiRealtimeScript;
    std::string backendStatus = "Local service ready";
    std::string lastBackendError;
    std::string lastWebSocketClose;
    unsigned long long webSocketCloseEvents = 0;
    std::atomic<bool> backendConnected{false};
    std::atomic<bool> openaiConnectionRequested{false};
    std::atomic<bool> sourceTranscription{false};
    std::atomic<unsigned long long> realtimeProcessStarts{0};
    std::array<std::atomic<unsigned long long>, 3> realtimeOutputEvents{};
    std::atomic<unsigned long long> realtimeSourceEvents{0};
    std::mutex sessionMutex;
    std::array<std::string, 3> sessionStates{{"disconnected", "disconnected", "disconnected"}};
    std::array<bool, 3> sessionSourceFallback{{false, false, false}};
    std::array<unsigned long long, 3> sessionAudioFrames{};
    std::array<unsigned long long, 3> sessionQueuedFrames{};
    std::array<unsigned long long, 3> sessionReplayedFrames{};
    std::array<unsigned long long, 3> sessionDroppedFrames{};
    std::atomic<bool> transportSending{false};
    std::array<long long, 3> sessionOutputAgeMs{{-1, -1, -1}};
    std::string detectedSourceLanguage;
    unsigned long long helperAudioFrames = 0;
    unsigned long long helperPublishSequence = 0;
    std::array<unsigned long long, 3> captionRegressionsPrevented{};
    std::mutex vocabularyMutex;
    std::vector<VocabularyEntry> vocabulary;
    std::atomic<unsigned long long> vocabularyRevision{1};
    std::string vocabularyStatus = "Add a term in any language, then translate it locally.";
    std::atomic<bool> vocabularyBusy{false};
    std::mutex languageMutex;
    std::array<LanguageChoice, 3> languages{{
        {"en", "English"}, {"es", "Spanish"}, {"zh", "Chinese"}}};
    int speechmaticsInputColumn = 0;
    std::array<bool, 3> columnEnabled{{true, true, true}};
    std::array<int, 3> columnOrder{{0, 1, 2}};
    std::array<int, 3> columnBackground{{0, 0, 0}};
    std::array<float, 3> columnBackgroundOpacity{{1.0f, 1.0f, 1.0f}};
    std::atomic<bool> voiceActive{false};
    std::atomic<bool> voiceReleasing{false};
    std::atomic<bool> voiceCalibrating{true};
    std::atomic<bool> audioSending{false};
    std::atomic<bool> audioFlushing{false};
    std::atomic<bool> microphoneRunning{false};
    std::atomic<unsigned long long> sentSamples{0};
    std::atomic<unsigned long long> withheldSamples{0};
    std::atomic<float> voiceRms{0.0f};
    std::atomic<float> voiceThreshold{0.0f};
    std::atomic<float> voiceNoiseFloor{0.0f};
    std::mutex chargeMutex;
    double estimatedChargeDollars = 0.0;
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

void clearSessionStates(SharedInput& state) {
    std::lock_guard lock(state.sessionMutex);
    state.sessionStates.fill("disconnected");
    state.sessionSourceFallback.fill(false);
    state.sessionQueuedFrames.fill(0);
    state.transportSending.store(false);
}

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
        const std::size_t limit = state->audioBufferLimitSamples.load(std::memory_order_relaxed);
        const std::size_t incoming = std::min<std::size_t>(frames, limit);
        const std::size_t overflow = state->audio.size() + incoming > limit
            ? state->audio.size() + incoming - limit : 0;
        if (overflow) {
            state->audio.erase(state->audio.begin(), state->audio.begin() + overflow);
            state->audioBacklogDroppedSamples.fetch_add(overflow, std::memory_order_relaxed);
        }
        state->audio.insert(state->audio.end(), input + frames - incoming, input + frames);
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
std::filesystem::path configDirectory() {
    if (const char* config = std::getenv("XDG_CONFIG_HOME")) return std::filesystem::path(config) / "JCut";
    if (const char* home = std::getenv("HOME")) return std::filesystem::path(home) / ".config/JCut";
    return {};
}
std::filesystem::path apiKeyPath(std::size_t slot) {
    const auto directory = configDirectory();
    if (directory.empty()) return {};
    return directory / (slot == 0 ? "jtranslate-openai-key" : "jtranslate-speechmatics-key");
}
std::filesystem::path settingsPath() {
    const auto directory = configDirectory();
    return directory.empty() ? std::filesystem::path{} : directory / "jtranslate-settings.json";
}
const std::vector<LanguageChoice>& availableLanguages() {
    static const std::vector<LanguageChoice> languages{
        {"af", "Afrikaans"}, {"ar", "Arabic"}, {"bn", "Bengali"},
        {"bg", "Bulgarian"}, {"ca", "Catalan"}, {"zh", "Chinese"},
        {"hr", "Croatian"}, {"cs", "Czech"}, {"da", "Danish"},
        {"nl", "Dutch"}, {"en", "English"}, {"et", "Estonian"},
        {"fi", "Finnish"}, {"fr", "French"}, {"de", "German"},
        {"el", "Greek"}, {"gu", "Gujarati"}, {"he", "Hebrew"},
        {"hi", "Hindi"}, {"hu", "Hungarian"}, {"id", "Indonesian"},
        {"it", "Italian"}, {"ja", "Japanese"}, {"kn", "Kannada"},
        {"ko", "Korean"}, {"lv", "Latvian"}, {"lt", "Lithuanian"},
        {"ms", "Malay"}, {"mr", "Marathi"}, {"no", "Norwegian"},
        {"fa", "Persian"}, {"pl", "Polish"}, {"pt", "Portuguese"},
        {"ro", "Romanian"}, {"ru", "Russian"}, {"sr", "Serbian"},
        {"sk", "Slovak"}, {"sl", "Slovenian"}, {"es", "Spanish"},
        {"sw", "Swahili"}, {"sv", "Swedish"}, {"ta", "Tamil"},
        {"te", "Telugu"}, {"th", "Thai"}, {"tr", "Turkish"},
        {"uk", "Ukrainian"}, {"ur", "Urdu"}, {"vi", "Vietnamese"}};
    return languages;
}
bool saveJsonPrivate(const std::filesystem::path& path, const nlohmann::json& value) {
    if (path.empty()) return false;
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) return false;
    const int descriptor = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (descriptor < 0) return false;
    const std::string contents = value.dump(2) + '\n';
    const bool written = write(descriptor, contents.data(), contents.size()) ==
        static_cast<ssize_t>(contents.size());
    const bool secured = fchmod(descriptor, 0600) == 0;
    const bool closed = close(descriptor) == 0;
    return written && secured && closed;
}
void loadSettings(SharedInput& state) {
    try {
        std::ifstream input(settingsPath());
        nlohmann::json json;
        input >> json;
        state.openaiConnectionRequested.store(json.value("connect_openai", false));
        const auto model = json.value("realtime_model", state.openaiConnectionRequested.load()
            ? "gpt-realtime-translate" : "local");
        for (std::size_t i = 0; i < std::size(backends); ++i)
            if (model == backends[i].model)
                state.transcriptionBackend.store(static_cast<TranscriptionBackend>(i));
        state.sourceTranscription.store(json.value("source_transcription", false));
        state.overlayBlackBackground.store(json.value("overlay_black_background", false));
        state.keepWordsTogether.store(json.value("keep_words_together", true));
        state.justifyPastText.store(json.value("justify_past_text", false));
        state.showPinyin.store(json.value("show_pinyin", false));
        state.textScale.store(json.value("text_scale", 1.0f));
        state.captionInset.store(std::clamp(json.value("caption_inset", 12.0f), 0.0f, 80.0f));
        for (const auto& item : json.value("vocabulary", nlohmann::json::array())) {
            state.vocabulary.push_back({item.value("english", ""), item.value("spanish", ""),
                                        item.value("chinese", "")});
        }
        const auto columns = json.value("languages", nlohmann::json::array());
        if (columns.is_array() && columns.size() == state.languages.size()) {
            for (std::size_t index = 0; index < state.languages.size(); ++index) {
                state.languages[index] = {columns[index].value("code", state.languages[index].code),
                                          columns[index].value("name", state.languages[index].name)};
                state.columnEnabled[index] = columns[index].value("enabled", true);
            }
        }
        const auto previousInput = json.value("speechmatics_input_language", "en");
        const auto matchingColumn = std::find_if(state.languages.begin(), state.languages.end(),
            [&](const auto& language) { return language.code == previousInput; });
        const int defaultInput = matchingColumn == state.languages.end() ? 0 :
            static_cast<int>(matchingColumn - state.languages.begin());
        state.speechmaticsInputColumn = std::clamp(json.value("speechmatics_input_column", defaultInput),
            0, static_cast<int>(state.languages.size()) - 1);
        const auto order = json.value("column_order", std::vector<int>{0, 1, 2});
        if (order.size() == 3) {
            auto sorted = order;
            std::sort(sorted.begin(), sorted.end());
            if (sorted == std::vector<int>{0, 1, 2})
                std::copy(order.begin(), order.end(), state.columnOrder.begin());
        }
        const auto backgrounds = json.value("column_backgrounds", std::vector<int>{0, 0, 0});
        if (backgrounds.size() == 3)
            for (std::size_t i = 0; i < 3; ++i) state.columnBackground[i] = std::clamp(backgrounds[i], 0, 7);
        const auto opacities = json.value("column_background_opacities", std::vector<float>{1.0f, 1.0f, 1.0f});
        if (opacities.size() == 3)
            for (std::size_t i = 0; i < 3; ++i)
                state.columnBackgroundOpacity[i] = std::clamp(opacities[i], 0.0f, 1.0f);
    } catch (...) {}
}
void saveSettings(SharedInput& state) {
    nlohmann::json vocabulary = nlohmann::json::array();
    {
        std::lock_guard lock(state.vocabularyMutex);
        for (const auto& entry : state.vocabulary) {
            vocabulary.push_back({{"english", entry.english}, {"spanish", entry.spanish},
                                  {"chinese", entry.chinese}});
        }
    }
    nlohmann::json languages = nlohmann::json::array();
    std::array<int, 3> columnOrder;
    std::array<int, 3> columnBackground;
    std::array<float, 3> columnBackgroundOpacity;
    int inputColumn = 0;
    {
        std::lock_guard lock(state.languageMutex);
        for (std::size_t index = 0; index < state.languages.size(); ++index)
            languages.push_back({{"code", state.languages[index].code},
                                 {"name", state.languages[index].name},
                                 {"enabled", state.columnEnabled[index]}});
        columnOrder = state.columnOrder;
        columnBackground = state.columnBackground;
        columnBackgroundOpacity = state.columnBackgroundOpacity;
        inputColumn = state.speechmaticsInputColumn;
    }
    saveJsonPrivate(settingsPath(), {
        {"connect_openai", state.openaiConnectionRequested.load()},
        {"realtime_model", backendInfo(state.transcriptionBackend.load()).model},
        {"speechmatics_input_column", inputColumn},
        {"source_transcription", state.sourceTranscription.load()},
        {"overlay_black_background", state.overlayBlackBackground.load()},
        {"keep_words_together", state.keepWordsTogether.load()},
        {"justify_past_text", state.justifyPastText.load()},
        {"show_pinyin", state.showPinyin.load()},
        {"text_scale", state.textScale.load()},
        {"caption_inset", state.captionInset.load()},
        {"vocabulary", std::move(vocabulary)},
        {"languages", std::move(languages)},
        {"column_order", columnOrder},
        {"column_backgrounds", columnBackground},
        {"column_background_opacities", columnBackgroundOpacity},
    });
}
std::string foldedText(std::string value);
std::string pinyinForChinese(const std::string& text);
std::string vocabularyTerm(const VocabularyEntry& entry, const std::string& languageCode);
std::string wordAtUtf8Byte(const std::string& text, std::size_t bytePosition);
void sendHttpJson(int client, int status, const nlohmann::json& value) {
    const std::string body = value.dump();
    const std::string reason = status == 200 ? "OK" : status == 201 ? "Created" :
                               status == 400 ? "Bad Request" : "Not Found";
    const std::string response = "HTTP/1.1 " + std::to_string(status) + " " + reason +
        "\r\nContent-Type: application/json\r\nContent-Length: " +
        std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    std::size_t offset = 0;
    while (offset < response.size()) {
        const ssize_t count = ::send(client, response.data() + offset, response.size() - offset, MSG_NOSIGNAL);
        if (count <= 0) break;
        offset += static_cast<std::size_t>(count);
    }
}
nlohmann::json controlState(SharedInput& state) {
    TranslatedText captions;
    std::array<unsigned long long, 3> captionRegressionsPrevented;
    std::size_t bufferedAudioSamples = 0;
    {
        std::lock_guard lock(state.textMutex);
        captions = state.current;
        captionRegressionsPrevented = state.captionRegressionsPrevented;
    }
    {
        std::lock_guard lock(state.audioMutex);
        bufferedAudioSamples = state.audio.size();
    }
    nlohmann::json vocabulary = nlohmann::json::array();
    {
        std::lock_guard lock(state.vocabularyMutex);
        for (const auto& entry : state.vocabulary)
            vocabulary.push_back({{"english", entry.english}, {"spanish", entry.spanish},
                                  {"chinese", entry.chinese}});
    }
    nlohmann::json languages = nlohmann::json::array();
    std::array<int, 3> columnOrder;
    std::array<float, 3> columnBackgroundOpacity;
    int inputColumn = 0;
    std::string inputLanguage;
    {
        std::lock_guard lock(state.languageMutex);
        for (std::size_t index = 0; index < state.languages.size(); ++index)
            languages.push_back({{"code", state.languages[index].code},
                                 {"name", state.languages[index].name},
                                 {"enabled", state.columnEnabled[index]}});
        columnOrder = state.columnOrder;
        columnBackgroundOpacity = state.columnBackgroundOpacity;
        inputColumn = state.speechmaticsInputColumn;
        inputLanguage = state.languages[inputColumn].code;
    }
    std::string backendStatus;
    std::string lastBackendError;
    std::string lastWebSocketClose;
    unsigned long long webSocketCloseEvents = 0;
    {
        std::lock_guard lock(state.backendMutex);
        backendStatus = state.backendStatus;
        lastBackendError = state.lastBackendError;
        lastWebSocketClose = state.lastWebSocketClose;
        webSocketCloseEvents = state.webSocketCloseEvents;
    }
    nlohmann::json sessions = nlohmann::json::array();
    std::string detectedSourceLanguage;
    unsigned long long helperAudioFrames = 0;
    unsigned long long helperPublishSequence = 0;
    {
        std::lock_guard sessionLock(state.sessionMutex);
        std::lock_guard languageLock(state.languageMutex);
        for (std::size_t index = 0; index < state.sessionStates.size(); ++index)
            sessions.push_back({{"column", index}, {"language", state.languages[index].name},
                                {"code", state.languages[index].code},
                                {"state", state.sessionStates[index]},
                                {"source_fallback", state.sessionSourceFallback[index]},
                                {"audio_frames_sent", state.sessionAudioFrames[index]},
                                {"audio_frames_queued", state.sessionQueuedFrames[index]},
                                {"audio_frames_replayed", state.sessionReplayedFrames[index]},
                                {"audio_frames_dropped", state.sessionDroppedFrames[index]},
                                {"last_output_age_ms", state.sessionOutputAgeMs[index]}});
        detectedSourceLanguage = state.detectedSourceLanguage;
        helperAudioFrames = state.helperAudioFrames;
        helperPublishSequence = state.helperPublishSequence;
    }
    double estimatedChargeDollars = 0.0;
    {
        std::lock_guard lock(state.chargeMutex);
        estimatedChargeDollars = state.estimatedChargeDollars;
    }
    return {{"connected", state.backendConnected.load()},
            {"connection_requested", state.openaiConnectionRequested.load()},
            {"translation_backend", backendInfo(state.transcriptionBackend.load()).label},
            {"speechmatics_input_column", inputColumn},
            {"speechmatics_input_language", inputLanguage},
            {"source_transcription", state.sourceTranscription.load()},
            {"backend_status", backendStatus},
            {"last_backend_error", lastBackendError},
            {"last_websocket_close", lastWebSocketClose},
            {"websocket_close_events", webSocketCloseEvents},
            {"realtime_process_starts", state.realtimeProcessStarts.load()},
            {"realtime_output_events", {state.realtimeOutputEvents[0].load(),
                                        state.realtimeOutputEvents[1].load(),
                                        state.realtimeOutputEvents[2].load()}},
            {"realtime_source_events", state.realtimeSourceEvents.load()},
            {"realtime_audio_input_frames", helperAudioFrames},
            {"realtime_publish_sequence", helperPublishSequence},
            {"detected_source_language", detectedSourceLanguage},
            {"caption_regressions_prevented", captionRegressionsPrevented},
            {"voice_active", state.voiceActive.load()},
            {"voice_releasing", state.voiceReleasing.load()},
            {"audio_submitting", state.audioSending.load()},
            {"audio_sending", state.transportSending.load()},
            {"audio_flushing", state.audioFlushing.load()},
            {"microphone_running", state.microphoneRunning.load()},
            {"voice_rms", state.voiceRms.load()},
            {"voice_threshold", state.voiceThreshold.load()},
            {"voice_noise_floor", state.voiceNoiseFloor.load()},
            {"sent_samples", state.sentSamples.load()},
            {"withheld_microphone_samples", state.withheldSamples.load()},
            {"buffered_audio_samples", bufferedAudioSamples},
            {"audio_backlog_dropped_samples", state.audioBacklogDroppedSamples.load()},
            {"audio_callback_drops", state.captureDrops.load()},
            {"audio_overflows", state.overflows.load()},
            {"sessions", sessions},
            {"estimated_session_charge_usd", estimatedChargeDollars},
            {"overlay_black_background", state.overlayBlackBackground.load()},
            {"column_background_opacities", columnBackgroundOpacity},
            {"keep_words_together", state.keepWordsTogether.load()},
            {"justify_past_text", state.justifyPastText.load()},
            {"show_pinyin", state.showPinyin.load()},
            {"caption_inset", state.captionInset.load()},
            {"captions", {{"english", captions.english}, {"spanish", captions.spanish},
                          {"chinese", captions.chinese},
                          {"pinyin", pinyinForChinese(captions.chinese)}}},
            {"languages", languages}, {"column_order", columnOrder},
            {"vocabulary", vocabulary}};
}
void handleControlRequest(int client, SharedInput& state, const std::string& request) {
    const std::size_t firstSpace = request.find(' ');
    const std::size_t secondSpace = firstSpace == std::string::npos
        ? std::string::npos : request.find(' ', firstSpace + 1);
    const std::string method = request.substr(0, firstSpace);
    const std::string path = firstSpace == std::string::npos || secondSpace == std::string::npos
        ? std::string{} : request.substr(firstSpace + 1, secondSpace - firstSpace - 1);
    const std::size_t bodyStart = request.find("\r\n\r\n");
    const std::string body = bodyStart == std::string::npos ? std::string{} : request.substr(bodyStart + 4);
    try {
        if (method == "GET" && path == "/health") {
            sendHttpJson(client, 200, {{"ok", true}, {"service", "JTranslate"}});
        } else if (method == "GET" && path == "/state") {
            sendHttpJson(client, 200, controlState(state));
        } else if (method == "POST" && path == "/billing/reset") {
            {
                std::lock_guard lock(state.chargeMutex);
                state.estimatedChargeDollars = 0.0;
            }
            sendHttpJson(client, 200, {{"ok", true}, {"state", controlState(state)}});
        } else if (method == "POST" && path == "/vocabulary") {
            const auto json = nlohmann::json::parse(body);
            VocabularyEntry entry{json.value("english", ""), json.value("spanish", ""),
                                  json.value("chinese", "")};
            if (entry.english.empty() || entry.spanish.empty() || entry.chinese.empty()) {
                sendHttpJson(client, 400, {{"ok", false}, {"error", "all three terms are required"}});
                return;
            }
            {
                std::lock_guard lock(state.vocabularyMutex);
                state.vocabulary.push_back(entry);
                state.vocabularyRevision.fetch_add(1);
                state.vocabularyStatus = "Vocabulary row added through REST.";
            }
            saveSettings(state);
            sendHttpJson(client, 201, {{"ok", true}, {"state", controlState(state)}});
        } else if (method == "PUT" && path == "/languages") {
            const auto columns = nlohmann::json::parse(body).at("languages");
            if (!columns.is_array() || columns.size() != 3) {
                sendHttpJson(client, 400, {{"ok", false}, {"error", "exactly three languages are required"}});
                return;
            }
            {
                std::lock_guard lock(state.languageMutex);
                for (std::size_t index = 0; index < state.languages.size(); ++index) {
                    state.languages[index] = {columns[index].value("code", ""),
                                              columns[index].value("name", "")};
                    if (state.languages[index].code.empty() || state.languages[index].name.empty())
                        throw std::runtime_error("language code and name are required");
                }
            }
            saveSettings(state);
            sendHttpJson(client, 200, {{"ok", true}, {"state", controlState(state)}});
        } else if (method == "PUT" && path == "/overlay") {
            const auto json = nlohmann::json::parse(body);
            if (!json.contains("black_background") || !json["black_background"].is_boolean()) {
                sendHttpJson(client, 400,
                    {{"ok", false}, {"error", "black_background boolean is required"}});
                return;
            }
            state.overlayBlackBackground.store(json["black_background"].get<bool>());
            saveSettings(state);
            sendHttpJson(client, 200, {{"ok", true}, {"state", controlState(state)}});
        } else if (method == "PUT" && path == "/display") {
            const auto json = nlohmann::json::parse(body);
            if (!json.contains("show_pinyin") || !json["show_pinyin"].is_boolean()) {
                sendHttpJson(client, 400,
                    {{"ok", false}, {"error", "show_pinyin boolean is required"}});
                return;
            }
            state.showPinyin.store(json["show_pinyin"].get<bool>());
            saveSettings(state);
            sendHttpJson(client, 200, {{"ok", true}, {"state", controlState(state)}});
        } else {
            sendHttpJson(client, 404, {{"ok", false}, {"error", "route not found"}});
        }
    } catch (const std::exception& error) {
        sendHttpJson(client, 400, {{"ok", false}, {"error", error.what()}});
    }
}
void runControlServer(const std::shared_ptr<SharedInput>& state) {
    const char* configured = std::getenv("JTRANSLATE_CONTROL_PORT");
    const int port = configured ? std::clamp(std::atoi(configured), 1, 65535) : 8096;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<uint16_t>(port));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int server = -1;
    while (!state->stop.load()) {
        server = socket(AF_INET, SOCK_STREAM, 0);
        if (server >= 0) {
            fcntl(server, F_SETFD, fcntl(server, F_GETFD) | FD_CLOEXEC);
            int reuse = 1;
            setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
            if (bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 &&
                listen(server, 8) == 0) break;
            close(server);
            server = -1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    if (server < 0) return;
    while (!state->stop.load()) {
        pollfd ready{server, POLLIN, 0};
        if (poll(&ready, 1, 250) <= 0) continue;
        const int client = accept(server, nullptr, nullptr);
        if (client < 0) continue;
        fcntl(client, F_SETFD, fcntl(client, F_GETFD) | FD_CLOEXEC);
        std::string request;
        char buffer[4096];
        for (ssize_t count; (count = recv(client, buffer, sizeof(buffer), 0)) > 0;) {
            request.append(buffer, static_cast<std::size_t>(count));
            const std::size_t headerEnd = request.find("\r\n\r\n");
            if (headerEnd == std::string::npos) continue;
            std::size_t contentLength = 0;
            const std::size_t lengthHeader = request.find("Content-Length:");
            if (lengthHeader != std::string::npos)
                contentLength = std::strtoul(request.c_str() + lengthHeader + 15, nullptr, 10);
            if (request.size() >= headerEnd + 4 + contentLength) break;
        }
        handleControlRequest(client, *state, request);
        close(client);
    }
    close(server);
}
std::string loadApiKey(std::size_t slot) {
    std::ifstream input(apiKeyPath(slot));
    std::string key;
    std::getline(input, key);
    return key;
}
bool saveApiKey(std::size_t slot, const std::string& key) {
    const auto path = apiKeyPath(slot);
    if (path.empty()) return false;
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) return false;
    const int descriptor = open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (descriptor < 0) return false;
    const std::string contents = key + '\n';
    const bool secured = fchmod(descriptor, 0600) == 0;
    const bool written = secured && ftruncate(descriptor, 0) == 0 &&
        write(descriptor, contents.data(), contents.size()) ==
        static_cast<ssize_t>(contents.size());
    const bool closed = close(descriptor) == 0;
    return written && secured && closed;
}
void removeSavedApiKey(std::size_t slot) {
    std::error_code ignored;
    std::filesystem::remove(apiKeyPath(slot), ignored);
}
std::string runCommand(const std::string& command) {
    std::string output;
    if (FILE* pipe = popen(command.c_str(), "r")) {
        char buffer[1024];
        while (fgets(buffer, sizeof(buffer), pipe)) output += buffer;
        pclose(pipe);
    }
    return output;
}
std::string translateVocabulary(const std::string& term, const char* target) {
    const char* configured = std::getenv("JTRANSLATE_TRANSLATE_URL");
    const std::string endpoint = configured ? configured : "http://127.0.0.1:8095";
    const std::string command = "curl --fail --silent --show-error --max-time 20 "
        "--data-urlencode q=" + shellQuote(term) + " -d source=auto -d target=" +
        shellQuote(target) + " -d format=text " + shellQuote(endpoint + "/translate") + " 2>/dev/null";
    try {
        return nlohmann::json::parse(runCommand(command)).value("translatedText", "");
    } catch (...) {
        return {};
    }
}
void copyVocabularyText(std::array<char, 256>& destination, const std::string& source) {
    std::fill(destination.begin(), destination.end(), '\0');
    std::strncpy(destination.data(), source.c_str(), destination.size() - 1);
}
VocabularyEdit editVocabulary(const VocabularyEntry& entry) {
    VocabularyEdit edit;
    copyVocabularyText(edit.english, entry.english);
    copyVocabularyText(edit.spanish, entry.spanish);
    copyVocabularyText(edit.chinese, entry.chinese);
    return edit;
}
VocabularyEntry vocabularyEntry(const VocabularyEdit& edit) {
    return {edit.english.data(), edit.spanish.data(), edit.chinese.data()};
}
void autoFillVocabulary(const std::shared_ptr<SharedInput>& state, std::size_t index) {
    VocabularyEntry entry;
    {
        std::lock_guard lock(state->vocabularyMutex);
        if (index >= state->vocabulary.size()) return;
        entry = state->vocabulary[index];
    }
    const std::string source = !entry.english.empty() ? entry.english :
        !entry.spanish.empty() ? entry.spanish : entry.chinese;
    if (source.empty()) {
        std::lock_guard lock(state->vocabularyMutex);
        state->vocabularyStatus = "Enter at least one language before auto-fill.";
        return;
    }
    if (entry.english.empty()) entry.english = translateVocabulary(source, "en");
    if (entry.spanish.empty()) entry.spanish = translateVocabulary(source, "es");
    if (entry.chinese.empty()) entry.chinese = translateVocabulary(source, "zh-Hans");
    {
        std::lock_guard lock(state->vocabularyMutex);
        auto destination = state->vocabulary.end();
        if (index < state->vocabulary.size()) {
            const auto& candidate = state->vocabulary[index];
            const bool sameSource = (!entry.english.empty() && candidate.english == source) ||
                                    (!entry.spanish.empty() && candidate.spanish == source) ||
                                    (!entry.chinese.empty() && candidate.chinese == source);
            if (sameSource) destination = state->vocabulary.begin() + index;
        }
        if (destination == state->vocabulary.end()) {
            destination = std::find_if(state->vocabulary.begin(), state->vocabulary.end(),
                [&source](const VocabularyEntry& candidate) {
                    return candidate.english == source || candidate.spanish == source ||
                           candidate.chinese == source;
                });
        }
        if (destination == state->vocabulary.end()) return;
        *destination = std::move(entry);
        state->vocabularyStatus = "Missing translations filled where available.";
        state->vocabularyRevision.fetch_add(1);
    }
    saveSettings(*state);
}
void removeCaptionVocabulary(const std::shared_ptr<SharedInput>& state, const std::string& word,
                             const std::string& languageCode) {
    if (word.empty()) return;
    bool removed = false;
    {
        std::lock_guard lock(state->vocabularyMutex);
        const std::string key = foldedText(word);
        const auto matchesWord = [&key](const std::string& term) {
            if (foldedText(term) == key) return true;
            for (std::size_t position = 0; position < term.size();) {
                if (foldedText(wordAtUtf8Byte(term, position)) == key) return true;
                ++position;
                while (position < term.size() &&
                       (static_cast<unsigned char>(term[position]) & 0xc0) == 0x80) ++position;
            }
            return false;
        };
        auto match = std::find_if(state->vocabulary.begin(), state->vocabulary.end(),
            [&languageCode, &matchesWord](const VocabularyEntry& entry) {
                const std::string term = vocabularyTerm(entry, languageCode);
                if (matchesWord(term)) return true;
                return languageCode == "zh" && matchesWord(pinyinForChinese(entry.chinese));
            });
        if (match != state->vocabulary.end()) {
            state->vocabulary.erase(match);
            state->vocabularyStatus = "Red caption word removed from Vocabulary.";
            state->vocabularyRevision.fetch_add(1);
            removed = true;
        }
    }
    if (removed) saveSettings(*state);
}
void addCaptionVocabulary(const std::shared_ptr<SharedInput>& state, const std::string& word,
                          const std::string& languageCode) {
    if (word.empty()) return;
    VocabularyEntry entry;
    if (languageCode == "en") entry.english = word;
    else if (languageCode == "es") entry.spanish = word;
    else if (languageCode == "zh") entry.chinese = word;
    if (entry.english.empty() && entry.spanish.empty() && entry.chinese.empty()) {
        std::thread([state, word] {
            VocabularyEntry translated{translateVocabulary(word, "en"),
                                       translateVocabulary(word, "es"),
                                       translateVocabulary(word, "zh-Hans")};
            {
                std::lock_guard lock(state->vocabularyMutex);
                state->vocabulary.push_back(std::move(translated));
                state->vocabularyStatus = "Clicked word translated and added.";
                state->vocabularyRevision.fetch_add(1);
            }
            saveSettings(*state);
        }).detach();
        return;
    }
    std::size_t index = 0;
    {
        std::lock_guard lock(state->vocabularyMutex);
        const std::string key = foldedText(word);
        const auto duplicate = std::find_if(state->vocabulary.begin(), state->vocabulary.end(),
            [&key, &languageCode](const VocabularyEntry& value) {
                return foldedText(vocabularyTerm(value, languageCode)) == key;
            });
        if (duplicate != state->vocabulary.end()) {
            state->vocabularyStatus = "That word is already in Vocabulary.";
            return;
        }
        index = state->vocabulary.size();
        state->vocabulary.push_back(std::move(entry));
        state->vocabularyStatus = "Clicked word added; translating missing languages…";
        state->vocabularyRevision.fetch_add(1);
    }
    saveSettings(*state);
    state->vocabularyBusy.store(true);
    std::thread([state, index] {
        autoFillVocabulary(state, index);
        state->vocabularyBusy.store(false);
    }).detach();
}
std::string foldedText(std::string value) {
    UErrorCode status = U_ZERO_ERROR;
    const icu::Normalizer2* normalizer = icu::Normalizer2::getNFDInstance(status);
    if (U_FAILURE(status) || !normalizer) return value;
    icu::UnicodeString folded = icu::UnicodeString::fromUTF8(value);
    folded.foldCase();
    icu::UnicodeString decomposed;
    normalizer->normalize(folded, decomposed, status);
    if (U_FAILURE(status)) return value;
    icu::UnicodeString comparable;
    for (int32_t offset = 0; offset < decomposed.length();) {
        const UChar32 codepoint = decomposed.char32At(offset);
        offset += U16_LENGTH(codepoint);
        const int8_t category = u_charType(codepoint);
        if (category == U_NON_SPACING_MARK || category == U_COMBINING_SPACING_MARK ||
            category == U_ENCLOSING_MARK) continue;
        comparable.append(codepoint);
    }
    std::string result;
    comparable.toUTF8String(result);
    return result;
}
struct ComparableText {
    std::string text;
    std::vector<std::size_t> originalBegin;
    std::vector<std::size_t> originalEnd;
};
ComparableText comparableText(const std::string& text) {
    ComparableText result;
    for (std::size_t position = 0; position < text.size();) {
        const std::size_t begin = position;
        int32_t offset = static_cast<int32_t>(position);
        UChar32 codepoint = -1;
        U8_NEXT(text.data(), offset, static_cast<int32_t>(text.size()), codepoint);
        position = static_cast<std::size_t>(offset);
        if (codepoint < 0) continue;
        icu::UnicodeString unit(codepoint);
        const std::string comparable = foldedText([&unit] {
            std::string value;
            unit.toUTF8String(value);
            return value;
        }());
        result.text += comparable;
        result.originalBegin.insert(result.originalBegin.end(), comparable.size(), begin);
        result.originalEnd.insert(result.originalEnd.end(), comparable.size(), position);
    }
    return result;
}
bool boundarySensitive(UChar32 codepoint) {
    if (codepoint < 0 || !u_isalnum(codepoint)) return false;
    return !(codepoint >= 0x3400 && codepoint <= 0x9fff) &&
           !(codepoint >= 0xf900 && codepoint <= 0xfaff) &&
           !(codepoint >= 0x3040 && codepoint <= 0x30ff) &&
           !(codepoint >= 0xac00 && codepoint <= 0xd7af);
}
UChar32 codepointAfter(const std::string& text, std::size_t position) {
    if (position >= text.size()) return -1;
    int32_t offset = static_cast<int32_t>(position);
    UChar32 value = -1;
    U8_NEXT(text.data(), offset, static_cast<int32_t>(text.size()), value);
    return value;
}
UChar32 codepointBefore(const std::string& text, std::size_t position) {
    if (position == 0 || position > text.size()) return -1;
    int32_t offset = static_cast<int32_t>(position);
    UChar32 value = -1;
    U8_PREV(text.data(), 0, offset, value);
    return value;
}
std::vector<std::pair<std::size_t, std::size_t>> wholeTermRanges(
    const std::string& text, const ComparableText& folded, const std::string& term) {
    std::vector<std::pair<std::size_t, std::size_t>> ranges;
    const std::string foldedTerm = foldedText(term);
    if (foldedTerm.empty()) return ranges;
    const bool checkLeft = boundarySensitive(codepointAfter(term, 0));
    const bool checkRight = boundarySensitive(codepointBefore(term, term.size()));
    for (std::size_t position = 0;
         (position = folded.text.find(foldedTerm, position)) != std::string::npos;
         position += foldedTerm.size()) {
        const std::size_t foldedEnd = position + foldedTerm.size();
        if (position > 0 && folded.originalBegin[position] == folded.originalBegin[position - 1])
            continue;
        if (foldedEnd < folded.text.size() &&
            folded.originalEnd[foldedEnd - 1] == folded.originalEnd[foldedEnd])
            continue;
        const std::size_t originalBegin = folded.originalBegin[position];
        const std::size_t originalEnd = folded.originalEnd[foldedEnd - 1];
        if (checkLeft && boundarySensitive(codepointBefore(text, originalBegin))) continue;
        if (checkRight && boundarySensitive(codepointAfter(text, originalEnd))) continue;
        ranges.emplace_back(originalBegin, originalEnd);
    }
    return ranges;
}
std::string vocabularyTerm(const VocabularyEntry& entry, const std::string& languageCode) {
    if (languageCode == "en") return entry.english;
    if (languageCode == "es") return entry.spanish;
    if (languageCode == "zh") return entry.chinese;
    return {};
}
std::string pinyinForChinese(const std::string& text) {
    if (text.empty()) return {};
    static std::mutex mutex;
    static UErrorCode creationStatus = U_ZERO_ERROR;
    static std::unique_ptr<icu::Transliterator> transliterator(
        icu::Transliterator::createInstance(
            icu::UnicodeString("Han-Latin"), UTRANS_FORWARD, creationStatus));
    static std::map<std::string, std::string> cache;
    std::lock_guard lock(mutex);
    if (const auto found = cache.find(text); found != cache.end()) return found->second;
    if (U_FAILURE(creationStatus) || !transliterator) return {};
    icu::UnicodeString value = icu::UnicodeString::fromUTF8(text);
    transliterator->transliterate(value);
    std::string output;
    value.toUTF8String(output);
    if (cache.size() >= 512) cache.clear();
    cache.emplace(text, output);
    return output;
}
std::vector<std::size_t> matchingVocabulary(const TranslatedText& text,
                                             const std::vector<VocabularyEntry>& vocabulary) {
    std::vector<std::size_t> matches;
    const ComparableText english = comparableText(text.english);
    const ComparableText spanish = comparableText(text.spanish);
    const ComparableText chinese = comparableText(text.chinese);
    for (std::size_t index = 0; index < vocabulary.size(); ++index) {
        const auto& entry = vocabulary[index];
        if (!wholeTermRanges(text.english, english, entry.english).empty() ||
            !wholeTermRanges(text.spanish, spanish, entry.spanish).empty() ||
            !wholeTermRanges(text.chinese, chinese, entry.chinese).empty()) {
            matches.push_back(index);
        }
    }
    return matches;
}
std::string wordAtUtf8Byte(const std::string& text, std::size_t bytePosition) {
    if (text.empty() || bytePosition >= text.size()) return {};
    UErrorCode status = U_ZERO_ERROR;
    std::unique_ptr<icu::BreakIterator> words(
        icu::BreakIterator::createWordInstance(icu::Locale::getDefault(), status));
    if (U_FAILURE(status) || !words) return {};
    const icu::UnicodeString value = icu::UnicodeString::fromUTF8(text);
    const icu::UnicodeString prefix = icu::UnicodeString::fromUTF8(
        icu::StringPiece(text.data(), static_cast<int32_t>(bytePosition)));
    const int32_t position = std::min(prefix.length(), std::max(0, value.length() - 1));
    words->setText(value);
    int32_t begin = words->preceding(position + 1);
    int32_t end = words->following(position);
    if (begin == icu::BreakIterator::DONE) begin = 0;
    if (end == icu::BreakIterator::DONE) end = value.length();
    while (begin < end && !u_isalnum(value.char32At(begin))) begin += U16_LENGTH(value.char32At(begin));
    while (end > begin && !u_isalnum(value.char32At(end - 1)))
        end -= U16_LENGTH(value.char32At(end - 1));
    std::string result;
    value.tempSubStringBetween(begin, end).toUTF8String(result);
    return result;
}
void drawHighlightedCaption(const std::string& text, const std::vector<std::string>& terms,
                            ImU32 normalColor, float verticalOffset = 0.0f,
                            bool keepWordsTogether = false, bool justifyPastText = false,
                            float borderInset = 0.0f,
                            CaptionLayoutAnimation* animation = nullptr,
                            const std::function<void(const std::string&, bool)>& onWordClicked = {}) {
    std::vector<bool> highlighted(text.size(), false);
    const ComparableText comparable = comparableText(text);
    for (const auto& term : terms) {
        for (const auto& [begin, end] : wholeTermRanges(text, comparable, term)) {
            for (std::size_t byte = begin; byte < std::min(text.size(), end); ++byte) {
                highlighted[byte] = true;
            }
        }
    }
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 contentOrigin = ImGui::GetCursorScreenPos();
    const float inset = std::max(0.0f, borderInset);
    ImVec2 origin(contentOrigin.x + inset, contentOrigin.y + inset);
    origin.y -= verticalOffset;
    const float maximumX = std::max(origin.x + 1.0f,
        contentOrigin.x + ImGui::GetContentRegionAvail().x - inset);
    const float lineHeight = ImGui::GetTextLineHeightWithSpacing();
    auto nextCharacter = [&text](std::size_t position) {
        std::size_t next = position + 1;
        while (next < text.size() &&
               (static_cast<unsigned char>(text[next]) & 0xc0) == 0x80) ++next;
        return next;
    };
    auto codepoint = [&text](std::size_t position, std::size_t next) {
        const auto first = static_cast<unsigned char>(text[position]);
        if (first < 0x80) return static_cast<unsigned int>(first);
        unsigned int value = first & (first < 0xe0 ? 0x1f : first < 0xf0 ? 0x0f : 0x07);
        for (std::size_t byte = position + 1; byte < next; ++byte)
            value = (value << 6) | (static_cast<unsigned char>(text[byte]) & 0x3f);
        return value;
    };
    auto drawRange = [&](std::size_t begin, std::size_t end, float& x, float y) {
        for (std::size_t position = begin; position < end;) {
            const std::size_t next = nextCharacter(position);
            const ImVec2 size = ImGui::CalcTextSize(text.data() + position, text.data() + next);
            const ImVec2 minimum(x, y);
            const ImVec2 maximum(x + size.x, y + lineHeight);
            if (onWordClicked && ImGui::IsMouseHoveringRect(minimum, maximum)) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                    onWordClicked(wordAtUtf8Byte(text, position), highlighted[position]);
            }
            draw->AddText(ImVec2(x, y), highlighted[position] ? IM_COL32(255, 70, 70, 255)
                                                              : normalColor,
                          text.data() + position, text.data() + next);
            x += size.x;
            position = next;
        }
    };
    if (keepWordsTogether) {
        struct Word { std::size_t begin, end; float width, gap; };
        struct Line { std::vector<Word> words; float width = 0.0f; std::size_t begin = 0, end = 0; };
        std::vector<Line> lines;
        Line line;
        float pendingGap = 0.0f;
        auto finishLine = [&] {
            if (!line.words.empty()) {
                line.begin = line.words.front().begin;
                line.end = line.words.back().end;
                lines.push_back(std::move(line));
                line = {};
            }
            pendingGap = 0.0f;
        };
        const float maximumWidth = std::max(1.0f, maximumX - origin.x);
        for (std::size_t position = 0; position < text.size();) {
            const std::size_t next = nextCharacter(position);
            if (text[position] == '\n') { finishLine(); position = next; continue; }
            if (text[position] == ' ' || text[position] == '\t') {
                pendingGap += ImGui::CalcTextSize(text.data() + position, text.data() + next).x;
                position = next;
                continue;
            }
            const unsigned int firstCodepoint = codepoint(position, next);
            const bool cjk = (firstCodepoint >= 0x3400 && firstCodepoint <= 0x9fff) ||
                             (firstCodepoint >= 0xf900 && firstCodepoint <= 0xfaff);
            std::size_t end = next;
            if (!cjk) {
                while (end < text.size() && text[end] != ' ' && text[end] != '\t' && text[end] != '\n') {
                    const std::size_t following = nextCharacter(end);
                    const unsigned int value = codepoint(end, following);
                    if ((value >= 0x3400 && value <= 0x9fff) || (value >= 0xf900 && value <= 0xfaff)) break;
                    end = following;
                }
            }
            const float width = ImGui::CalcTextSize(text.data() + position, text.data() + end).x;
            if (!line.words.empty() && line.width + pendingGap + width > maximumWidth) finishLine();
            const float gap = line.words.empty() ? 0.0f : pendingGap;
            line.words.push_back({position, end, width, gap});
            line.width += gap + width;
            pendingGap = 0.0f;
            position = end;
        }
        finishLine();
        if (lines.empty()) lines.push_back({});
        if (animation && animation->lineJustification.size() > 512)
            animation->lineJustification.clear();
        const float deltaTime = std::clamp(ImGui::GetIO().DeltaTime, 0.001f, 0.1f);
        const float justificationSmoothing = 1.0f - std::exp(-deltaTime * 2.5f);
        for (std::size_t lineIndex = 0; lineIndex < lines.size(); ++lineIndex) {
            auto& current = lines[lineIndex];
            float factor = 0.0f;
            if (animation && !current.words.empty()) {
                const std::string key = std::to_string(current.begin) + ":" + std::to_string(current.end);
                float& animated = animation->lineJustification[key];
                const float target = justifyPastText && lineIndex + 1 < lines.size() ? 1.0f : 0.0f;
                animated += (target - animated) * justificationSmoothing;
                factor = animated;
            }
            std::size_t gaps = 0;
            for (const auto& word : current.words) if (word.gap > 0.0f) ++gaps;
            const float addedGap = gaps > 0
                ? std::max(0.0f, maximumWidth - current.width) * factor / gaps : 0.0f;
            float x = origin.x;
            const float y = origin.y + static_cast<float>(lineIndex) * lineHeight;
            for (const auto& word : current.words) {
                if (word.gap > 0.0f) x += word.gap + addedGap;
                drawRange(word.begin, word.end, x, y);
            }
        }
        ImGui::Dummy(ImVec2(0.0f, inset + std::max(lineHeight, lines.size() * lineHeight)));
        return;
    }
    float x = origin.x;
    float y = origin.y;
    for (std::size_t position = 0; position < text.size();) {
        const std::size_t next = nextCharacter(position);
        if (text[position] == '\n') {
            x = origin.x;
            y += lineHeight;
            position = next;
            continue;
        }
        const ImVec2 size = ImGui::CalcTextSize(text.data() + position, text.data() + next);
        if (x > origin.x && x + size.x > maximumX) {
            x = origin.x;
            y += lineHeight;
            if (text[position] == ' ') {
                position = next;
                continue;
            }
        }
        drawRange(position, next, x, y);
        position = next;
    }
    ImGui::Dummy(ImVec2(0.0f, inset + std::max(lineHeight, y - origin.y + lineHeight)));
}
void updatePredictiveCaptionScroll(CaptionScrollPrediction& prediction) {
    const float contentHeight = ImGui::GetCursorPosY();
    const float midpoint = ImGui::GetWindowHeight() * 0.5f;
    const float deltaTime = std::clamp(ImGui::GetIO().DeltaTime, 0.001f, 0.1f);
    const float measuredGrowth = prediction.previousContentHeight > 0.0f
        ? (contentHeight - prediction.previousContentHeight) / deltaTime : 0.0f;
    prediction.growthPixelsPerSecond = prediction.growthPixelsPerSecond * 0.82f +
        std::max(0.0f, measuredGrowth) * 0.18f;
    const float predictedGrowth = std::clamp(prediction.growthPixelsPerSecond * 0.22f,
        0.0f, ImGui::GetTextLineHeightWithSpacing());
    const float predictedTarget = std::max(0.0f, contentHeight + predictedGrowth - midpoint);
    prediction.targetPosition = contentHeight + 1.0f < prediction.previousContentHeight
        ? predictedTarget : std::max(prediction.targetPosition, predictedTarget);
    const float smoothing = 1.0f - std::exp(-deltaTime * 5.0f);
    prediction.scrollPosition +=
        (prediction.targetPosition - prediction.scrollPosition) * smoothing;
    prediction.previousContentHeight = contentHeight;
    ImGui::Dummy(ImVec2(0.0f, midpoint));
    // Glyphs receive the floating-point offset directly. Keeping ImGui's
    // child scroll at zero avoids content-boundary clamping by wrapped lines.
    ImGui::SetScrollY(0.0f);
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
    TranslatedText captionBase;
    unsigned long long lastCaptionSequence = 0;
    bool reportedError = false;
    bool hasRealtimeCaptions = false;
    bool helperReady = false;
    std::array<unsigned long long, 3> billedFrames{};
    std::array<double, 3> audioRates{};
    std::chrono::steady_clock::time_point lastTransportSend{};

    bool start(const std::string& script, const std::string& key,
               const std::string& columnSpecs, bool sourceTranscription, TranscriptionBackend backend,
               const std::string& inputLanguage, std::array<double, 3> rates, TranslatedText base) {
        int inputPipe[2], outputPipe[2];
        if (pipe(inputPipe) || pipe(outputPipe)) return false;
        pid = fork();
        if (pid == 0) {
            dup2(inputPipe[0], STDIN_FILENO);
            dup2(outputPipe[1], STDOUT_FILENO);
            close(inputPipe[0]); close(inputPipe[1]);
            close(outputPipe[0]); close(outputPipe[1]);
            unsetenv(keyVariables[1 - keySlot(backend)]);
            setenv(keyVariables[keySlot(backend)], key.c_str(), 1);
            setenv("JTRANSLATE_REALTIME_MODEL", backendInfo(backend).model, 1);
            setenv("JTRANSLATE_REALTIME_INPUT_LANGUAGE", inputLanguage.c_str(), 1);
            setenv("JTRANSLATE_COLUMN_SPECS", columnSpecs.c_str(), 1);
            setenv("JTRANSLATE_SOURCE_TRANSCRIPTION", sourceTranscription ? "1" : "0", 1);
            execlp("python3", "python3", script.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }
        close(inputPipe[0]); close(outputPipe[1]);
        input = inputPipe[1]; output = outputPipe[0];
        fcntl(input, F_SETFL, fcntl(input, F_GETFL) | O_NONBLOCK);
        fcntl(output, F_SETFL, fcntl(output, F_GETFL) | O_NONBLOCK);
        captionBase = std::move(base);
        lastCaptionSequence = 0;
        reportedError = false;
        helperReady = false;
        billedFrames.fill(0);
        audioRates = rates;
        lastTransportSend = {};
        return pid > 0;
    }

    void stop(SharedInput& state) {
        if (input >= 0) close(input);
        input = -1;
        if (pid > 0) {
            const auto waitAndDrain = [&](auto budget) {
                const auto deadline = std::chrono::steady_clock::now() + budget;
                do {
                    receive(state);
                    const auto result = waitpid(pid, nullptr, WNOHANG);
                    if (result == pid || (result < 0 && errno == ECHILD)) return true;
                    std::this_thread::sleep_for(std::chrono::milliseconds(25));
                } while (std::chrono::steady_clock::now() < deadline);
                return false;
            };
            // Allow the helper's 15-second session drain while consuming its output.
            if (!waitAndDrain(std::chrono::seconds(17))) {
                kill(pid, SIGTERM);
                if (!waitAndDrain(std::chrono::seconds(1))) {
                    std::cerr << "JTranslate realtime: helper shutdown timed out; forcing exit\n";
                    kill(pid, SIGKILL);
                    while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
                }
            }
            receive(state);
        }
        if (output >= 0) close(output);
        output = -1; pid = -1; pending.clear(); captionBase = {};
    }

    bool reapIfExited(SharedInput& state) {
        if (pid <= 0) return false;
        int status = 0;
        const pid_t result = waitpid(pid, &status, WNOHANG);
        if (result == 0 || (result < 0 && errno != ECHILD)) return false;
        receive(state);
        if (input >= 0) close(input);
        if (output >= 0) close(output);
        input = output = -1;
        pid = -1;
        pending.clear(); captionBase = {};
        return true;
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
        const auto* bytes = reinterpret_cast<const char*>(pcm.data());
        const std::size_t size = pcm.size() * sizeof(int16_t);
        std::size_t offset = 0;
        while (offset < size) {
            pollfd writable{input, POLLOUT, 0};
            if (poll(&writable, 1, 500) <= 0 || !(writable.revents & POLLOUT)) return false;
            const ssize_t count = write(input, bytes + offset, size - offset);
            if (count <= 0) return false;
            offset += static_cast<std::size_t>(count);
        }
        return true;
    }

    void markSpeechBoundary() const {
        if (pid > 0 && helperReady) kill(pid, SIGUSR1);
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
                helperReady = true;
                const auto diagnostics = json.value("_diagnostics", nlohmann::json::object());
                const auto counts = diagnostics.value("output_events", nlohmann::json::object());
                double newCharge = 0.0;
                state.realtimeOutputEvents[0].store(counts.value("english", 0ULL));
                state.realtimeOutputEvents[1].store(counts.value("spanish", 0ULL));
                state.realtimeOutputEvents[2].store(counts.value("chinese", 0ULL));
                state.realtimeSourceEvents.store(diagnostics.value("source_events", 0ULL));
                {
                    static constexpr const char* slots[] = {"english", "spanish", "chinese"};
                    const auto fallback = diagnostics.value("source_fallback",
                        std::vector<std::string>{});
                    const auto frames = diagnostics.value("audio_frames_sent", nlohmann::json::object());
                    const auto queued = diagnostics.value("audio_frames_queued", nlohmann::json::object());
                    const auto replayed = diagnostics.value("audio_frames_replayed", nlohmann::json::object());
                    const auto dropped = diagnostics.value("audio_frames_dropped", nlohmann::json::object());
                    const auto ages = diagnostics.value("last_output_age_ms", nlohmann::json::object());
                    std::lock_guard sessionLock(state.sessionMutex);
                    for (std::size_t index = 0; index < state.sessionSourceFallback.size(); ++index) {
                        state.sessionSourceFallback[index] =
                            std::find(fallback.begin(), fallback.end(), slots[index]) != fallback.end();
                        state.sessionAudioFrames[index] = frames.value(slots[index], 0ULL);
                        const auto framesSent = state.sessionAudioFrames[index];
                        if (framesSent > billedFrames[index]) {
                            newCharge += audioRates[index] * (framesSent - billedFrames[index]) / 300.0;
                            billedFrames[index] = framesSent;
                        }
                        state.sessionQueuedFrames[index] = queued.value(slots[index], 0ULL);
                        state.sessionReplayedFrames[index] = replayed.value(slots[index], 0ULL);
                        state.sessionDroppedFrames[index] = dropped.value(slots[index], 0ULL);
                        const auto age = ages.find(slots[index]);
                        state.sessionOutputAgeMs[index] =
                            age != ages.end() && age->is_number_integer() ? age->get<long long>() : -1;
                    }
                    const auto source = diagnostics.find("source_language");
                    state.detectedSourceLanguage =
                        source != diagnostics.end() && source->is_string() ? source->get<std::string>() : "";
                    state.helperAudioFrames = diagnostics.value("audio_input_frames", 0ULL);
                    state.helperPublishSequence = diagnostics.value("publish_sequence", 0ULL);
                }
                if (newCharge > 0.0) {
                    {
                        std::lock_guard lock(state.chargeMutex);
                        state.estimatedChargeDollars += newCharge;
                    }
                    lastTransportSend = std::chrono::steady_clock::now();
                }
                if (json.contains("status")) {
                    const std::string status = json.value("status", "disconnected");
                    state.backendConnected.store(json.value("connected", false));
                    if (json.contains("sessions") && json["sessions"].is_object()) {
                        std::lock_guard sessionLock(state.sessionMutex);
                        const auto& sessions = json["sessions"];
                        state.sessionStates[0] = sessions.value("english", "disconnected");
                        state.sessionStates[1] = sessions.value("spanish", "disconnected");
                        state.sessionStates[2] = sessions.value("chinese", "disconnected");
                    }
                    if (status == "metrics") continue;
                    std::lock_guard lock(state.backendMutex);
                    state.backendStatus = json.value("message", status);
                    if (status == "error") {
                        reportedError = true;
                        state.lastBackendError = state.backendStatus;
                    }
                    if (status == "closing") {
                        state.lastWebSocketClose = state.backendStatus;
                        ++state.webSocketCloseEvents;
                    }
                    continue;
                }
                const auto sequence = diagnostics.value("publish_sequence", 0ULL);
                const bool stale = sequence <= lastCaptionSequence;
                lastCaptionSequence = std::max(lastCaptionSequence, sequence);
                const auto preserveHistory = [](const std::string& history, const std::string& current) {
                    if (history.empty()) return current;
                    if (current.empty()) return history;
                    return history + (std::isspace(static_cast<unsigned char>(history.back())) ? "" : " ") + current;
                };
                const std::array<std::string, 3> candidates{{
                    preserveHistory(captionBase.english, json.value("english", "")),
                    preserveHistory(captionBase.spanish, json.value("spanish", "")),
                    preserveHistory(captionBase.chinese, json.value("chinese", ""))}};
                std::lock_guard lock(state.textMutex);
                std::array<std::string*, 3> visible{{
                    &state.current.english, &state.current.spanish, &state.current.chinese}};
                for (std::size_t index = 0; index < visible.size(); ++index) {
                    if (stale || candidates[index].empty()) {
                        if (!visible[index]->empty() && candidates[index] != *visible[index])
                            ++state.captionRegressionsPrevented[index];
                        continue;
                    }
                    *visible[index] = candidates[index];
                    hasRealtimeCaptions = true;
                }
            } catch (...) {}
        }
        state.transportSending.store(
            std::chrono::steady_clock::now() - lastTransportSend < std::chrono::milliseconds(750));
    }
};
struct VoiceActivityGate {
    struct BufferedFrame {
        std::vector<float> samples;
        bool speech = false;
    };
    std::deque<BufferedFrame> delayedFrames;
    std::deque<float> noiseHistory;
    float noiseFloor = 0.0f;
    float lastRms = 0.0f;
    float lastThreshold = 0.0015f;
    std::size_t calibrationSamples = 0;
    std::size_t silenceSamples = 0;
    bool active = false;

    bool calibrating(unsigned int sampleRate) const {
        return calibrationSamples < sampleRate;
    }

    bool releasing() const { return active && silenceSamples > 0; }

    void recordNoise(float rms, bool calibration = false) {
        noiseHistory.push_back(rms);
        if (noiseHistory.size() > 25) noiseHistory.pop_front();
        std::vector<float> sorted(noiseHistory.begin(), noiseHistory.end());
        std::sort(sorted.begin(), sorted.end());
        const std::size_t percentile = std::min(sorted.size() - 1, sorted.size() / 5);
        const float estimate = std::clamp(sorted[percentile], 0.00005f, 0.03f);
        const float rate = calibration || noiseFloor == 0.0f ? 0.35f : 0.04f;
        noiseFloor = noiseFloor == 0.0f ? estimate : noiseFloor + (estimate - noiseFloor) * rate;
    }

    BufferedFrame process(const std::vector<float>& samples, unsigned int sampleRate) {
        if (samples.empty()) return {};
        double energy = 0.0;
        double windowEnergy = 0.0;
        float peak = 0.0f;
        float onsetRms = 0.0f;
        const std::size_t windowSamples = std::max<std::size_t>(1, sampleRate / 50);
        for (std::size_t i = 0; i < samples.size(); ++i) {
            const float sample = samples[i];
            energy += sample * sample;
            windowEnergy += sample * sample;
            peak = std::max(peak, std::abs(sample));
            if ((i + 1) % windowSamples == 0 || i + 1 == samples.size()) {
                const auto length = (i % windowSamples) + 1;
                onsetRms = std::max(onsetRms, static_cast<float>(std::sqrt(windowEnergy / length)));
                windowEnergy = 0.0;
            }
        }
        const float rms = static_cast<float>(std::sqrt(energy / samples.size()));
        lastRms = rms;
        if (calibrating(sampleRate)) {
            recordNoise(rms, true);
            calibrationSamples += samples.size();
            lastThreshold = std::max(0.0005f, noiseFloor * 1.8f);
            delayedFrames.push_back({samples, false});
            return {};
        }

        const float startThreshold = std::max(0.0005f, noiseFloor * 1.8f);
        const float releaseThreshold = std::max(0.00035f, noiseFloor * 1.2f);
        lastThreshold = active ? releaseThreshold : startThreshold;

        if (active) {
            const bool quiet = rms < releaseThreshold &&
                peak < std::max(0.001f, noiseFloor * 2.4f);
            silenceSamples = quiet ? silenceSamples + samples.size() : 0;
            if (silenceSamples >= static_cast<std::size_t>(sampleRate * 0.5f)) {
                active = false;
                silenceSamples = 0;
            }
            // Keep the bounded release tail. A low-energy final syllable can
            // satisfy the quiet threshold even though it is still speech.
            // After release, the worker can still forward a bounded quiet tail.
            delayedFrames.push_back({samples, active});
        } else {
            const bool candidate = onsetRms >= startThreshold &&
                peak >= std::max(0.0012f, noiseFloor * 2.8f);
            delayedFrames.push_back({samples, candidate});
            if (candidate) {
                active = true;
                // Preserve the soft lead-in that preceded the threshold
                // crossing. These frames have not reached the API yet.
                for (auto& frame : delayedFrames) frame.speech = true;
            } else {
                recordNoise(rms);
            }
        }
        // Round up so the running queue contains at least one second before
        // the frame that opened the gate, even at nonstandard capture rates.
        const std::size_t delayFrames = (sampleRate + samples.size() - 1) / samples.size();
        if (delayedFrames.size() <= delayFrames) return {};
        BufferedFrame output = std::move(delayedFrames.front());
        delayedFrames.pop_front();
        return output;
    }

    void reset() {
        noiseFloor = 0.0f;
        noiseHistory.clear();
        delayedFrames.clear();
        calibrationSamples = 0;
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
    std::size_t finalWordFlushFramesRemaining = 0;
    constexpr std::size_t kFinalWordFlushFrames = 10;
    auto nextRealtimeStart = std::chrono::steady_clock::now();
    std::string activeKey;
    std::string activeLanguages;
    std::string activeInputLanguage;
    auto activeBackend = TranscriptionBackend::LocalLargeV3;
    bool activeSourceTranscription = false;
    signal(SIGPIPE, SIG_IGN);
    while (!state->stop) {
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        const auto backend = state->transcriptionBackend.load();
        const bool cloud = backend != TranscriptionBackend::LocalLargeV3;
        const std::size_t chunkSamples = cloud ? options.sampleRate / 5 : static_cast<std::size_t>(
            options.sampleRate * state->processingSeconds.load(std::memory_order_relaxed));
        if (cloud) {
            if (!state->openaiConnectionRequested.load()) {
                if (realtime.pid > 0) realtime.stop(*state);
                voiceGate.reset();
                finalWordFlushFramesRemaining = 0;
                state->backendConnected.store(false);
                clearSessionStates(*state);
                state->voiceActive.store(false);
                state->voiceReleasing.store(false);
                state->voiceCalibrating.store(true);
                state->audioSending.store(false);
                state->audioFlushing.store(false);
                {
                    std::lock_guard lock(state->audioMutex);
                    state->audio.clear();
                }
                std::lock_guard lock(state->backendMutex);
                state->backendStatus = "Ready — press Connect";
                continue;
            }
            std::string key, script, inputLanguage;
            {
                std::lock_guard lock(state->backendMutex);
                key = state->apiKeys[keySlot(backend)];
                script = state->openaiRealtimeScript;
            }
            std::string languages;
            std::array<double, 3> rates{};
            {
                std::lock_guard lock(state->languageMutex);
                if (usesSpeechmatics(backend))
                    inputLanguage = state->languages[state->speechmaticsInputColumn].code;
                static constexpr const char* slots[] = {"english", "spanish", "chinese"};
                for (std::size_t index = 0; index < state->languages.size(); ++index) {
                    if (!state->columnEnabled[index]) continue;
                    if (!languages.empty()) languages += ',';
                    languages += slots[index];
                    languages += ':';
                    languages += state->languages[index].code;
                    rates[index] = ratePerMinute(backend, state->languages[index].code != inputLanguage);
                }
            }
            if (languages.empty()) {
                if (realtime.pid > 0) realtime.stop(*state);
                voiceGate.reset();
                finalWordFlushFramesRemaining = 0;
                state->backendConnected.store(false);
                clearSessionStates(*state);
                state->voiceActive.store(false);
                state->voiceReleasing.store(false);
                state->audioSending.store(false);
                state->audioFlushing.store(false);
                {
                    std::lock_guard lock(state->audioMutex);
                    state->audio.clear();
                }
                std::lock_guard lock(state->backendMutex);
                state->backendStatus = "No caption columns open — add a language column";
                continue;
            }
            if (key.empty() || script.empty()) {
                if (realtime.pid > 0) realtime.stop(*state);
                voiceGate.reset();
                finalWordFlushFramesRemaining = 0;
                state->backendConnected.store(false);
                clearSessionStates(*state);
                state->voiceActive.store(false);
                state->voiceReleasing.store(false);
                state->voiceCalibrating.store(true);
                state->audioSending.store(false);
                state->audioFlushing.store(false);
                std::lock_guard lock(state->backendMutex);
                state->backendStatus = key.empty() ? "Enter a provider API key" : "Realtime helper unavailable";
                continue;
            }
            const bool sourceTranscription = backend == TranscriptionBackend::OpenAI &&
                state->sourceTranscription.load();
            if (realtime.pid <= 0 || key != activeKey || languages != activeLanguages ||
                sourceTranscription != activeSourceTranscription || backend != activeBackend ||
                inputLanguage != activeInputLanguage) {
                if (realtime.pid <= 0 && std::chrono::steady_clock::now() < nextRealtimeStart)
                    continue;
                realtime.stop(*state);
                TranslatedText captionBase;
                if (realtime.hasRealtimeCaptions) {
                    std::lock_guard lock(state->textMutex);
                    captionBase = state->current;
                }
                state->backendConnected.store(false);
                clearSessionStates(*state);
                if (!realtime.start(script, key, languages, sourceTranscription, backend,
                                    inputLanguage, rates, std::move(captionBase))) {
                    nextRealtimeStart = std::chrono::steady_clock::now() + std::chrono::seconds(2);
                    std::lock_guard lock(state->backendMutex);
                    state->backendStatus = "Could not start realtime translation";
                    state->lastBackendError = state->backendStatus;
                    continue;
                }
                activeKey = key;
                activeLanguages = languages;
                activeSourceTranscription = sourceTranscription;
                activeBackend = backend;
                activeInputLanguage = inputLanguage;
                state->realtimeProcessStarts.fetch_add(1);
                for (auto& count : state->realtimeOutputEvents) count.store(0);
                state->realtimeSourceEvents.store(0);
                std::lock_guard lock(state->backendMutex);
                state->backendStatus = "Connecting realtime translation sessions…";
            }
            realtime.receive(*state);
            if (realtime.reapIfExited(*state)) {
                nextRealtimeStart = std::chrono::steady_clock::now() + std::chrono::seconds(2);
                activeKey.clear();
                activeLanguages.clear();
                state->backendConnected.store(false);
                clearSessionStates(*state);
                state->audioSending.store(false);
                state->audioFlushing.store(false);
                std::lock_guard lock(state->backendMutex);
                state->backendStatus = "Realtime helper exited; reconnecting all sessions…";
                if (!realtime.reportedError) state->lastBackendError = state->backendStatus;
                continue;
            }
        } else if (realtime.pid > 0) {
            realtime.stop(*state); activeKey.clear();
            voiceGate.reset();
            finalWordFlushFramesRemaining = 0;
            state->backendConnected.store(false);
            state->voiceActive.store(false);
            state->voiceReleasing.store(false);
            clearSessionStates(*state);
            state->audioSending.store(false);
            state->audioFlushing.store(false);
            std::lock_guard lock(state->backendMutex);
            state->backendStatus = "Local service ready";
        }
        std::vector<float> samples;
        {
            std::lock_guard lock(state->audioMutex);
            if (state->audio.size() < chunkSamples) continue;
            samples.assign(state->audio.begin(), state->audio.begin() + chunkSamples);
            state->audio.erase(state->audio.begin(), state->audio.begin() + chunkSamples);
        }
        if (cloud) {
            const bool wasVoiceActive = voiceGate.active;
            auto frame = voiceGate.process(samples, options.sampleRate);
            state->voiceActive.store(voiceGate.active);
            state->voiceReleasing.store(voiceGate.releasing());
            state->voiceCalibrating.store(voiceGate.calibrating(options.sampleRate));
            state->voiceRms.store(voiceGate.lastRms);
            state->voiceThreshold.store(voiceGate.lastThreshold);
            state->voiceNoiseFloor.store(voiceGate.noiseFloor);
            if (!wasVoiceActive && voiceGate.active)
                realtime.markSpeechBoundary();
            auto& gated = frame.samples;
            if (gated.empty() || (!frame.speech && finalWordFlushFramesRemaining == 0)) {
                state->withheldSamples.fetch_add(gated.size());
                state->audioSending.store(false);
                state->audioFlushing.store(false);
                continue;
            }
            // Forward the next two seconds of captured audio in FIFO order
            // after speech and its release tail. Never synthesize padding.
            if (frame.speech)
                finalWordFlushFramesRemaining = kFinalWordFlushFrames;
            else
                --finalWordFlushFramesRemaining;
            state->audioFlushing.store(!frame.speech);
            if (!realtime.send(gated, options.sampleRate)) {
                state->audioSending.store(false);
                state->audioFlushing.store(false);
                const bool wasConnected = state->backendConnected.exchange(false);
                if (wasConnected) {
                    std::lock_guard lock(state->backendMutex);
                    state->backendStatus = "WebSocket audio stream disconnected";
                    state->lastBackendError = state->backendStatus;
                }
                realtime.stop(*state);
                nextRealtimeStart = std::chrono::steady_clock::now() + std::chrono::seconds(2);
                activeKey.clear();
                activeLanguages.clear();
            } else {
                state->audioSending.store(true);
                state->sentSamples.fetch_add(gated.size());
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
    realtime.stop(*state);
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
    state->audioBufferLimitSamples.store(static_cast<std::size_t>(options.sampleRate) * 3);
    loadSettings(*state);
    std::thread(runControlServer, state).detach();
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
        state->microphoneRunning.store(false);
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
            state->microphoneRunning.store(true);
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
                for (std::size_t slot = 0; slot < state->apiKeys.size(); ++slot) {
                    state->apiKeys[slot] = loadApiKey(slot);
                    if (const char* key = std::getenv(keyVariables[slot])) state->apiKeys[slot] = key;
                }
            }
            {
                std::lock_guard lock(state->textMutex);
                state->current = {"Listening for speech…", "Escuchando…", "正在聆听…"};
            }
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
    std::array<std::array<char, 512>, 2> apiKeyInputs{};
    std::vector<VocabularyEdit> vocabularyEdits;
    unsigned long long vocabularyEditRevision = 0;
    std::array<std::array<char, 64>, 3> languageSearch{};
    std::array<CaptionScrollPrediction, 3> captionScroll{};
    std::array<CaptionScrollPrediction, 3> overlayCaptionScroll{};
    std::array<CaptionLayoutAnimation, 3> captionLayout{};
    std::array<CaptionLayoutAnimation, 3> overlayCaptionLayout{};
    std::array<joverlay::Texture, 7> backgroundTextures{};
    bool backgroundsLoaded = false;
    {
        std::lock_guard lock(state->backendMutex);
        for (std::size_t slot = 0; slot < apiKeyInputs.size(); ++slot)
            std::strncpy(apiKeyInputs[slot].data(), state->apiKeys[slot].c_str(), apiKeyInputs[slot].size() - 1);
    }
    int result = 0;
    // Keep one alpha-capable compositor surface for the process lifetime.
    // Normal mode paints an opaque root; overlay mode leaves it transparent.
    window.transparent = true;
    do {
        result = joverlay::runVulkanWindow(window, [&](double, int width, int height) {
        state->microphoneRunning.store(audio && audio->isStreamRunning());
        const bool growText = ImGui::GetIO().KeyCtrl &&
            (ImGui::IsKeyPressed(ImGuiKey_Equal) || ImGui::IsKeyPressed(ImGuiKey_KeypadAdd));
        const bool shrinkText = ImGui::GetIO().KeyCtrl &&
            (ImGui::IsKeyPressed(ImGuiKey_Minus) || ImGui::IsKeyPressed(ImGuiKey_KeypadSubtract));
        if (growText || shrinkText) {
            const float adjustment = growText ? 0.1f : -0.1f;
            state->textScale.store(std::clamp(state->textScale.load() + adjustment, 0.6f, 2.5f));
            saveSettings(*state);
        }
        ImGui::GetIO().FontGlobalScale = state->textScale.load();
        if (!backgroundsLoaded) {
            std::error_code executableError;
            const auto executable = std::filesystem::read_symlink("/proc/self/exe", executableError);
            const auto directory = executable.parent_path() / "assets/backgrounds";
            const char* files[] = {"british-highlands.png", "spanish-world.png",
                                   "chinese-karst.png", "alpine-neutral.png",
                                   "japanese-manga.png", "american-comic.png",
                                   "nigerian-comic.png"};
            if (!executableError)
                for (std::size_t i = 0; i < backgroundTextures.size(); ++i)
                    backgroundTextures[i] = joverlay::loadTexture((directory / files[i]).string());
            backgroundsLoaded = true;
        }
        TranslatedText text; { std::lock_guard lock(state->textMutex); text = state->current; }
        std::vector<VocabularyEntry> visibleVocabulary;
        { std::lock_guard lock(state->vocabularyMutex); visibleVocabulary = state->vocabulary; }
        std::array<LanguageChoice, 3> currentLanguages;
        int currentInputColumn = 0;
        std::array<bool, 3> currentEnabled;
        std::array<int, 3> currentOrder;
        std::array<int, 3> currentBackground;
        std::array<float, 3> currentBackgroundOpacity;
        { std::lock_guard lock(state->languageMutex);
          currentLanguages = state->languages;
          currentInputColumn = state->speechmaticsInputColumn;
          currentEnabled = state->columnEnabled;
          currentOrder = state->columnOrder;
          currentBackground = state->columnBackground;
          currentBackgroundOpacity = state->columnBackgroundOpacity; }
        std::array<std::string, 3> displayedCaptions{text.english, text.spanish, text.chinese};
        const bool showPinyin = state->showPinyin.load();
        if (showPinyin) {
            for (std::size_t column = 0; column < displayedCaptions.size(); ++column) {
                if (currentLanguages[column].code != "zh" || displayedCaptions[column].empty()) continue;
                const std::string pinyin = pinyinForChinese(displayedCaptions[column]);
                if (!pinyin.empty()) displayedCaptions[column] += "\n\n" + pinyin;
            }
        }
        auto drawColumnBackground = [&](int column) {
            const int selection = currentBackground[column];
            if (selection <= 0 || selection > static_cast<int>(backgroundTextures.size())) return;
            const auto& texture = backgroundTextures[selection - 1];
            if (!texture.id) return;
            const float opacity = std::clamp(currentBackgroundOpacity[column], 0.0f, 1.0f);
            if (opacity <= 0.0f) return;
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const ImVec2 minimum = ImGui::GetWindowPos();
            const ImVec2 maximum(minimum.x + ImGui::GetWindowSize().x,
                                 minimum.y + ImGui::GetWindowSize().y);
            const int alpha = static_cast<int>(std::round(opacity * 255.0f));
            draw->AddImage(texture.id, minimum, maximum, ImVec2(0, 0), ImVec2(1, 1),
                           IM_COL32(255, 255, 255, alpha));
            draw->AddRectFilled(minimum, maximum,
                                IM_COL32(0, 0, 0, static_cast<int>(std::round(opacity * 105.0f))));
        };
        if (wordsOnly) {
            const auto vocabularyMatches = matchingVocabulary(text, visibleVocabulary);
            const char* captions[] = {displayedCaptions[0].c_str(), displayedCaptions[1].c_str(),
                                      displayedCaptions[2].c_str()};
            const ImU32 colors[] = {IM_COL32(255, 225, 0, 255), IM_COL32(255, 255, 255, 255),
                                    IM_COL32(190, 100, 255, 255)};
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(static_cast<float>(width), static_cast<float>(height)),
                                     ImGuiCond_Always);
            ImGui::SetNextWindowBgAlpha(0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 12.0f));
            ImGui::Begin("Overlay captions", nullptr, ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoBackground |
                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
            const int overlayColumns = static_cast<int>(std::count(currentEnabled.begin(), currentEnabled.end(), true));
            if (overlayColumns > 0 && ImGui::BeginTable("Overlay caption columns", overlayColumns,
                    ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_BordersInnerV,
                    ImGui::GetContentRegionAvail())) {
                ImGui::TableNextRow();
                int visualColumn = 0;
                for (const int column : currentOrder) {
                    if (!currentEnabled[column]) continue;
                    ImGui::TableSetColumnIndex(visualColumn++);
                    ImGui::PushID(column);
                    const bool blackBackground = state->overlayBlackBackground.load();
                    if (blackBackground)
                        ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 225));
                    ImGui::BeginChild("##OverlayCaptionScroll", ImVec2(0, 0), blackBackground,
                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                        ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoNavFocus);
                    if (blackBackground) ImGui::PopStyleColor();
                    drawColumnBackground(column);
                    ImGui::SetWindowFontScale(subtitleFontPixels / ImGui::GetFontSize());
                    std::vector<std::string> highlightedTerms;
                    for (const std::size_t match : vocabularyMatches) {
                        highlightedTerms.push_back(vocabularyTerm(
                            visibleVocabulary[match], currentLanguages[column].code));
                        if (showPinyin && currentLanguages[column].code == "zh")
                            highlightedTerms.push_back(
                                pinyinForChinese(visibleVocabulary[match].chinese));
                    }
                    drawHighlightedCaption(captions[column], highlightedTerms, colors[column],
                        overlayCaptionScroll[column].scrollPosition,
                        state->keepWordsTogether.load(), state->justifyPastText.load(),
                        state->captionInset.load(),
                        &overlayCaptionLayout[column]);
                    updatePredictiveCaptionScroll(overlayCaptionScroll[column]);
                    ImGui::EndChild();
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::End();
            ImGui::PopStyleVar();
            auto* draw = ImGui::GetForegroundDrawList();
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
            ImGui::SetNextWindowBgAlpha(1.0f);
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
            ImGui::TableSetupColumn("Captions", ImGuiTableColumnFlags_WidthStretch, 1.85f);
            ImGui::TableSetupColumn("Controls", ImGuiTableColumnFlags_WidthStretch, 0.85f);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(1);
            ImGui::BeginChild("Control column", ImVec2(0, 0), false);
            if (ImGui::BeginTabBar("Control tabs")) {
                if (ImGui::BeginTabItem("Settings")) {
                    if (ImGui::CollapsingHeader("Live input", ImGuiTreeNodeFlags_DefaultOpen)) {
                        ImGui::ProgressBar(std::min(1.0f, state->peak.load() * 4.0f), ImVec2(-1, 0));
                        const auto spectrum = spectrumForDisplay(*state, options.sampleRate);
                        ImGui::PlotHistogram("##LiveSpectrum", spectrum.data(), static_cast<int>(spectrum.size()),
                            0, "50 Hz — Nyquist", 0.0f, 1.0f, ImVec2(-1, 110));
                        ImGui::Text("Dropped: %llu  Contention: %llu",
                            state->overflows.load(), state->captureDrops.load());
                    }
                    auto backend = state->transcriptionBackend.load();
                    if (ImGui::CollapsingHeader("Connection", ImGuiTreeNodeFlags_DefaultOpen)) {
                        ImGui::TextColored(backend == TranscriptionBackend::LocalLargeV3
                            ? ImVec4(0.35f, 1.0f, 0.45f, 1.0f) : ImVec4(0.35f, 0.75f, 1.0f, 1.0f),
                            "ACTIVE: %s", backendInfo(backend).label);
                        if (ImGui::BeginCombo("Translation backend", backendInfo(backend).label)) {
                            for (std::size_t i = 0; i < std::size(backends); ++i) {
                                const auto choice = static_cast<TranscriptionBackend>(i);
                                if (!ImGui::Selectable(backends[i].label, backend == choice) || backend == choice)
                                    continue;
                                state->openaiConnectionRequested.store(false);
                                state->transcriptionBackend.store(choice);
                                backend = choice;
                                { std::lock_guard lock(state->audioMutex); state->audio.clear(); }
                                saveSettings(*state);
                            }
                            ImGui::EndCombo();
                        }
                        const bool speechmatics = usesSpeechmatics(backend);
                        if (backend != TranscriptionBackend::LocalLargeV3) {
                            ImGui::TextDisabled("Est. $%.2f per translated audio hour / column",
                                ratePerMinute(backend, true) * 60.0);
                            const auto slot = keySlot(backend);
                            auto& keyInput = apiKeyInputs[slot];
                            ImGui::InputText(speechmatics ? "Speechmatics API key" : "OpenAI API key",
                                             keyInput.data(), keyInput.size(), ImGuiInputTextFlags_Password);
                            if (ImGui::Button("Save key") && keyInput[0]) {
                                const std::string key = keyInput.data();
                                const bool saved = saveApiKey(slot, key);
                                std::lock_guard lock(state->backendMutex);
                                if (saved) state->apiKeys[slot] = key;
                                else state->lastBackendError = "Could not save the provider key";
                            }
                            ImGui::SameLine();
                            const bool requested = state->openaiConnectionRequested.load();
                            if (ImGui::Button(requested ? "Disconnect" : "Connect")) {
                                state->openaiConnectionRequested.store(!requested);
                                if (requested) state->backendConnected.store(false);
                                saveSettings(*state);
                            }
                            ImGui::SameLine();
                            if (ImGui::Button("Clear key")) {
                                keyInput.fill('\0');
                                state->openaiConnectionRequested.store(false);
                                state->backendConnected.store(false);
                                { std::lock_guard lock(state->backendMutex); state->apiKeys[slot].clear(); }
                                removeSavedApiKey(slot);
                                unsetenv(keyVariables[slot]);
                                saveSettings(*state);
                            }
                            if (speechmatics) {
                                ImGui::TextWrapped("Spoken language: %s", currentLanguages[currentInputColumn].name.c_str());
                                ImGui::TextWrapped("Use the radio button beside a caption language to select the input.");
                            }
                        }
                        {
                            std::lock_guard lock(state->backendMutex);
                            if (backend != TranscriptionBackend::LocalLargeV3) {
                                const bool connected = state->backendConnected.load();
                                ImGui::TextColored(connected ? ImVec4(0.25f, 1.0f, 0.35f, 1.0f)
                                    : ImVec4(1.0f, 0.3f, 0.25f, 1.0f), "● WEBSOCKET %s",
                                    connected ? "CONNECTED" : "NOT CONNECTED");
                            }
                            ImGui::TextWrapped("%s", state->backendStatus.c_str());
                        }
                        if (backend != TranscriptionBackend::LocalLargeV3) {
                            bool sourceTranscription = state->sourceTranscription.load();
                            if (!speechmatics && ImGui::Checkbox("Source transcription", &sourceTranscription)) {
                                state->sourceTranscription.store(sourceTranscription);
                                saveSettings(*state);
                            }
                            const bool speaking = state->voiceActive.load();
                            const bool releasing = state->voiceReleasing.load();
                            ImGui::TextColored(releasing ? ImVec4(1.0f, 0.75f, 0.2f, 1.0f) :
                                speaking ? ImVec4(0.25f, 1.0f, 0.35f, 1.0f) :
                                ImVec4(0.7f, 0.7f, 0.7f, 1.0f), "Voice gate: %s",
                                state->voiceCalibrating.load() ? "CALIBRATING" :
                                releasing ? "WAITING FOR SILENCE" : speaking ? "ACTIVE" : "SILENT");
                            const auto dbfs = [](float value) {
                                return 20.0f * std::log10(std::max(value, 0.000001f));
                            };
                            ImGui::Text("Noise floor %.1f dBFS  ·  gate %.1f dBFS  ·  input %.1f dBFS",
                                dbfs(state->voiceNoiseFloor.load()), dbfs(state->voiceThreshold.load()),
                                dbfs(state->voiceRms.load()));
                            const bool sending = state->transportSending.load();
                            const bool flushing = state->audioFlushing.load();
                            ImGui::TextColored(sending ? ImVec4(0.25f, 1.0f, 0.35f, 1.0f)
                                : ImVec4(1.0f, 0.75f, 0.2f, 1.0f), "● API AUDIO: %s",
                                !sending ? "NOT SENDING" :
                                flushing ? "FLUSHING FINAL WORDS" : "SENDING SPEECH");
                            const double sentSeconds = static_cast<double>(state->sentSamples.load()) /
                                std::max(1u, options.sampleRate);
                            const int activeSessions = static_cast<int>(
                                std::count(currentEnabled.begin(), currentEnabled.end(), true));
                            ImGui::Text("Audio submitted: %.1f sec · %d target languages",
                                        sentSeconds, activeSessions);
                        }
                        if (backend != TranscriptionBackend::LocalLargeV3) {
                            if (ImGui::Button("Create API key"))
                                openExternalUrl(speechmatics ? "https://portal.speechmatics.com/"
                                                             : "https://platform.openai.com/api-keys");
                            ImGui::SameLine();
                            if (ImGui::Button("Manage billing"))
                                openExternalUrl(speechmatics ? "https://portal.speechmatics.com/"
                                    : "https://platform.openai.com/settings/organization/billing/overview");
                        }
                    }
                    if (ImGui::CollapsingHeader("Caption display", ImGuiTreeNodeFlags_DefaultOpen)) {
                        int wordCount = state->visibleWords.load();
                        if (ImGui::SliderInt("Visible words", &wordCount, 4, 100, "%d words"))
                            state->visibleWords.store(wordCount);
                        float processingSeconds = state->processingSeconds.load();
                        if (ImGui::SliderFloat("Local processing window", &processingSeconds, 0.6f, 3.0f, "%.2f sec"))
                            state->processingSeconds.store(processingSeconds);
                        int captionInset = static_cast<int>(std::round(state->captionInset.load()));
                        if (ImGui::SliderInt("Text border inset", &captionInset, 0, 80, "%d px",
                                             ImGuiSliderFlags_AlwaysClamp))
                            state->captionInset.store(static_cast<float>(captionInset));
                        if (ImGui::IsItemDeactivatedAfterEdit()) saveSettings(*state);
                        bool blackBackground = state->overlayBlackBackground.load();
                        if (ImGui::Checkbox("Black panels behind overlay text", &blackBackground)) {
                            state->overlayBlackBackground.store(blackBackground);
                            saveSettings(*state);
                        }
                        bool keepWords = state->keepWordsTogether.load();
                        if (ImGui::Checkbox("Keep words together at line ends", &keepWords)) {
                            state->keepWordsTogether.store(keepWords);
                            saveSettings(*state);
                        }
                        bool justifyPast = state->justifyPastText.load();
                        if (ImGui::Checkbox("Smoothly justify completed lines", &justifyPast)) {
                            state->justifyPastText.store(justifyPast);
                            saveSettings(*state);
                        }
                        bool pinyin = state->showPinyin.load();
                        if (ImGui::Checkbox("Show Pinyin below Chinese", &pinyin)) {
                            state->showPinyin.store(pinyin);
                            saveSettings(*state);
                        }
                        if (ImGui::Button("Enter overlay (F11)")) {
                            wordsOnly = true;
                            joverlay::setWordsOnlyWindowMode(true);
                        }
                    }
                    if (ImGui::CollapsingHeader("Audio devices")) {
                        const std::pair<const char*, RtAudio::Api> apis[] = {
                            {"System default", RtAudio::UNSPECIFIED}, {"PulseAudio", RtAudio::LINUX_PULSE},
                            {"ALSA", RtAudio::LINUX_ALSA}, {"JACK", RtAudio::UNIX_JACK}};
                        const char* apiLabel = "System default";
                        for (const auto& entry : apis) if (entry.second == selectedApi) apiLabel = entry.first;
                        if (ImGui::BeginCombo("Audio backend", apiLabel)) {
                            for (const auto& entry : apis) if (ImGui::Selectable(entry.first, entry.second == selectedApi)) {
                                selectedApi = entry.second;
                                try { devices = enumerateDevices(effectiveApi(selectedApi)); }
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
                        bool monitor = state->monitor.load();
                        if (ImGui::Checkbox("Monitor input", &monitor)) state->monitor.store(monitor);
                        ImGui::TextWrapped("%s", audioStatus.c_str());
                    }
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Sessions")) {
                    const auto sessionBackend = state->transcriptionBackend.load();
                    const auto& spokenLanguage = currentLanguages[currentInputColumn].code;
                    double connectedRate = 0.0;
                    std::array<unsigned long long, 3> queuedFrames, replayedFrames, droppedFrames;
                    std::array<std::string, 3> sessionStates;
                    std::array<bool, 3> sessionFallback;
                    std::array<LanguageChoice, 3> sessionLanguages;
                    {
                        std::lock_guard lock(state->sessionMutex);
                        sessionStates = state->sessionStates;
                        sessionFallback = state->sessionSourceFallback;
                        queuedFrames = state->sessionQueuedFrames;
                        replayedFrames = state->sessionReplayedFrames;
                        droppedFrames = state->sessionDroppedFrames;
                    }
                    {
                        std::lock_guard lock(state->languageMutex);
                        sessionLanguages = state->languages;
                    }
                    const int connectedSessions = static_cast<int>(std::count(
                        sessionStates.begin(), sessionStates.end(), "connected"));
                    const bool releasing = state->voiceReleasing.load();
                    const bool active = state->voiceActive.load();
                    const char* speechState = releasing ? "WAITING FOR SILENCE" :
                        active ? "ACTIVE" : "SILENT";
                    const ImVec4 speechColor = releasing ? ImVec4(1.0f, 0.75f, 0.2f, 1.0f) :
                        active ? ImVec4(0.25f, 1.0f, 0.35f, 1.0f) :
                        ImVec4(0.7f, 0.7f, 0.7f, 1.0f);
                    const bool microphoneRunning = state->microphoneRunning.load();
                    const bool charging = state->transportSending.load();
                    ImGui::Text("Open WebSockets: %d", connectedSessions);
                    ImGui::TextColored(microphoneRunning ? ImVec4(0.25f, 1.0f, 0.35f, 1.0f) :
                        ImVec4(1.0f, 0.3f, 0.25f, 1.0f), "Microphone: %s",
                        microphoneRunning ? "CAPTURING" : "STOPPED");
                    ImGui::TextColored(speechColor, "Speaking state: %s", speechState);
                    const char* chargeReason = charging ? "AUDIO IS BEING SENT" :
                        !microphoneRunning ? "MICROPHONE STOPPED" :
                        connectedSessions == 0 ? "NO CONNECTED SESSIONS" : "SILENCE WITHHELD";
                    ImGui::TextColored(charging ? ImVec4(1.0f, 0.75f, 0.2f, 1.0f) :
                        ImVec4(0.25f, 1.0f, 0.35f, 1.0f), "%s — %s",
                        charging ? "CHARGING" : "NOT CHARGING", chargeReason);
                    if (state->voiceCalibrating.load())
                        ImGui::TextDisabled("Voice gate is calibrating its noise floor.");
                    ImGui::Separator();
                    if (ImGui::BeginTable("Realtime sessions", 3,
                        ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                        ImGui::TableSetupColumn("Language");
                        ImGui::TableSetupColumn("WebSocket");
                        ImGui::TableSetupColumn("Speaking $/min");
                        ImGui::TableHeadersRow();
                        for (std::size_t index = 0; index < sessionStates.size(); ++index) {
                            ImGui::TableNextRow();
                            ImGui::TableSetColumnIndex(0);
                            ImGui::TextUnformatted(sessionLanguages[index].name.c_str());
                            ImGui::TableSetColumnIndex(1);
                            const bool connected = sessionStates[index] == "connected";
                            ImGui::TextColored(connected ? ImVec4(0.25f, 1.0f, 0.35f, 1.0f) :
                                ImVec4(0.8f, 0.8f, 0.8f, 1.0f), "%s%s", sessionStates[index].c_str(),
                                sessionFallback[index] ? " · source fallback" : "");
                            if (queuedFrames[index] || replayedFrames[index] || droppedFrames[index])
                                ImGui::TextDisabled("%.1fs queued · %.1fs replayed · %.1fs lost",
                                    queuedFrames[index] / 5.0, replayedFrames[index] / 5.0,
                                    droppedFrames[index] / 5.0);
                            ImGui::TableSetColumnIndex(2);
                            const double rate = connected ? ratePerMinute(sessionBackend,
                                sessionLanguages[index].code != spokenLanguage) : 0.0;
                            connectedRate += rate;
                            ImGui::Text("$%.4f", rate);
                        }
                        ImGui::EndTable();
                    }
                    ImGui::Spacing();
                    ImGui::Text("Estimated total while speaking: $%.3f/min",
                                connectedRate);
                    ImGui::Text("Estimated current audio rate: $%.3f/min",
                                charging ? connectedRate : 0.0);
                    ImGui::TextWrapped("Estimates use audio sent to each socket, including replay and the final-word tail.");
                    if (sessionBackend != TranscriptionBackend::LocalLargeV3 && ImGui::Button("Provider pricing"))
                        openExternalUrl(usesSpeechmatics(sessionBackend) ? "https://www.speechmatics.com/pricing"
                            : "https://developers.openai.com/api/docs/models/gpt-realtime-translate");
                    ImGui::Separator();
                    double estimatedCharge = 0.0;
                    {
                        std::lock_guard lock(state->chargeMutex);
                        estimatedCharge = state->estimatedChargeDollars;
                    }
                    ImGui::Text("ESTIMATED SESSION CHARGE: $%.6f", estimatedCharge);
                    ImGui::SameLine();
                    if (ImGui::Button("Reset charge counter")) {
                        std::lock_guard lock(state->chargeMutex);
                        state->estimatedChargeDollars = 0.0;
                    }
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Vocabulary")) {
                    ImGui::TextWrapped("Edit any language directly. Auto-fill uses the first non-empty box and only fills missing translations.");
                    const bool busy = state->vocabularyBusy.load();
                    if (busy) ImGui::BeginDisabled();
                    if (ImGui::Button("Add vocabulary row")) {
                        {
                            std::lock_guard lock(state->vocabularyMutex);
                            state->vocabulary.push_back({});
                            state->vocabularyStatus = "Blank vocabulary row added.";
                            state->vocabularyRevision.fetch_add(1);
                        }
                        saveSettings(*state);
                    }
                    if (busy) ImGui::EndDisabled();
                    std::vector<VocabularyEntry> vocabulary;
                    std::string vocabularyStatus;
                    { std::lock_guard lock(state->vocabularyMutex);
                      vocabulary = state->vocabulary; vocabularyStatus = state->vocabularyStatus; }
                    const auto revision = state->vocabularyRevision.load();
                    if (vocabularyEditRevision != revision || vocabularyEdits.size() != vocabulary.size()) {
                        vocabularyEdits.clear();
                        vocabularyEdits.reserve(vocabulary.size());
                        for (const auto& entry : vocabulary) vocabularyEdits.push_back(editVocabulary(entry));
                        vocabularyEditRevision = revision;
                    }
                    ImGui::TextDisabled("%s", vocabularyStatus.c_str());
                    int removeIndex = -1;
                    int fillIndex = -1;
                    bool vocabularyEditFinished = false;
                    for (std::size_t index = 0; index < vocabulary.size(); ++index) {
                        ImGui::PushID(static_cast<int>(index));
                        ImGui::Separator();
                        ImGui::SetNextItemWidth(-1.0f);
                        bool rowChanged = ImGui::InputTextWithHint("##English", "English",
                            vocabularyEdits[index].english.data(), vocabularyEdits[index].english.size());
                        vocabularyEditFinished |= ImGui::IsItemDeactivatedAfterEdit();
                        ImGui::SetNextItemWidth(-1.0f);
                        rowChanged |= ImGui::InputTextWithHint("##Spanish", "Spanish",
                            vocabularyEdits[index].spanish.data(), vocabularyEdits[index].spanish.size());
                        vocabularyEditFinished |= ImGui::IsItemDeactivatedAfterEdit();
                        ImGui::SetNextItemWidth(-1.0f);
                        rowChanged |= ImGui::InputTextWithHint("##Chinese", "Chinese",
                            vocabularyEdits[index].chinese.data(), vocabularyEdits[index].chinese.size());
                        vocabularyEditFinished |= ImGui::IsItemDeactivatedAfterEdit();
                        if (rowChanged) {
                            std::lock_guard lock(state->vocabularyMutex);
                            if (index < state->vocabulary.size()) {
                                state->vocabulary[index] = vocabularyEntry(vocabularyEdits[index]);
                                state->vocabularyStatus = "Vocabulary updated; visible captions refreshed.";
                            }
                        }
                        if (busy) ImGui::BeginDisabled();
                        if (ImGui::SmallButton(busy ? "Translating…" : "Auto-fill missing"))
                            fillIndex = static_cast<int>(index);
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Remove")) removeIndex = static_cast<int>(index);
                        if (busy) ImGui::EndDisabled();
                        ImGui::PopID();
                    }
                    if (vocabularyEditFinished) saveSettings(*state);
                    if (fillIndex >= 0) {
                        const int index = fillIndex;
                        {
                            std::lock_guard lock(state->vocabularyMutex);
                            if (index < static_cast<int>(state->vocabulary.size())) {
                                state->vocabulary[index] = vocabularyEntry(vocabularyEdits[index]);
                                state->vocabularyStatus = "Translating missing vocabulary…";
                                state->vocabularyRevision.fetch_add(1);
                            }
                        }
                        saveSettings(*state);
                        if (!state->vocabularyBusy.exchange(true)) {
                            std::thread([state, index] {
                                autoFillVocabulary(state, static_cast<std::size_t>(index));
                                state->vocabularyBusy.store(false);
                            }).detach();
                        }
                    }
                    if (removeIndex >= 0) {
                        { std::lock_guard lock(state->vocabularyMutex);
                          state->vocabulary.erase(state->vocabulary.begin() + removeIndex);
                          state->vocabularyRevision.fetch_add(1);
                          state->vocabularyStatus = "Vocabulary row removed."; }
                        saveSettings(*state);
                    }
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Background")) {
                    ImGui::TextWrapped("Choose an optional vertical background for each language column.");
                    static constexpr const char* names[] = {
                        "None", "British Highlands", "Spanish-speaking Landscapes",
                        "Chinese Karst Mountains", "Neutral Alpine Mountains",
                        "Japanese Manga Culture", "American Retro Comic",
                        "Nigerian Lagos Comic"};
                    for (const int column : currentOrder) {
                        ImGui::PushID(100 + column);
                        ImGui::SeparatorText(currentLanguages[column].name.c_str());
                        int selection = currentBackground[column];
                        if (ImGui::BeginCombo("Artwork", names[selection])) {
                            for (int choice = 0; choice < 8; ++choice) {
                                if (ImGui::Selectable(names[choice], selection == choice)) {
                                    { std::lock_guard lock(state->languageMutex);
                                      state->columnBackground[column] = choice; }
                                    currentBackground[column] = choice;
                                    saveSettings(*state);
                                }
                            }
                            ImGui::EndCombo();
                        }
                        if (selection > 0 && backgroundTextures[selection - 1].id)
                            ImGui::Image(backgroundTextures[selection - 1].id, ImVec2(108, 192),
                                ImVec2(0, 0), ImVec2(1, 1),
                                ImVec4(1, 1, 1, currentBackgroundOpacity[column]), ImVec4(0, 0, 0, 0));
                        int opacityPercent = static_cast<int>(std::round(
                            currentBackgroundOpacity[column] * 100.0f));
                        if (selection == 0) ImGui::BeginDisabled();
                        if (ImGui::SliderInt("Opacity", &opacityPercent, 0, 100, "%d%%",
                                             ImGuiSliderFlags_AlwaysClamp)) {
                            const float opacity = std::clamp(opacityPercent / 100.0f, 0.0f, 1.0f);
                            { std::lock_guard lock(state->languageMutex);
                              state->columnBackgroundOpacity[column] = opacity; }
                            currentBackgroundOpacity[column] = opacity;
                        }
                        if (ImGui::IsItemDeactivatedAfterEdit()) saveSettings(*state);
                        if (selection == 0) ImGui::EndDisabled();
                        ImGui::PopID();
                    }
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
            ImGui::EndChild();
            ImGui::TableSetColumnIndex(0);
            ImGui::BeginChild("Caption workspace", ImVec2(0, 0), false);
            ImGui::SeparatorText("Live transcription and translation");
            ImGui::TextDisabled("Click any caption word to add and translate it in Vocabulary.");
            const auto vocabularyMatches = matchingVocabulary(text, visibleVocabulary);
            const char* captions[] = {displayedCaptions[0].c_str(), displayedCaptions[1].c_str(),
                                      displayedCaptions[2].c_str()};
            const ImVec4 colors[] = {ImVec4(1.0f, 0.88f, 0.0f, 1.0f),
                                     ImVec4(1.0f, 1.0f, 1.0f, 1.0f),
                                     ImVec4(0.75f, 0.4f, 1.0f, 1.0f)};
            auto selectedLanguages = currentLanguages;
            const bool chooseInput = usesSpeechmatics(state->transcriptionBackend.load());
            const int openColumns = static_cast<int>(std::count(currentEnabled.begin(), currentEnabled.end(), true));
            if (openColumns < 3 && ImGui::Button("+ Add language column"))
                ImGui::OpenPopup("Add language column");
            if (ImGui::BeginPopup("Add language column")) {
                for (const int slot : currentOrder) {
                    if (currentEnabled[slot]) continue;
                    if (ImGui::Selectable(currentLanguages[slot].name.c_str())) {
                        { std::lock_guard lock(state->languageMutex); state->columnEnabled[slot] = true; }
                        saveSettings(*state);
                    }
                }
                ImGui::EndPopup();
            }
            if (openColumns > 0 && ImGui::BeginTable("Caption languages", openColumns,
                    ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchSame,
                    ImGui::GetContentRegionAvail())) {
                ImGui::TableNextRow();
                int visualColumn = 0;
                for (const int column : currentOrder) {
                    if (!currentEnabled[column]) continue;
                    ImGui::TableSetColumnIndex(visualColumn++);
                    ImGui::PushID(column);
                    if (chooseInput) {
                        if (ImGui::RadioButton("##SpokenLanguage", currentInputColumn == column) &&
                            currentInputColumn != column) {
                            { std::lock_guard lock(state->languageMutex); state->speechmaticsInputColumn = column; }
                            currentInputColumn = column;
                            saveSettings(*state);
                        }
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("Use %s as the spoken language", selectedLanguages[column].name.c_str());
                        ImGui::SameLine();
                    }
                    const float closeWidth = ImGui::GetFrameHeight();
                    if (ImGui::Button((selectedLanguages[column].name + "  ▾").c_str(),
                                      ImVec2(-closeWidth - ImGui::GetStyle().ItemSpacing.x, 0.0f))) {
                        std::fill(languageSearch[column].begin(), languageSearch[column].end(), '\0');
                        ImGui::OpenPopup("Choose language");
                    }
                    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                        ImGui::SetDragDropPayload("JTRANSLATE_COLUMN", &column, sizeof(column));
                        ImGui::TextUnformatted(selectedLanguages[column].name.c_str());
                        ImGui::EndDragDropSource();
                    }
                    if (ImGui::BeginDragDropTarget()) {
                        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("JTRANSLATE_COLUMN")) {
                            const int dragged = *static_cast<const int*>(payload->Data);
                            if (dragged != column) {
                                auto reordered = currentOrder;
                                const auto from = std::find(reordered.begin(), reordered.end(), dragged);
                                const auto to = std::find(reordered.begin(), reordered.end(), column);
                                if (from < to) std::rotate(from, from + 1, to + 1);
                                else std::rotate(to, from, from + 1);
                                { std::lock_guard lock(state->languageMutex); state->columnOrder = reordered; }
                                saveSettings(*state);
                            }
                        }
                        ImGui::EndDragDropTarget();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("×", ImVec2(closeWidth, 0.0f))) {
                        { std::lock_guard lock(state->languageMutex); state->columnEnabled[column] = false; }
                        currentEnabled[column] = false;
                        saveSettings(*state);
                    }
                    if (ImGui::BeginPopup("Choose language")) {
                        ImGui::SetNextItemWidth(420.0f);
                        ImGui::InputTextWithHint("##LanguageSearch", "Search languages…",
                            languageSearch[column].data(), languageSearch[column].size());
                        const std::string search = foldedText(languageSearch[column].data());
                        if (ImGui::BeginTable("Language choices", 4,
                                ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_BordersInnerV)) {
                            for (const auto& language : availableLanguages()) {
                                if (!search.empty() && foldedText(language.name).find(search) == std::string::npos &&
                                    foldedText(language.code).find(search) == std::string::npos) continue;
                                ImGui::TableNextColumn();
                                if (ImGui::Selectable(language.name.c_str(),
                                                      selectedLanguages[column].code == language.code)) {
                                    { std::lock_guard lock(state->languageMutex);
                                      state->languages[column] = language; }
                                    selectedLanguages[column] = language;
                                    saveSettings(*state);
                                    ImGui::CloseCurrentPopup();
                                }
                            }
                            ImGui::EndTable();
                        }
                        ImGui::EndPopup();
                    }
                    ImGui::BeginChild("##CaptionScroll", ImVec2(0, 0), false,
                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                        ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoNavFocus);
                    drawColumnBackground(column);
                    ImGui::SetWindowFontScale(1.25f);
                    std::vector<std::string> highlightedTerms;
                    for (const std::size_t match : vocabularyMatches) {
                        const auto& entry = visibleVocabulary[match];
                        highlightedTerms.push_back(
                            vocabularyTerm(entry, selectedLanguages[column].code));
                        if (showPinyin && selectedLanguages[column].code == "zh")
                            highlightedTerms.push_back(pinyinForChinese(entry.chinese));
                    }
                    drawHighlightedCaption(captions[column], highlightedTerms,
                        ImGui::ColorConvertFloat4ToU32(colors[column]),
                        captionScroll[column].scrollPosition,
                        state->keepWordsTogether.load(), state->justifyPastText.load(),
                        state->captionInset.load(),
                        &captionLayout[column],
                        [state, code = selectedLanguages[column].code](const std::string& word,
                                                                      bool highlighted) {
                            if (highlighted) removeCaptionVocabulary(state, word, code);
                            else addCaptionVocabulary(state, word, code);
                        });
                    updatePredictiveCaptionScroll(captionScroll[column]);
                    ImGui::EndChild();
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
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
    saveSettings(*state);
    return result;
}
