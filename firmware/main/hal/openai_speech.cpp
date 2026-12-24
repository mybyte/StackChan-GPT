// SPDX-License-Identifier: MIT
#include "openai_speech.h"
#include "hal_openai.h"

#include <cJSON.h>
#include <memory>

namespace openai_speech {

bool make_request(const OpenaiConfig_t& cfg, const std::string& reply, Request& request)
{
    if (reply.empty()) return false;
    const char* model = cfg.ttsModel.c_str();
    if (cfg.ttsModel == "tts-1" && (cfg.ttsVoice == "marin" || cfg.ttsVoice == "cedar")) {
        model = "gpt-4o-mini-tts";
    }

    // Preserve punctuation and context across the entire reply. Request raw
    // audio so the speaker can consume it without a container or a decoder.
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> json(cJSON_CreateObject(), cJSON_Delete);
    if (!json || !cJSON_AddStringToObject(json.get(), "model", model) ||
        !cJSON_AddStringToObject(json.get(), "input", reply.c_str()) ||
        !cJSON_AddStringToObject(json.get(), "voice", cfg.ttsVoice.c_str()) ||
        !cJSON_AddStringToObject(json.get(), "response_format", "pcm") ||
        !cJSON_AddStringToObject(json.get(), "stream_format", "audio")) return false;

    std::unique_ptr<char, decltype(&cJSON_free)> body(cJSON_PrintUnformatted(json.get()), cJSON_free);
    if (!body) return false;
    request.use_api_key = cfg.ttsBaseUrl.empty();
    request.url = (request.use_api_key ? cfg.baseUrl : cfg.ttsBaseUrl) + "/audio/speech";
    request.body = body.get();
    return true;
}

}  // namespace openai_speech
