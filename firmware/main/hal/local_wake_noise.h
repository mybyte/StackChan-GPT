// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cstdint>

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
                // Reduce the stationary component and preserve peaks above it.
                const float gain = std::min(1.0f, 100000.0f / (floor + 1.0f));
                const float peak = std::max(0.0f, input - 4.5f * floor);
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

}  // namespace local_wake
