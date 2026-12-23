// SPDX-License-Identifier: MIT
#include "hal/local_wake_noise.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace {
void check(bool condition)
{
    if (!condition) throw std::runtime_error("Wake noise filter check failed");
}
}  // namespace

int main()
{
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
    for (int j = 64; j <= 128; ++j) check(std::abs(bins[j] - 100000.0f) < 1.0f);

    // A speech peak above the steady noise survives and cannot set a new floor.
    bins[108] = 4.0e8f;
    filter.apply(bins);
    check(bins[108] > 3.0e8f && bins[108] < 4.0e8f);
    mic();
    check(bins[108] < 110000.0f);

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
