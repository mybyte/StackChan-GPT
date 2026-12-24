// SPDX-License-Identifier: MIT
#include "hal/local_wake_noise.h"
#include "hal/wake_filter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace {
void check(bool condition)
{
    if (!condition) throw std::runtime_error("Wake noise filter check failed");
}

float filtered_level(wake_activation::WakeFilter& filter, int hz)
{
    std::array<int16_t, 4096> input{}, output{};
    for (size_t i = 0; i < input.size(); ++i) {
        input[i] = static_cast<int16_t>(4000 * std::sin(2.0 * 3.14159265358979323846 * hz * i / 16000));
    }
    filter.reset();
    filter.process(input.data(), output.data(), 377);
    filter.process(input.data() + 377, output.data() + 377, input.size() - 377);
    float energy = 0;
    for (size_t i = 1024; i < output.size(); ++i) energy += static_cast<float>(output[i]) * output[i];
    return std::sqrt(energy / (output.size() - 1024));
}
}  // namespace

int main()
{
    using wake_activation::cutoff;
    check(std::abs(cutoff(5.08f, false, 75) - 3.08f) < 0.001f);
    check(std::abs(cutoff(5.08f, true, 75) - 1.33f) < 0.001f);
    check(cutoff(1.0f, true, 100) == 0.05f);
    wake_activation::ScorePair best;
    best.consider({true, false, 8, 2, 4, 4});
    best.consider({true, true, 3.5f, 4.5f, 4, 2.25f});
    check(best.first == 3.5f && best.margin() == -0.5f);
    best.consider({false, false, 8, 8, 4, 4});
    check(best.margin() == -0.5f);

    int16_t pcm[640]{};
    auto clip = wake_activation::prepare_clip(pcm, 640, true);
    check(clip.gain == 1 && clip.rms == 0 && clip.duration_ms == 40);
    std::fill_n(pcm, 640, 200);
    clip = wake_activation::prepare_clip(pcm, 640, true);
    check(clip.gain == 8 && pcm[0] == 1600 && clip.trailing_speech);
    pcm[639] = INT16_MIN;
    clip = wake_activation::prepare_clip(pcm, 640, true);
    check(clip.clipped == 1 && clip.gain < 1 && pcm[639] >= -29490);

    local_wake::SpeechLevel level;
    float bands[16];
    auto frame = [&](float rms) {
        std::fill_n(bands, 16, 1.0f);
        return level.process(bands, rms * rms);
    };
    // The delay is fixed at 11 frames. Background and isolated transients
    // don't trigger a gain increase, even with ample quiet history.
    for (int i = 0; i < 11; ++i) check(!frame(30) && !level.active());
    for (int i = 0; i < 30; ++i) check(frame(30) && bands[0] == 1 && !level.active());
    check(frame(150) && bands[0] == 1 && !level.active());
    for (int i = 0; i < 20; ++i) check(frame(30) && bands[0] == 1);
    for (int i = 0; i < 2; ++i) check(frame(400) && bands[0] == 1 && !level.active());
    check(frame(400) && bands[0] == 64 && level.active());
    for (int i = 0; i < 15; ++i) check(frame(10) && bands[0] == 64 && level.active());
    for (int i = 0; i < 32; ++i) check(frame(150) && bands[0] == 64);
    check(frame(8000) && bands[0] == 1 && level.active());
    for (int i = 0; i < 40; ++i) check(frame(0) && bands[0] == 1);
    check(!level.active());
    for (int i = 0; i < 12; ++i) check(frame(100));
    check(bands[0] == 256);
    level.reset();
    check(!level.active());
    for (int i = 0; i < 11; ++i) check(!frame(0));
    check(frame(0) && bands[0] == 1);
    level.set_gate_db(-6);
    for (int i = 0; i < 3; ++i) check(frame(45));
    check(level.active() && level.levels().power == 45 * 45);
    level.reset();
    level.set_gate_db(12);
    for (int i = 0; i < 14; ++i) frame(100);
    check(!level.active());
    level.set_gate_db(wake_activation::kMaxGateDb);
    for (int i = 0; i < 14; ++i) frame(300);
    check(!level.active());
    for (int i = 0; i < 3; ++i) frame(1600);
    check(level.active());

    wake_activation::WakeFilter wake_filter;
    check(!wake_filter.active() && !wake_filter.configure(0, 0));
    check(std::abs(filtered_level(wake_filter, 1000) - 2828.0f) < 20.0f);
    check(wake_filter.configure(200, 3200) && wake_filter.active());
    check(filtered_level(wake_filter, 50) < 200);
    check(filtered_level(wake_filter, 1000) > 2500);
    check(filtered_level(wake_filter, 6500) < 170);
    check(!wake_filter.configure(200, 3200));
    check(wake_filter.configure(0, 0) && !wake_filter.active());

    local_wake::TrebleNoiseFilter filter;
    float bins[256]{};

    // Broad, loud input alone must not enable treble correction.
    for (int i = 0; i < 80; ++i) {
        std::fill_n(bins, 129, 2.0e7f);
        filter.apply(bins);
        check(!filter.active());
        for (int j = 0; j < 129; ++j) check(bins[j] == 2.0e7f);
    }

    filter.reset();
    // Approximate the measured CoreS3 floor in 4-6 and 6-8 kHz.
    auto mic = [&] {
        std::fill_n(bins, 64, 50000.0f);
        std::fill_n(bins + 64, 32, 1.2e6f);
        std::fill_n(bins + 96, 33, 1.8e7f);
        filter.apply(bins);
    };
    for (int i = 0; i < 16; ++i) {
        mic();
        check(!filter.active());
    }
    mic();
    check(filter.active());
    for (int j = 0; j < 64; ++j) check(bins[j] == 50000.0f);
    for (int j = 64; j <= 128; ++j) check(std::abs(bins[j] - 25000.0f) < 1.0f);

    // A transient in the treble floor stays attenuated, even when it rises
    // above the previous 4.5x subtraction level. A stronger speech peak survives.
    bins[107] = 8.0f * 1.8e7f;
    bins[108] = 4.0e8f;
    filter.apply(bins);
    check(std::abs(bins[107] - 200000.0f) < 1.0f);
    check(bins[108] > 3.0e8f && bins[108] < 4.0e8f);
    mic();
    check(bins[108] < 27500.0f);

    for (int i = 0; i < 400; ++i) {
        std::fill_n(bins, 129, 0.0f);
        filter.apply(bins);
    }
    check(!filter.active());
    for (int i = 0; i < 200; ++i) mic();
    check(filter.active());
    filter.reset();
    check(!filter.active());
    mic();
    check(!filter.active() && bins[108] == 1.8e7f);
}
