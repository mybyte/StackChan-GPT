// SPDX-License-Identifier: MIT
#include "local_wake.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#ifdef ESP_PLATFORM
#include <esp_log.h>
#include <esp_timer.h>
#endif

namespace local_wake {
namespace {

uint32_t crc32(const void* data, size_t length)
{
    const auto* p = static_cast<const uint8_t*>(data);
    uint32_t crc = 0xffffffffu;
    while (length--) {
        crc ^= *p++;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
        }
    }
    return ~crc;
}

bool valid_phrase(const char* text, size_t capacity)
{
    // The label also reaches cJSON and the admin UI. Accept printable UTF-8 only.
    const auto* p = reinterpret_cast<const uint8_t*>(text);
    const auto* end = p + capacity;
    if (!*p) return false;
    while (p < end && *p) {
        uint32_t c = *p++;
        if (c < 0x20 || c == 0x7f) return false;
        if (c < 0x80) continue;
        if (c < 0xc2 || c > 0xf4) return false;
        const int n = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
        c &= 0x7f >> (n + 1);
        for (int i = 0; i < n; ++i) {
            if (p == end || (*p & 0xc0) != 0x80) return false;
            c = (c << 6) | (*p++ & 0x3f);
        }
        if (c < 0xa0 || (n == 2 && c < 0x800) || (n == 3 && c < 0x10000) ||
            (c >= 0xd800 && c <= 0xdfff) || c > 0x10ffff) return false;
    }
    return p < end;
}

}  // namespace

bool Detector::load(FILE* file)
{
    ready_ = false;
    return file && fread(&model_, sizeof(model_), 1, file) == 1 &&
           fgetc(file) == EOF && !ferror(file) && initialize();
}

bool Detector::load_image(const uint8_t* bytes, size_t length)
{
    ready_ = false;
    if (!bytes || length != sizeof(model_)) return false;
    std::memcpy(&model_, bytes, length);
    return initialize();
}

ReadResult Detector::receive(void* source, Reader read)
{
    ready_ = false;
    auto* data = reinterpret_cast<char*>(&model_);
    size_t offset = 0;
    while (offset < sizeof(model_)) {
        const size_t chunk = std::min<size_t>(4096, sizeof(model_) - offset);
        const int n = read(source, data + offset, chunk);
        if (n <= 0 || static_cast<size_t>(n) > chunk) return ReadResult::Incomplete;
        offset += n;
    }
    return initialize() ? ReadResult::Ready : ReadResult::Invalid;
}

bool Detector::initialize()
{
    cnn_ = memcmp(model_.magic, "SCWAKE02", 8) == 0;
    if ((!cnn_ && memcmp(model_.magic, "SCWAKE01", 8) != 0) ||
        crc32(&model_, offsetof(Model, checksum)) != model_.checksum ||
        !valid_phrase(model_.phrase, sizeof(model_.phrase)) ||
        !(model_.threshold >= 0.05f && model_.threshold <= (cnn_ ? 64.0f : 4.0f))) return false;
    const float* p = model_.parameters;
    if (cnn_) {
        for (int i = 0; i < kCnnParams; ++i) {
            if (!(std::abs(p[i]) <= 100.0f)) return false;
        }
        for (int i = kCnnParams; i < kCapacity; ++i) {
            if (p[i] != 0.0f) return false;
        }
    } else {
        for (int i = 0; i < kUnits; ++i) {
            float norm = 0;
            for (int j = 0; j < kInputs; ++j) {
                const float v = p[i * kInputs + j];
                norm += v * v;
            }
            if (!(norm <= 1.001f && std::abs(p[kUnits * kInputs + i]) <= 100.0f)) return false;
        }
    }
    constexpr float tau = 6.28318530718f;
    for (int i = 0; i < kFrame; ++i) {
        window_[i] = 0.54f - 0.46f * std::cos(tau * i / (kFrame - 1));
        if (i < kFrame / 2) {
            cosine_[i] = std::cos(tau * i / kFrame);
            sine_[i] = -std::sin(tau * i / kFrame);
        }
    }
    reset();
    ready_ = true;
    return true;
}

