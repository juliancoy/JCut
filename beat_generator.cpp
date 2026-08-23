#include "beat_generator.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace {

constexpr int kSampleRate = 48000;
constexpr double kPi = 3.14159265358979323846;

void setError(QString* out, const QString& message)
{
    if (out) *out = message;
}

void addTone(std::vector<float>& audio,
             int start,
             double frequency,
             double seconds,
             double gain,
             double decay,
             double pitchDrop = 0.0)
{
    const int count = std::min<int>(static_cast<int>(seconds * kSampleRate),
                                    static_cast<int>(audio.size()) - start);
    double phase = 0.0;
    for (int i = 0; i < count; ++i) {
        const double t = static_cast<double>(i) / kSampleRate;
        const double hz = frequency * (1.0 + pitchDrop * std::exp(-35.0 * t));
        phase += 2.0 * kPi * hz / kSampleRate;
        audio[start + i] += static_cast<float>(gain * std::sin(phase) * std::exp(-decay * t));
    }
}

void addNoise(std::vector<float>& audio,
              int start,
              double seconds,
              double gain,
              double decay,
              std::uint32_t seed,
              int bursts = 1)
{
    const int count = std::min<int>(static_cast<int>(seconds * kSampleRate),
                                    static_cast<int>(audio.size()) - start);
    float previous = 0.0f;
    for (int i = 0; i < count; ++i) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        const float white = static_cast<float>((seed & 0xffffu) / 32767.5 - 1.0);
        const float high = white - previous * 0.82f;
        previous = white;
        const double t = static_cast<double>(i) / kSampleRate;
        double burstEnvelope = 1.0;
        if (bursts > 1) {
            const double period = seconds / bursts;
            const double local = std::fmod(t, period);
            burstEnvelope = std::exp(-70.0 * local);
        }
        audio[start + i] += static_cast<float>(gain * high * std::exp(-decay * t) * burstEnvelope);
    }
}

void addReverseNoise(std::vector<float>& audio,
                     int start,
                     double seconds,
                     double gain,
                     std::uint32_t seed)
{
    const int count = std::min<int>(static_cast<int>(seconds * kSampleRate),
                                    static_cast<int>(audio.size()) - start);
    float previous = 0.0f;
    for (int i = 0; i < count; ++i) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        const float white = static_cast<float>((seed & 0xffffu) / 32767.5 - 1.0);
        const float high = white - previous * 0.74f;
        previous = white;
        const double t = static_cast<double>(i) / kSampleRate;
        const double ramp = std::clamp(t / std::max(0.001, seconds), 0.0, 1.0);
        audio[start + i] += static_cast<float>(gain * high * ramp * ramp);
    }
}

void addSineSweep(std::vector<float>& audio,
                  int start,
                  double startHz,
                  double endHz,
                  double seconds,
                  double gain,
                  double decay)
{
    const int count = std::min<int>(static_cast<int>(seconds * kSampleRate),
                                    static_cast<int>(audio.size()) - start);
    double phase = 0.0;
    for (int i = 0; i < count; ++i) {
        const double t = static_cast<double>(i) / kSampleRate;
        const double u = std::clamp(t / std::max(0.001, seconds), 0.0, 1.0);
        const double hz = startHz + (endHz - startHz) * u * u;
        phase += 2.0 * kPi * hz / kSampleRate;
        audio[start + i] += static_cast<float>(
            gain * std::sin(phase) * std::exp(-decay * t));
    }
}

