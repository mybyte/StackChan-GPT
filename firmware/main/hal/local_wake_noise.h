// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cstdint>
#include "wake_tuning.h"

namespace local_wake {

// Only used for SCWAKE02 inference. Input is a 256-point power spectrum
// of Hamming-windowed PCM16 at 16 kHz. No audio leaves the detector.
class TrebleNoiseFilter {
public:
    void reset() { *this = {}; }

    void apply(float (&spectrum)[256])
    {
        // The CoreS3 can have a sustained, rising noise floor above 4 kHz.
        // Estimate it per FFT bin. Keep the unmodified spectrum for clean audio.
        active_ = frames_ >= 16 && high_ > 1.0e8f && high_ > 2.0f * mid_;
        const bool warming = frames_ < 16;
        if (warming) ++frames_;
        float mid = 0, high = 0;
        for (int j = 64; j <= 128; ++j) {
            float& floor = power_[j - 64];
            const float input = spectrum[j];
            if (active_) {
                // Individual bins of the CoreS3's continuous hiss often spike
                // several times above their mean. Only restore distinct peaks.
                const float gain = std::min(1.0f, 25000.0f / (floor + 1.0f));
                const float peak = input > 12.0f * floor ? input - 4.5f * floor : 0.0f;
                spectrum[j] = input * gain + peak * (1.0f - gain);
            }
            // Limit the effect of speech and startup transients on the floor.
            if (warming) {
                floor += (std::min(input, 1.2e9f) - floor) / frames_;
            } else {
                const float limit = std::max(4.0f * floor, 600000.0f);
                floor += 0.012f * (std::min(input, limit) - floor);
            }
            if (j < 96) mid += floor;
            else high += floor;
        }
        mid_ = mid;
        high_ = high;
    }

    bool active() const { return active_; }

private:
    float power_[65]{};
    float mid_ = 0, high_ = 0;
    uint8_t frames_ = 0;
    bool active_ = false;
};

// 16 ms frames. Look ahead over the onset so even the first syllable can
// use the speech level. Only the detector's band powers are buffered.
class SpeechLevel {
public:
    static constexpr int kBands = 16;
    static constexpr int kFrames = 12;

    bool active() const { return hold_ != 0; }

    void reset()
    {
        // All ring slots are overwritten during warmup. Avoid constructing
        // a second history buffer on the audio task's stack during reset.
        next_ = count_ = hold_ = 0;
        floor_ = 400;
        gain_ = 1;
        levels_snapshot_ = {};
    }

    bool process(float (&bands)[kBands], float energy)
    {
        std::copy_n(bands, kBands, history_[next_]);
        levels_[next_] = energy;
        next_ = (next_ + 1) % kFrames;
        if (count_ < kFrames) ++count_;
        if (count_ < kFrames) return false;

        const float current = levels_[next_];
        const float gate = std::max(60.0f * 60, floor_ * 9) * gate_factor_;
        // Follow quieter rooms quickly. Limit upward adaptation so speech
        // cannot immediately raise the floor and suppress its own ending.
        floor_ += (current < floor_ ? 0.1f : 0.01f) * (std::min(current, 3 * floor_) - floor_);
        floor_ = std::max(25.0f, floor_);
        int voiced = 0;
        float peak = 0;
        for (float level : levels_) {
            if (level > gate) ++voiced;
            peak = std::max(peak, level);
        }
        // Three active frames reject an isolated click. Cover quiet consonants
        // before the onset and keep the same scale through short pauses.
        if (voiced >= 3) {
            if (!hold_) gain_ = std::clamp(3200.0f * 3200 / peak, 1.0f, 256.0f);
            hold_ = 20;
        } else if (hold_ && --hold_ == 0) {
            gain_ = 1;
        }
        // Power gain of 256 is 16x amplitude. A louder following syllable
        // may lower the gain, but a pause must never turn it up.
        if (hold_ && peak * gain_ > 6400.0f * 6400)
            gain_ = std::max(1.0f, 6400.0f * 6400 / peak);
        for (int i = 0; i < kBands; ++i) bands[i] = history_[next_][i] * gain_;
        levels_snapshot_ = {true, active(), energy, floor_, gate};
        return true;
    }

    void set_gate_db(int db) { gate_factor_ = std::pow(10.0f, db / 10.0f); }
    wake_activation::Levels levels() const { return levels_snapshot_; }

private:
    float history_[kFrames][kBands]{}, levels_[kFrames]{};
    float floor_ = 400, gain_ = 1;
    float gate_factor_ = 1;
    wake_activation::Levels levels_snapshot_;
    int next_ = 0, count_ = 0, hold_ = 0;
};

}  // namespace local_wake
