// SPDX-License-Identifier: MIT
#include "hal_openai.h"
#include "openai_speech.h"

#include <cJSON.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>

namespace {
#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << "Failed line " << __LINE__ << ": " #condition "\n"; std::exit(1); \
} } while (false)

void full_reply()
{
    OpenaiConfig_t cfg;
    cfg.baseUrl = "https://chat.example.test/v1";
    cfg.ttsBaseUrl = "https://speech.example.test:9443/v1";
    cfg.ttsModel = "test-tts";
    cfg.ttsVoice = "nova";
    const std::string reply =
        "Oh! Dr. Smith said, \"Guten Morgen!\" The next sentence belongs to the same reply.\n"
        "Keep the entire paragraph together, including the punctuation and line break. "
        "This answer also crosses both of the previous byte limits, so the very last words must stay in the same input. Grüße!";
    openai_speech::Request request;
    CHECK(openai_speech::make_request(cfg, reply, request));
    CHECK(request.url == "https://speech.example.test:9443/v1/audio/speech" && !request.use_api_key);
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> json(cJSON_ParseWithOpts(request.body.c_str(), nullptr, true), cJSON_Delete);
    CHECK(json && cJSON_IsObject(json.get()));
    auto field = [&](const char* key) {
        auto* item = cJSON_GetObjectItemCaseSensitive(json.get(), key);
        CHECK(cJSON_IsString(item));
        return std::string(item->valuestring);
    };
    CHECK(field("input") == reply);
    CHECK(field("model") == "test-tts" && field("voice") == "nova");
    CHECK(field("response_format") == "pcm" && field("stream_format") == "audio");

    cfg.ttsBaseUrl.clear();
    cfg.ttsModel = "tts-1";
    cfg.ttsVoice = "marin";
    CHECK(openai_speech::make_request(cfg, reply, request));
    CHECK(request.url == "https://chat.example.test/v1/audio/speech" && request.use_api_key);
    json.reset(cJSON_Parse(request.body.c_str()));
    CHECK(field("input") == reply && field("model") == "gpt-4o-mini-tts");
    CHECK(!openai_speech::make_request(cfg, "", request));
}

void streaming_playback()
{
    constexpr size_t frame_samples = 24000 * 60 / 1000;
    constexpr size_t frame_bytes = frame_samples * sizeof(int16_t);
    // Transport fixture with unaligned reads and a short final frame.
    std::string bytes;
    while (bytes.size() < 5 * frame_bytes + 32) bytes += "0123456789abcdef";
    size_t cursor = 0, frames = 0;
    bool eof = false;
    std::string output;
    auto read = [&](char* data, size_t capacity) {
        if (cursor >= 2 * frame_bytes) CHECK(frames >= 2);  // Can play before any more data arrives.
        size_t n = std::min({capacity, size_t(571), bytes.size() - cursor});
        std::memcpy(data, bytes.data() + cursor, n);
        cursor += n;
        eof = n == 0;
        return static_cast<int>(n);
    };
    auto push = [&](std::vector<int16_t>&& frame) {
        ++frames;
        if (frames <= 5) CHECK(!eof && frame.size() == frame_samples && cursor == frames * frame_bytes);
        else CHECK(eof && frame.size() == 16);
        output.append(reinterpret_cast<const char*>(frame.data()), frame.size() * sizeof(int16_t));
        return true;
    };
    CHECK(openai_speech::pump_pcm(frame_samples, read, push));
    CHECK(frames == 6 && output == bytes);
    cursor = 0;
    CHECK(!openai_speech::pump_pcm(frame_samples, read, [](auto&&) { return false; }));
    CHECK(cursor == frame_bytes);  // Cancellation stops the HTTP reader immediately.
    CHECK(!openai_speech::pump_pcm(frame_samples, [](char*, size_t) { return -1; }, push));
    int last_byte = 1;
    CHECK(!openai_speech::pump_pcm(frame_samples, [&](char*, size_t) { return last_byte-- ? 1 : 0; }, push));
}
}  // namespace

int main()
{
    full_reply();
    streaming_playback();
}
