// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace wake_activation {

// At 16 kHz, keep two seconds before the local match and 800 ms after it.
inline constexpr size_t kWakeTailSamples = 16000 * 800 / 1000;
inline constexpr size_t kWakeClipSamples = 16000 * 2 + kWakeTailSamples;
inline constexpr int kMinGateDb = -6;
inline constexpr int kMaxGateDb = 24;
inline constexpr int kHighPassStepHz = 25;
inline constexpr int kHighPassMaxHz = 1500;
inline constexpr int kLowPassStepHz = 100;
inline constexpr int kLowPassMaxHz = 7800;

struct LocalSettings {
    int gate_db = 0;
    int sensitivity = 50;
    int high_pass_hz = 0;
    int low_pass_hz = 0;
};

struct Tuning : LocalSettings {
    bool normalize = false;
    int timeout_ms = 4500;
    int cooldown_ms = 3000;
    bool verify_transcription = true;
};

inline float cutoff(float stored, bool filtered, int sensitivity)
{
    return std::max(0.05f, stored - (filtered ? 2.75f : 1.0f) - (sensitivity - 50) * 0.04f);
}

struct ScorePair {
    bool valid = false;
    bool filtered = false;
    float first = 0;
    float second = 0;
    float first_cutoff = 0;
    float second_cutoff = 0;

    float margin() const { return std::min(first - first_cutoff, second - second_cutoff); }
    void consider(const ScorePair& pair)
    {
        if (pair.valid && (!valid || pair.margin() > margin())) *this = pair;
    }
};

struct Levels {
    bool ready = false;
    bool speech = false;
    float power = 0;
    float background = 0;
    float gate = 0;
};

struct ClipLevels {
    unsigned duration_ms = 0;
    unsigned clipped = 0;
    float rms = 0;
    float peak = 0;
    float gain = 1;
    bool trailing_speech = false;
};

inline ClipLevels prepare_clip(int16_t* pcm, size_t count, bool normalize)
{
    constexpr size_t frame = 320;  // 20 ms at 16 kHz.
    ClipLevels levels;
    levels.duration_ms = count / 16;
    double energy = 0;
    size_t voiced = 0;
    for (size_t start = 0; start < count; start += frame) {
        const auto end = std::min(start + frame, count);
        double sum = 0;
        for (size_t i = start; i < end; ++i) {
            const int sample = pcm[i];
            const int amplitude = std::abs(sample);
            levels.peak = std::max(levels.peak, static_cast<float>(amplitude));
            if (sample == INT16_MAX || sample == INT16_MIN) ++levels.clipped;
            sum += static_cast<double>(sample) * sample;
        }
        levels.trailing_speech = sum > (end - start) * 60.0 * 60.0;
        if (levels.trailing_speech) {
            energy += sum;
            voiced += end - start;
        }
    }
    if (voiced) levels.rms = std::sqrt(energy / voiced);
    if (normalize && voiced) {
        levels.gain = std::min({8.0f, 3200.0f / levels.rms, 29490.0f / levels.peak});
        for (size_t i = 0; i < count; ++i) pcm[i] = static_cast<int16_t>(pcm[i] * levels.gain);
    }
    return levels;
}

}  // namespace wake_activation