void Detector::reset()
{
    samples_ = next_ = warmup_ = 0;
    previous_hit_ = false;
    previous_score_valid_ = false;
    scores_ = {};
    noise_.reset();
    level_.reset();
    // The first new frame fills every tap before any convolution runs.
    for (auto& layer : layers_) layer.has_pending = false;
}

bool Detector::spectrum(float* bands)
{
    // In-place radix-2 FFT. The host trainer uses numpy.fft.rfft on the same
    // unscaled Hamming-windowed PCM16 frames.
    std::fill_n(imag_, kFrame, 0.0f);
    for (int i = 1, j = 0; i < kFrame; ++i) {
        int bit = kFrame >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(real_[i], real_[j]);
    }
    for (int span = 2; span <= kFrame; span *= 2) {
        for (int start = 0; start < kFrame; start += span) {
            for (int j = 0; j < span / 2; ++j) {
                const int a = start + j, b = a + span / 2, t = j * (kFrame / span);
                const float re = real_[b] * cosine_[t] - imag_[b] * sine_[t];
                const float im = real_[b] * sine_[t] + imag_[b] * cosine_[t];
                real_[b] = real_[a] - re;
                imag_[b] = imag_[a] - im;
                real_[a] += re;
                imag_[a] += im;
            }
        }
    }
    for (int i = 0; i <= kFrame / 2; ++i) real_[i] = real_[i] * real_[i] + imag_[i] * imag_[i];
    if (cnn_) noise_.apply(real_);
    constexpr int edges[] = {1, 3, 5, 7, 10, 13, 17, 21, 26, 32, 39, 47, 56, 66, 78, 92, 108, 126};
    float powers[kBands];
    for (int i = 0; i < kBands; ++i) {
        const int a = edges[i], b = edges[i + 1], c = edges[i + 2];
        float left = 0, right = 0;
        for (int j = a + 1; j <= b; ++j) left += real_[j] * (j - a);
        for (int j = b + 1; j < c; ++j) right += real_[j] * (c - j);
        powers[i] = (left / (b - a) + right / (c - b)) * 2 / (c - a);
    }
    if (cnn_) {
        // Estimate voice-band mean square via Parseval, excluding DC, hum
        // and the CoreS3 treble noise. 256 * sum(Hamming^2) / 2 ~= 12972.
        float energy = 0;
        for (int j = 2; j < 64; ++j) energy += real_[j];
        if (!level_.process(powers, energy / 12972.0f)) return false;
    }
    float mean = 0;
    for (int i = 0; i < kBands; ++i) {
        bands[i] = std::log(40000.0f + powers[i]);
        mean += bands[i];
    }
    for (int i = 0; i < kBands; ++i) bands[i] -= 0.8f * mean / kBands;
    return true;
}

bool Detector::rbf_step(float& score)
{
    spectrum(history_[next_]);
    next_ = (next_ + 1) % kFrames;
    if (warmup_ < 20) {
        if (++warmup_ == kPool) {
            for (int i = kPool; i < kFrames; ++i) {
                std::copy_n(history_[i % kPool], kBands, history_[i]);
            }
        }
        if (warmup_ < 20) return false;
    }
    if (next_ % 2) return false;
    float means[kBands] = {};
    for (int t = 0; t < kSteps; ++t) {
        float* row = input_ + t * kBands;
        std::fill_n(row, kBands, 0.0f);
        for (int j = 0; j < kPool; ++j) {
            auto& frame = history_[(next_ + t * kPool + j) % kFrames];
            for (int b = 0; b < kBands; ++b) row[b] += frame[b] / kPool;
        }
        for (int b = 0; b < kBands; ++b) means[b] += row[b] / kSteps;
    }
    float norm = 0;
    for (int i = 0; i < kInputs; ++i) {
        input_[i] -= means[i % kBands];
        norm += input_[i] * input_[i];
    }
    const float scale = 1.0f / std::max(4.0f, std::sqrt(norm));
    score = 0;
    const float* center = model_.parameters;
    const float* weights = center + kUnits * kInputs;
    for (int i = 0; i < kUnits; ++i) {
        float dot = 0;
        for (int j = 0; j < kInputs; ++j) dot += center[j] * input_[j];
        score += weights[i] * std::exp(5.0f * (dot * scale - 1.0f));
        center += kInputs;
    }
    return true;
}

