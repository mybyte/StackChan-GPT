// SPDX-License-Identifier: MIT
// Exercise the exact firmware detector on raw mono PCM16 streams.
#include "hal/local_wake.h"

#include <array>
#include <charconv>
#include <cstdio>
#include <string_view>

int main(int argc, char** argv)
{
    if (argc < 2) return 1;
    local_wake::Detector detector;
    FILE* model = std::fopen(argv[1], "rb");
    if (!model) return 1;
    bool loaded = detector.load(model);
    std::fclose(model);
    if (!loaded) return 2;
    int start = 2;
    bool continuous = false;
    while (start < argc && std::string_view(argv[start]).substr(0, 2) == "--") {
        const std::string_view option(argv[start++]);
        if (option == "--continuous") {
            continuous = true;
        } else if (option == "--tuning" && start + 1 < argc && detector.tunable()) {
            int settings[2]{};
            for (auto& value : settings) {
                const std::string_view input(argv[start++]);
                const auto parsed = std::from_chars(input.data(), input.data() + input.size(), value);
                if (parsed.ec != std::errc{} || parsed.ptr != input.data() + input.size()) return 2;
            }
            if (settings[0] < wake_activation::kMinGateDb || settings[0] > wake_activation::kMaxGateDb ||
                settings[1] < 0 || settings[1] > 100) return 2;
            detector.tune(settings[0], settings[1]);
        } else {
            return 2;
        }
    }
    std::puts(detector.phrase());
    std::array<int16_t, 377> block{};  // Deliberately split frames across calls.
    for (int i = start; i < argc; ++i) {
        FILE* audio = std::fopen(argv[i], "rb");
        if (!audio) return 1;
        detector.reset();
        unsigned hits = 0;
        size_t tail = 0;
        while (size_t count = std::fread(block.data(), sizeof(int16_t), block.size(), audio)) {
            const auto skip = std::min(tail, count);
            tail -= skip;
            if (detector.feed(block.data() + skip, count - skip)) {
                ++hits;
                if (!continuous) break;
                tail = wake_activation::kWakeTailSamples;
            }
        }
        std::fclose(audio);
        std::printf("%u\n", hits);
    }
}
