// SPDX-License-Identifier: MIT
// Exercise the exact firmware detector on raw mono PCM16 streams.
#include "hal/local_wake.h"

#include <array>
#include <cstdio>

int main(int argc, char** argv)
{
    if (argc < 2) return 1;
    local_wake::Detector detector;
    FILE* model = std::fopen(argv[1], "rb");
    if (!model) return 1;
    bool loaded = detector.load(model);
    std::fclose(model);
    if (!loaded) return 2;
    std::puts(detector.phrase());
    std::array<int16_t, 377> block{};  // Deliberately split frames across calls.
    for (int i = 2; i < argc; ++i) {
        FILE* audio = std::fopen(argv[i], "rb");
        if (!audio) return 1;
        detector.reset();
        bool hit = false;
        while (size_t count = std::fread(block.data(), sizeof(int16_t), block.size(), audio)) {
            if (detector.feed(block.data(), count)) {
                hit = true;
                break;
            }
        }
        std::fclose(audio);
        std::puts(hit ? "1" : "0");
    }
}