void synthesizeHit(std::vector<float>& audio,
                   int start,
                   const QString& instrument,
                   double velocity,
                   std::uint32_t seed)
{
    const double gain = std::clamp(velocity, 0.0, 1.5);
    if (instrument == QStringLiteral("kick")) {
        addTone(audio, start, 52.0, 0.34, 0.92 * gain, 12.0, 1.8);
    } else if (instrument == QStringLiteral("snare")) {
        addNoise(audio, start, 0.22, 0.42 * gain, 18.0, seed);
        addTone(audio, start, 185.0, 0.13, 0.25 * gain, 22.0);
    } else if (instrument == QStringLiteral("clap")) {
        addNoise(audio, start, 0.19, 0.30 * gain, 14.0, seed, 3);
    } else if (instrument == QStringLiteral("hat_open")) {
        addNoise(audio, start, 0.34, 0.18 * gain, 9.0, seed);
    } else if (instrument == QStringLiteral("hat") || instrument == QStringLiteral("shaker")) {
        addNoise(audio, start, instrument == QStringLiteral("shaker") ? 0.10 : 0.07,
                 instrument == QStringLiteral("shaker") ? 0.12 * gain : 0.16 * gain,
                 34.0, seed);
    } else if (instrument == QStringLiteral("surdo") || instrument == QStringLiteral("tom_low")) {
        addTone(audio, start, instrument == QStringLiteral("surdo") ? 74.0 : 105.0,
                0.30, 0.55 * gain, 10.0, 0.35);
    } else if (instrument == QStringLiteral("tom_high") || instrument == QStringLiteral("conga")) {
        addTone(audio, start, instrument == QStringLiteral("conga") ? 205.0 : 165.0,
                0.18, 0.42 * gain, 18.0, 0.15);
    } else if (instrument == QStringLiteral("cowbell")) {
        addTone(audio, start, 540.0, 0.16, 0.22 * gain, 18.0);
        addTone(audio, start, 845.0, 0.12, 0.16 * gain, 24.0);
    } else if (instrument == QStringLiteral("agogo")) {
        addTone(audio, start, 920.0, 0.20, 0.28 * gain, 15.0);
    } else if (instrument == QStringLiteral("triangle")) {
        addTone(audio, start, 3200.0, 0.22, 0.16 * gain, 11.0);
        addTone(audio, start, 6400.0, 0.10, 0.06 * gain, 18.0);
    } else if (instrument == QStringLiteral("bass_808")) {
        addTone(audio, start, 41.2, 0.62, 0.82 * gain, 4.5, 1.15);
        addNoise(audio, start, 0.018, 0.08 * gain, 95.0, seed);
    } else if (instrument == QStringLiteral("reverse_cymbal")) {
        addReverseNoise(audio, start, 0.72, 0.18 * gain, seed);
    } else if (instrument == QStringLiteral("riser")) {
        addReverseNoise(audio, start, 0.95, 0.07 * gain, seed);
        addSineSweep(audio, start, 420.0, 2100.0, 0.95, 0.07 * gain, 0.7);
    } else if (instrument == QStringLiteral("downlifter")) {
        addSineSweep(audio, start, 1800.0, 85.0, 0.70, 0.12 * gain, 1.7);
        addNoise(audio, start, 0.38, 0.08 * gain, 8.0, seed);
    } else if (instrument == QStringLiteral("impact")) {
        addTone(audio, start, 38.0, 0.55, 0.74 * gain, 8.0, 1.5);
        addNoise(audio, start, 0.20, 0.20 * gain, 20.0, seed);
    } else if (instrument == QStringLiteral("orchestra_hit")) {
        addTone(audio, start, 130.8, 0.38, 0.30 * gain, 9.0);
        addTone(audio, start, 196.0, 0.32, 0.22 * gain, 9.5);
        addTone(audio, start, 261.6, 0.28, 0.18 * gain, 11.0);
        addNoise(audio, start, 0.06, 0.08 * gain, 40.0, seed);
    } else if (instrument == QStringLiteral("vocal_katz")) {
        addTone(audio, start, 330.0, 0.18, 0.18 * gain, 12.0, 0.12);
        addTone(audio, start, 660.0, 0.14, 0.14 * gain, 13.0);
        addTone(audio, start, 1180.0, 0.10, 0.08 * gain, 16.0);
    } else if (instrument == QStringLiteral("synth_pluck")) {
        addTone(audio, start, 440.0, 0.18, 0.16 * gain, 16.0);
        addTone(audio, start, 880.0, 0.12, 0.08 * gain, 20.0);
    } else if (instrument == QStringLiteral("zap")) {
        addSineSweep(audio, start, 1800.0, 280.0, 0.12, 0.20 * gain, 14.0);
    } else {
        addTone(audio, start, instrument == QStringLiteral("clave") ? 2450.0 : 1150.0,
                0.07, 0.30 * gain, 48.0);
    }
}

int positiveModulo(int value, int modulus)
{
    if (modulus <= 0) return 0;
    const int result = value % modulus;
    return result < 0 ? result + modulus : result;
}

