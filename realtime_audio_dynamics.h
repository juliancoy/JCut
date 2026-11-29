#pragma once

#include "audio_dynamics_core.h"

#include <array>
#include <atomic>
#include <algorithm>
#include <cmath>

namespace jcut::audio {

// Single producer (UI), single consumer (audio callback). Each owns a slot;
// the third slot transfers complete settings without locking or allocation.
class RealtimeDynamicsMailbox {
public:
    void publish(const DynamicsSettingsCore& settings)
    {
        m_slots[m_write] = settings;
        m_write = m_middle.exchange(m_write | kDirty, std::memory_order_acq_rel) & kIndexMask;
    }

    const DynamicsSettingsCore& consume()
    {
        if (m_middle.load(std::memory_order_acquire) & kDirty) {
            m_read = m_middle.exchange(m_read, std::memory_order_acq_rel) & kIndexMask;
        }
        return m_slots[m_read];
    }

private:
    static_assert(std::atomic<unsigned int>::is_always_lock_free);
    static constexpr unsigned int kDirty = 4;
    static constexpr unsigned int kIndexMask = 3;
    std::array<DynamicsSettingsCore, 3> m_slots{};
    unsigned int m_read = 0;
    unsigned int m_write = 1;
    std::atomic<unsigned int> m_middle{2};
};

inline float normalizationGainForPeak(float peak, const DynamicsSettingsCore& settings)
{
    if (!settings.normalizeEnabled || !std::isfinite(peak) || peak <= 0.000001f) {
        return 1.0f;
    }
    const double targetDb = std::isfinite(settings.normalizeTargetDb)
        ? std::clamp(settings.normalizeTargetDb, -24.0, 0.0) : -1.0;
    return static_cast<float>(std::pow(10.0, targetDb / 20.0) / peak);
}

// The mixer applies peak normalization from cached source metadata. Selective
// and transcript normalization still use segment analysis from the worker.
// Remaining master effects are bounded, allocation-free DSP.
inline void processRealtimeAudioDynamics(float* samples, int frames,
                                         int channels, int sampleRate,
                                         DynamicsSettingsCore settings)
{
    settings.normalizeEnabled = false;
    settings.selectiveNormalizeEnabled = false;
    settings.transcriptNormalizeEnabled = false;
    processAudioDynamicsCore(samples, frames, channels, sampleRate, settings);
}

} // namespace jcut::audio
