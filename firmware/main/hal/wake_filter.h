// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace wake_activation {

// Two Butterworth sections at the audio front end's 16 kHz sample rate.
// The wake path owns the state so conversation audio never goes through them.
class WakeFilter {
public:
    bool configure(int high_pass_hz, int low_pass_hz)
    {
        if (high_pass_hz == high_pass_hz_ && low_pass_hz == low_pass_hz_) return false;
        high_pass_hz_ = high_pass_hz;
        low_pass_hz_ = low_pass_hz;
        high_pass_ = section(high_pass_hz, true);
        low_pass_ = section(low_pass_hz, false);
        return true;
    }

    bool active() const { return high_pass_hz_ != 0 || low_pass_hz_ != 0; }

    void reset()
    {
        high_pass_.z1 = high_pass_.z2 = low_pass_.z1 = low_pass_.z2 = 0;
    }

    void process(const int16_t* input, int16_t* output, size_t count)
    {
        for (size_t i = 0; i < count; ++i) {
            const float sample = low_pass_.process(high_pass_.process(input[i]));
            output[i] = static_cast<int16_t>(std::round(std::clamp(sample, -32768.0f, 32767.0f)));
        }
    }

private:
    struct Section {
        float b0 = 1, b1 = 0, b2 = 0;
        float a1 = 0, a2 = 0;
        float z1 = 0, z2 = 0;

        float process(float sample)
        {
            const float result = b0 * sample + z1;
            z1 = b1 * sample - a1 * result + z2;
            z2 = b2 * sample - a2 * result;
            return result;
        }
    };

    static Section section(int hz, bool high_pass)
    {
        if (hz == 0) return {};
        const float radians = 2.0f * 3.14159265358979323846f * hz / 16000.0f;
        const float cosine = std::cos(radians);
        const float alpha = std::sin(radians) * 0.7071067811865475f;
        const float scale = 1.0f / (1.0f + alpha);
        const float edge = 0.5f * (high_pass ? 1.0f + cosine : 1.0f - cosine) * scale;
        return {edge, high_pass ? -2.0f * edge : 2.0f * edge, edge,
                -2.0f * cosine * scale, (1.0f - alpha) * scale};
    }

    int high_pass_hz_ = 0, low_pass_hz_ = 0;
    Section high_pass_, low_pass_;
};

}  // namespace wake_activation