bool jsonArrayContainsString(const QJsonArray& values, const QString& needle)
{
    for (const QJsonValue& value : values) {
        if (value.toString() == needle) return true;
    }
    return false;
}

bool jsonArrayContainsInt(const QJsonArray& values, int needle)
{
    for (const QJsonValue& value : values) {
        if (value.toInt(std::numeric_limits<int>::min()) == needle) return true;
    }
    return false;
}

bool trackActiveInSection(const QJsonObject& track,
                          const QJsonObject& section,
                          const QString& instrument,
                          int sectionIndex)
{
    const QJsonArray activeSections = track.value(QStringLiteral("active_sections")).toArray();
    if (!activeSections.isEmpty() && !jsonArrayContainsInt(activeSections, sectionIndex)) {
        return false;
    }
    if (jsonArrayContainsInt(track.value(QStringLiteral("mute_sections")).toArray(), sectionIndex)) {
        return false;
    }
    const QJsonArray only = section.value(QStringLiteral("only")).toArray();
    if (!only.isEmpty() && !jsonArrayContainsString(only, instrument)) {
        return false;
    }
    if (jsonArrayContainsString(section.value(QStringLiteral("mute")).toArray(), instrument)) {
        return false;
    }
    return true;
}

double sectionVelocityMultiplier(const QJsonObject& section, const QString& instrument)
{
    const QJsonObject multipliers =
        section.value(QStringLiteral("velocity_multipliers")).toObject();
    return std::clamp(multipliers.value(instrument).toDouble(1.0), 0.0, 3.0);
}

QJsonObject arrangementSection(const QJsonObject& arrangement, int globalBar, int* barOffsetOut)
{
    if (barOffsetOut) *barOffsetOut = 0;
    const QJsonArray sections = arrangement.value(QStringLiteral("sections")).toArray();
    if (sections.isEmpty()) return {};
    const int sectionBars =
        std::clamp(arrangement.value(QStringLiteral("section_bars")).toInt(8), 1, 64);
    const int sectionOrdinal = static_cast<int>(std::floor(
        static_cast<double>(globalBar) / static_cast<double>(sectionBars)));
    if (barOffsetOut) {
        *barOffsetOut = positiveModulo(globalBar, sectionBars);
    }
    return sections.at(positiveModulo(sectionOrdinal, sections.size())).toObject();
}

void renderEvent(std::vector<float>& mono,
                 const QJsonObject& event,
                 int step,
                 int stepsPerBar,
                 int beatsPerBar,
                 int globalBar,
                 double bpm,
                 double timelineFps,
                 double startTimelineFrame,
                 double musicalOriginFrame,
                 double swing,
                 double stepSeconds,
                 double durationSeconds,
                 int* hitOrdinal)
{
    const QString instrument = event.value(QStringLiteral("instrument")).toString();
    if (instrument.trimmed().isEmpty()) return;
    if (step < 0 || step >= stepsPerBar) return;
    const double swingOffset = (step % 2 == 1) ? swing * stepSeconds * 0.45 : 0.0;
    const double absoluteBeat =
        globalBar * beatsPerBar + step * static_cast<double>(beatsPerBar) / stepsPerBar;
    const double absoluteFrame =
        musicalOriginFrame + absoluteBeat * timelineFps * 60.0 / bpm;
    const double seconds =
        (absoluteFrame - startTimelineFrame) / timelineFps + swingOffset;
    if (seconds < 0.0 || seconds >= durationSeconds) return;
    const int start = static_cast<int>(std::llround(seconds * kSampleRate));
    const double velocity = event.value(QStringLiteral("velocity")).toDouble(0.8);
    synthesizeHit(mono, start, instrument, velocity,
                  0x9e3779b9u ^ static_cast<std::uint32_t>((++*hitOrdinal) * 2654435761u));
}

void appendU16(QByteArray& out, std::uint16_t value)
{
    const std::uint16_t little = qToLittleEndian(value);
    out.append(reinterpret_cast<const char*>(&little), sizeof(little));
}

void appendU32(QByteArray& out, std::uint32_t value)
{
    const std::uint32_t little = qToLittleEndian(value);
    out.append(reinterpret_cast<const char*>(&little), sizeof(little));
}

} // namespace

