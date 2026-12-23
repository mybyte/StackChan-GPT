// SPDX-License-Identifier: MIT
#pragma once

#include "local_wake_noise.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace local_wake {

using Reader = int (*)(void* source, char* buffer, size_t capacity);
enum class ReadResult { Ready, Incomplete, Invalid };

// All buffers, including FFT scratch, live with the detector in PSRAM.
class Detector {
public:
    static constexpr size_t kFileSize = 74000;
    bool load(FILE* file);
    bool load_image(const uint8_t* bytes, size_t length);
    ReadResult receive(void* source, Reader read);
    const uint8_t* image() const { return ready_ ? reinterpret_cast<const uint8_t*>(&model_) : nullptr; }
    const char* phrase() const { return model_.phrase; }
    void reset();
    bool feed(const int16_t* pcm, size_t count);

private:
    static constexpr int kFrame = 256;
    static constexpr int kBands = 16;
    static constexpr int kPool = 4;
    static constexpr int kSteps = 24;
    static constexpr int kFrames = kSteps * kPool;
    static constexpr int kInputs = kSteps * kBands;
    static constexpr int kUnits = 48;
    static constexpr int kLayers = 4;
    static constexpr int kChannels = 32;
    static constexpr int kKernel = 5;
    static constexpr int kCnnParams =
        kChannels * (kKernel * (kBands + (kLayers - 1) * kChannels) + kLayers) + kChannels + 1;
    static constexpr int kCapacity = kUnits * (kInputs + 1);
    static_assert(kCnnParams <= kCapacity);

    // Both formats use little-endian float32 and a trailing CRC. SCWAKE01
    // stores centers then weights. SCWAKE02 stores CNN parameters then zeros.
    struct Model {
        char magic[8];
        char phrase[64];
        float threshold;
        float parameters[kCapacity];
        uint32_t checksum;
    } model_;
    static_assert(sizeof(Model) == kFileSize);

    float window_[kFrame], cosine_[kFrame / 2], sine_[kFrame / 2];
    float real_[kFrame], imag_[kFrame], history_[kFrames][kBands], input_[kInputs];
    struct ConvState {
        float taps[kChannels][kKernel];
        float pending[kChannels];
        bool has_pending;
    } layers_[kLayers];
    int samples_ = 0, next_ = 0, warmup_ = 0;
    TrebleNoiseFilter noise_;
    bool previous_hit_ = false, ready_ = false, cnn_ = false;

    bool initialize();
    void spectrum(float* bands);
    bool rbf_step(float& score);
    bool cnn_step(float& score);
};

enum class Upload { Activated, Unsupported, NoMemory, Incomplete, Invalid, NoCard, WriteError };
Upload upload(void* source, Reader read);
// Called at boot with the mounted card, or nullptr if no card is available.
void load_from_card(const char* mount);
std::string status();
bool supported();
bool active();
void reset();
bool feed(const int16_t* pcm, size_t count, std::string& phrase);

}  // namespace local_wake