bool Detector::cnn_step(float& score)
{
    if (!spectrum(input_)) return false;
    for (int i = 0; i < kBands; ++i) input_[i] = (input_[i] - 2.2f) * 0.5f;

    // The first frame doubles as 64 frames of left padding. Propagate
    // identical copies as a count so each layer computes its output once.
    // The three pools pass 30, 13 and 4 copies into the next layers.
    const bool first = warmup_ == 0;
    warmup_ = 1;
    int copies = first ? 65 : 1;
    const float* weights = model_.parameters;
    for (int layer = 0; layer < kLayers; ++layer) {
        auto& state = layers_[layer];
        const int channels = layer == 0 ? kBands : kChannels;
        for (int c = 0; c < channels; ++c) {
            float* taps = state.taps[c];
            if (first) {
                std::fill_n(taps, kKernel, input_[c]);
            } else {
                for (int t = 1; t < kKernel; ++t) taps[t - 1] = taps[t];
                taps[kKernel - 1] = input_[c];
            }
        }
        if (first) {
            copies -= kKernel - 1;
            if (copies == 0) return false;  // The final layer still needs its fifth input.
        }

        // PyTorch Conv1d layout is [output, input, oldest to newest tap].
        const float* bias = weights + kChannels * channels * kKernel;
        for (int out = 0; out < kChannels; ++out) {
            float sum = bias[out];
            for (int c = 0; c < channels; ++c) {
                for (int t = 0; t < kKernel; ++t) sum += state.taps[c][t] * *weights++;
            }
            input_[out] = std::max(0.0f, sum);
        }
        weights = bias + kChannels;
        if (layer == kLayers - 1) break;

        // A pool emits only complete pairs. Save an odd final activation
        // for the next input, including a leftover copy from the padding.
        if (state.has_pending) {
            for (int c = 0; c < kChannels; ++c) input_[c] = std::max(input_[c], state.pending[c]);
            state.has_pending = false;
        } else {
            if (copies % 2) {
                std::copy_n(input_, kChannels, state.pending);
                state.has_pending = true;
            }
            copies /= 2;
            if (!copies) return false;
        }
    }
    score = weights[kChannels];
    for (int c = 0; c < kChannels; ++c) score += weights[c] * input_[c];
    return true;
}

void Detector::tune(int gate_db, int sensitivity)
{
    if (gate_db == gate_db_ && sensitivity == sensitivity_) return;
    gate_db_ = gate_db;
    sensitivity_ = sensitivity;
    level_.set_gate_db(gate_db);
    reset();
}

bool Detector::feed(const int16_t* pcm, size_t count)
{
    scores_ = {};
    if (!ready_ || !pcm) return false;
    while (count--) {
        real_[samples_] = *pcm++ * window_[samples_];
        if (++samples_ != kFrame) continue;
        samples_ = 0;
        float score;
        if (!(cnn_ ? cnn_step(score) : rbf_step(score))) continue;
        // The CNN was calibrated on clean clips. Allow weaker pairs when the
        // microphone noise filter is active. Transcription checks the phrase.
        const float threshold = cnn_ ? wake_activation::cutoff(model_.threshold, noise_.active(), sensitivity_)
                                     : model_.threshold;
        const bool hit = score >= threshold;
        scores_.consider({previous_score_valid_, noise_.active(), previous_score_, score, previous_cutoff_, threshold});
        previous_score_valid_ = true;
        previous_score_ = score;
        previous_cutoff_ = threshold;
#ifdef ESP_PLATFORM
        if (esp_timer_get_time() < 1200LL * 1000000) {
            ESP_LOGI("WakeMeasure", "score=%d cutoff=%d filtered=%d hit=%d",
                     static_cast<int>(score * 100), static_cast<int>(threshold * 100),
                     int(noise_.active()), int(hit && previous_hit_));
        }
#endif
        if (hit && previous_hit_) {
            const auto best = scores_;
            reset();
            scores_ = best;
            return true;
        }
        previous_hit_ = hit;
    }
    return false;
}

}  // namespace local_wake