namespace jcut::beat {

QJsonArray rhythmCatalog(QString* errorOut)
{
    QFile file(QStringLiteral(":/rhythms/rhythm_patterns.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        setError(errorOut, QStringLiteral("Cannot open the bundled rhythm catalog."));
        return {};
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        setError(errorOut, QStringLiteral("Invalid rhythm catalog JSON: %1").arg(parseError.errorString()));
        return {};
    }
    const QJsonObject root = document.object();
    if (root.value(QStringLiteral("schema")).toString() != QStringLiteral("jcut_rhythm_catalog_v1")) {
        setError(errorOut, QStringLiteral("Unsupported rhythm catalog schema."));
        return {};
    }
    return root.value(QStringLiteral("patterns")).toArray();
}

bool renderPresetToWav(const QString& presetId,
                       double bpm,
                       int bars,
                       double swing,
                       double timelineFps,
                       double startTimelineFrame,
                       double musicalOriginFrame,
                       int64_t durationTimelineFrames,
                       const QString& outputPath,
                       QString* errorOut)
{
    QJsonObject preset;
    const QJsonArray patterns = rhythmCatalog(errorOut);
    for (const QJsonValue& value : patterns) {
        const QJsonObject candidate = value.toObject();
        if (candidate.value(QStringLiteral("id")).toString() == presetId) {
            preset = candidate;
            break;
        }
    }
    if (preset.isEmpty()) {
        setError(errorOut, QStringLiteral("Unknown rhythm preset: %1").arg(presetId));
        return false;
    }

    bpm = std::clamp(bpm, 30.0, 300.0);
    timelineFps = std::clamp(timelineFps, 1.0, 240.0);
    bars = std::clamp(bars, 1, 64);
    swing = std::clamp(swing, -0.95, 0.95);
    const int stepsPerBar = std::clamp(preset.value(QStringLiteral("steps_per_bar")).toInt(16), 4, 64);
    const int beatsPerBar = std::clamp(preset.value(QStringLiteral("beats_per_bar")).toInt(4), 1, 12);
    const double stepSeconds = 60.0 / bpm * beatsPerBar / stepsPerBar;
    const double patternDurationSeconds = bars * stepsPerBar * stepSeconds + 0.6;
    const double durationSeconds = durationTimelineFrames > 0
        ? static_cast<double>(durationTimelineFrames) / timelineFps
        : patternDurationSeconds;
    std::vector<float> mono(static_cast<std::size_t>(std::ceil(durationSeconds * kSampleRate)), 0.0f);

    const QJsonObject tracks = preset.value(QStringLiteral("tracks")).toObject();
    const QJsonObject arrangement = preset.value(QStringLiteral("arrangement")).toObject();
    int hitOrdinal = 0;
    for (auto it = tracks.begin(); it != tracks.end(); ++it) {
        const QString instrument = it.key();
        const QJsonObject track = it.value().toObject();
        const double velocity = track.value(QStringLiteral("velocity")).toDouble(0.8);
        const QJsonArray steps = track.value(QStringLiteral("steps")).toArray();
        const double beatsAtStart =
            (startTimelineFrame - musicalOriginFrame) * bpm / (timelineFps * 60.0);
        const int firstGlobalBar = static_cast<int>(std::floor(beatsAtStart / beatsPerBar));
        const double barSeconds = 60.0 / bpm * beatsPerBar;
        const int renderedBars = qMax(
            bars,
            static_cast<int>(std::ceil(durationSeconds / barSeconds)) + 2);
        for (int bar = firstGlobalBar; bar <= firstGlobalBar + renderedBars; ++bar) {
            const QJsonObject section = arrangementSection(arrangement, bar, nullptr);
            const QJsonArray sections = arrangement.value(QStringLiteral("sections")).toArray();
            const int sectionIndex = sections.isEmpty()
                ? 0
                : positiveModulo(
                      static_cast<int>(std::floor(
                          static_cast<double>(bar) /
                          std::clamp(arrangement.value(QStringLiteral("section_bars")).toInt(8), 1, 64))),
                      sections.size());
            if (!trackActiveInSection(track, section, instrument, sectionIndex)) {
                continue;
            }
            const double arrangedVelocity =
                velocity * sectionVelocityMultiplier(section, instrument);
            for (const QJsonValue& stepValue : steps) {
                const int step = stepValue.toInt(-1);
                if (step < 0 || step >= stepsPerBar) continue;
                const double swingOffset = (step % 2 == 1) ? swing * stepSeconds * 0.45 : 0.0;
                const double absoluteBeat =
                    bar * beatsPerBar + step * static_cast<double>(beatsPerBar) / stepsPerBar;
                const double absoluteFrame =
                    musicalOriginFrame + absoluteBeat * timelineFps * 60.0 / bpm;
                const double seconds =
                    (absoluteFrame - startTimelineFrame) / timelineFps + swingOffset;
                if (seconds < 0.0 || seconds >= durationSeconds) continue;
                const int start = static_cast<int>(std::llround(seconds * kSampleRate));
                synthesizeHit(mono, start, instrument, arrangedVelocity,
                              0x9e3779b9u ^ static_cast<std::uint32_t>(++hitOrdinal * 2654435761u));
            }
        }
    }
    const QJsonArray sections = arrangement.value(QStringLiteral("sections")).toArray();
    if (!sections.isEmpty()) {
        const double beatsAtStart =
            (startTimelineFrame - musicalOriginFrame) * bpm / (timelineFps * 60.0);
        const int firstGlobalBar = static_cast<int>(std::floor(beatsAtStart / beatsPerBar));
        const double barSeconds = 60.0 / bpm * beatsPerBar;
        const int renderedBars = qMax(
            bars,
            static_cast<int>(std::ceil(durationSeconds / barSeconds)) + 2);
        for (int bar = firstGlobalBar; bar <= firstGlobalBar + renderedBars; ++bar) {
            int barOffset = 0;
            const QJsonObject section = arrangementSection(arrangement, bar, &barOffset);
            const QJsonArray events = section.value(QStringLiteral("events")).toArray();
            for (const QJsonValue& eventValue : events) {
                const QJsonObject event = eventValue.toObject();
                if (event.value(QStringLiteral("bar_offset")).toInt(0) != barOffset) {
                    continue;
                }
                if (event.contains(QStringLiteral("steps"))) {
                    const QJsonArray eventSteps = event.value(QStringLiteral("steps")).toArray();
                    for (const QJsonValue& stepValue : eventSteps) {
                        renderEvent(mono, event, stepValue.toInt(-1), stepsPerBar,
                                    beatsPerBar, bar, bpm, timelineFps,
                                    startTimelineFrame, musicalOriginFrame, swing,
                                    stepSeconds, durationSeconds, &hitOrdinal);
                    }
                } else {
                    renderEvent(mono, event, event.value(QStringLiteral("step")).toInt(-1),
                                stepsPerBar, beatsPerBar, bar, bpm, timelineFps,
                                startTimelineFrame, musicalOriginFrame, swing,
                                stepSeconds, durationSeconds, &hitOrdinal);
                }
            }
        }
    }

    float peak = 0.0f;
    for (const float sample : mono) peak = std::max(peak, std::abs(sample));
    const float scale = peak > 0.92f ? 0.92f / peak : 1.0f;
    QByteArray pcm;
    pcm.reserve(static_cast<qsizetype>(mono.size() * 4));
    for (const float sample : mono) {
        const auto value = static_cast<std::int16_t>(std::clamp(sample * scale, -1.0f, 1.0f) * 32767.0f);
        const std::int16_t little = qToLittleEndian(value);
        pcm.append(reinterpret_cast<const char*>(&little), sizeof(little));
        pcm.append(reinterpret_cast<const char*>(&little), sizeof(little));
    }

    QByteArray wav;
    wav.append("RIFF", 4);
    appendU32(wav, static_cast<std::uint32_t>(36 + pcm.size()));
    wav.append("WAVEfmt ", 8);
    appendU32(wav, 16);
    appendU16(wav, 1);
    appendU16(wav, 2);
    appendU32(wav, kSampleRate);
    appendU32(wav, kSampleRate * 4);
    appendU16(wav, 4);
    appendU16(wav, 16);
    wav.append("data", 4);
    appendU32(wav, static_cast<std::uint32_t>(pcm.size()));
    wav.append(pcm);

    QDir().mkpath(QFileInfo(outputPath).absolutePath());
    QFile output(outputPath);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate) || output.write(wav) != wav.size()) {
        setError(errorOut, QStringLiteral("Cannot write generated beat: %1").arg(outputPath));
        return false;
    }
    return true;
}

} // namespace jcut::beat
