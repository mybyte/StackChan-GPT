// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

struct OpenaiConfig_t;

namespace openai_speech {

struct Request {
    std::string url;
    std::string body;
    bool use_api_key = false;
};

bool make_request(const OpenaiConfig_t& cfg, const std::string& reply, Request& request);

// Fill one playback frame at a time. HTTP reads may split a 16-bit sample
// and the final chunk can be shorter than a frame.
template <class Read, class Push>
bool pump_pcm(size_t frame_samples, Read read, Push push)
{
    const size_t frame_bytes = frame_samples * sizeof(int16_t);
    std::vector<int16_t> pcm(frame_samples);
    size_t used = 0;
    for (;;) {
        int n = read(reinterpret_cast<char*>(pcm.data()) + used, frame_bytes - used);
        if (n < 0) return false;
        if (n == 0) {
            if (used % sizeof(int16_t)) return false;  // Truncated PCM16 sample.
            pcm.resize(used / sizeof(int16_t));
            return pcm.empty() || push(std::move(pcm));
        }
        used += n;
        if (used == frame_bytes) {
            if (!push(std::move(pcm))) return false;
            pcm.resize(frame_samples);
            used = 0;
        }
    }
}

}  // namespace openai_speech
