/* SPDX-License-Identifier: MIT */
#include "hal/backup_codec.h"

#include <cJSON.h>
#include <psa/crypto.h>
#include <cstdlib>
#include <memory>

namespace {
using namespace hal_sd_backup;
using backup_cipher::Key;

void check(bool result)
{
    if (!result) std::abort();
}

void reject(const std::string& json, const Key& key)
{
    Backup_t output;
    output.wifi.push_back({"stale", "stale"});
    output.openai.apiKey = "stale";
    output.identity = std::make_unique<admin::Identity>();
    check(decode(json, key, output) == Format::Invalid);
    check(same_settings(output, Backup_t{}));
}

std::string field(const cJSON* object, const char* name)
{
    const auto* value = cJSON_GetObjectItemCaseSensitive(object, name);
    check(cJSON_IsString(value));
    return value->valuestring;
}

std::string replace(std::string json, const std::string& from, const std::string& to)
{
    const auto pos = json.find(from);
    check(pos != json.npos);
    json.replace(pos, from.size(), to);
    return json;
}

void round_trip(const Key& key)
{
    Backup_t source, decoded;
    source.wifi = {{"Test WLAN", "first-fixture"}, {"Second WLAN", "second-fixture"}, {"Open WLAN", ""}};
    source.activation = R"({"version":1,"credential":"wake-only-fixture","custom":true})";
    source.openai = {"api-fixture", "https://example.test/v1", "chat", "asr", "speech", "voice",
                     "Line 1\nLine 2", "hello", "https://speech-fixture.test/v1",
                     "4000", "12"};
    source.identity = std::make_unique<admin::Identity>();
    check(source.identity->generate({192, 0, 2, 1}));
    std::string json, again, before, after;
    check(source.identity->validate(before));
    check(encode(source, key, json) && encode(source, key, again));
    check(json != again);
    check(json.find("fixture") == json.npos);
    check(decode(json, key, decoded) == Format::Encrypted);
    check(same_settings(source, decoded));
    check(decoded.openai.compactTokens == "4000" && decoded.openai.idleMinutes == "12");
    check(decoded.identity && decoded.identity->validate(after) && before == after);

    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_Parse(json.c_str()), cJSON_Delete);
    check(root != nullptr);
    auto* wifi = cJSON_GetObjectItemCaseSensitive(root.get(), "wifi");
    auto* ai = cJSON_GetObjectItemCaseSensitive(root.get(), "openai");
    auto* tls = cJSON_GetObjectItemCaseSensitive(root.get(), "https");
    check(cJSON_GetArraySize(wifi) == 3);
    for (int i = 0; i < 3; ++i) {
        auto* network = cJSON_GetArrayItem(wifi, i);
        check(field(network, "ssid") == source.wifi[i].ssid);
        check(field(network, "password").substr(0, 7) == "enc:v1:");
    }
    check(field(ai, "base_url") == source.openai.baseUrl);
    check(field(ai, "chat_model") == source.openai.chatModel);
    check(field(ai, "sys_prompt") == source.openai.legacySystemPrompt);
    check(field(ai, "api_key").substr(0, 7) == "enc:v1:");
    check(field(tls, "certificate").substr(0, 7) == "enc:v1:");
    check(field(tls, "private_key").substr(0, 7) == "enc:v1:");

    // Non-sensitive settings remain editable. Destinations and field contexts do not.
    check(decode(replace(json, "\"chat\"", "\"other\""), key, decoded) == Format::Encrypted);
    check(decoded.openai.chatModel == "other" && !same_settings(source, decoded));
    reject(json, Key{});
    reject(replace(json, "example.test", "other.test"), key);
    reject(replace(json, "Test WLAN", "Different WLAN"), key);
    reject(replace(json, field(cJSON_GetArrayItem(wifi, 1), "password"),
                   field(cJSON_GetArrayItem(wifi, 0), "password")), key);
    reject(replace(json, field(tls, "private_key"), field(tls, "certificate")), key);
    reject(replace(json, field(ai, "api_key"), "unencrypted"), key);
    reject(replace(json, field(ai, "tts_base_url"), "https://other.test/v1"), key);
    reject(replace(json, "\"api_key\"", "\"missing\""), key);
    reject(replace(json, "\"api_key\"", "\"api_key\":\"duplicate\",\"api_key\""), key);
    reject(json + "junk", key);
    reject(json + '\0', key);
    cJSON_DeleteItemFromObjectCaseSensitive(root.get(), "https");
    std::unique_ptr<char, decltype(&cJSON_free)> stripped(cJSON_PrintUnformatted(root.get()), cJSON_free);
    check(stripped && *stripped);
    reject(stripped.get(), key);

    source.identity->key_len = 0;
    check(!encode(source, key, json) && json.empty());
}

void empty_and_legacy(const Key& key)
{
    Backup_t empty, loaded, restored;
    std::string json;
    check(encode(empty, key, json));
    check(decode(json, key, loaded) == Format::Encrypted && same_settings(empty, loaded));
    reject(json, Key{});
    reject("", key);
    reject(R"({"version":3,"wifi":[],"openai":{}})", key);
    reject(R"({"version":2,"wifi":[],"openai":{}})", key);
    reject(R"({"version":1,"wifi":[],"openai":{"api_key":"enc:v1:bad"}})", key);
    reject(R"({"version":1,"wifi":[{"ssid":"x","password":"enc:v1:bad"}],"openai":{}})", key);
    reject(R"({"version":1,"wifi":[],"openai":{},"https":{}})", key);

    const std::string legacy = R"({"version":1,"wifi":[{"ssid":"lab","password":"old-fixture"},{"ssid":"open"}],
                                   "openai":{"api_key":"api-fixture","tts_voice":"voice"}})";
    check(decode(legacy, key, loaded) == Format::Legacy);
    check(loaded.wifi.size() == 2 && loaded.wifi[0].password == "old-fixture" && loaded.wifi[1].password.empty());
    check(loaded.openai.apiKey == "api-fixture" && loaded.openai.ttsVoice == "voice");
    check(encode(loaded, key, json) && json.find("fixture") == json.npos);
    check(decode(json, key, restored) == Format::Encrypted && same_settings(loaded, restored));
    loaded.wifi[0].ssid.clear();
    check(!encode(loaded, key, json) && json.empty());
}
}  // namespace

int main()
{
    check(psa_crypto_init() == PSA_SUCCESS);
    backup_cipher::Key key{};
    key.front() = 1;
    empty_and_legacy(key);
    round_trip(key);
}
