/* SPDX-License-Identifier: MIT */
#include "backup_codec.h"

#include <cJSON.h>
#include <mbedtls/platform_util.h>
#include <cstring>
#include <memory>

namespace hal_sd_backup {
namespace {

struct Field {
    const char* name;
    std::string OpenaiConfig_t::* member;
};
constexpr Field settings[] = {
    {"base_url", &OpenaiConfig_t::baseUrl}, {"chat_model", &OpenaiConfig_t::chatModel},
    {"stt_model", &OpenaiConfig_t::sttModel}, {"tts_model", &OpenaiConfig_t::ttsModel},
    {"tts_voice", &OpenaiConfig_t::ttsVoice}, {"sys_prompt", &OpenaiConfig_t::legacySystemPrompt},
    {"wake_word", &OpenaiConfig_t::wakeWord}, {"compact_tokens", &OpenaiConfig_t::compactTokens},
    {"idle_minutes", &OpenaiConfig_t::idleMinutes},
};

using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
using backup_cipher::Key;

bool object(const cJSON* item)
{
    if (!cJSON_IsObject(item)) return false;
    // Reject ambiguous copies of a protected field.
    for (auto* child = item->child; child; child = child->next) {
        if (cJSON_GetObjectItemCaseSensitive(item, child->string) != child) return false;
    }
    return true;
}

bool put(cJSON* obj, const char* field, const Key& key, const std::string& context, std::string_view value)
{
    std::string encoded;
    return backup_cipher::seal(key, context, value, encoded) && cJSON_AddStringToObject(obj, field, encoded.c_str());
}

bool get(const cJSON* obj, const char* field, const Key& key, const std::string& context, std::string& value)
{
    const auto* item = cJSON_GetObjectItemCaseSensitive(obj, field);
    return cJSON_IsString(item) && backup_cipher::open(key, context, item->valuestring, value);
}

// Always authenticate this field, even when unset. A Wi-Fi-only card must
// establish key ownership too. Bind the API credential to its destination.
std::string api_context(const Backup_t& backup)
{
    return "v2:openai.api_key:" + std::to_string(backup.wifi.size()) +
           (backup.identity ? ":tls:" : ":no-tls:") + backup.openai.baseUrl;
}

std::string_view der(const uint8_t* bytes, size_t size)
{
    return {reinterpret_cast<const char*>(bytes), size};
}

bool read_der(const cJSON* obj, const char* name, const Key& key, uint8_t* buffer, size_t size, uint16_t& length)
{
    std::string data;
    if (!get(obj, name, key, std::string("v2:https.") + name, data)) return false;
    const bool valid = !data.empty() && data.size() <= size;
    if (valid) {
        length = data.size();
        std::memcpy(buffer + size - length, data.data(), length);
    }
    mbedtls_platform_zeroize(data.data(), data.size());
    return valid;
}

bool legacy_secret(const cJSON* obj, const char* name, std::string& out)
{
    const auto* item = cJSON_GetObjectItemCaseSensitive(obj, name);
    if (!item) return true;
    if (!cJSON_IsString(item) || std::strncmp(item->valuestring, "enc:", 4) == 0) return false;
    out = item->valuestring;
    return true;
}

} // namespace

bool same_settings(const Backup_t& a, const Backup_t& b)
{
    if (a.wifi.size() != b.wifi.size() || a.openai.apiKey != b.openai.apiKey || a.activation != b.activation ||
        a.openai.ttsBaseUrl != b.openai.ttsBaseUrl ||
        bool(a.identity) != bool(b.identity)) return false;
    for (size_t i = 0; i < a.wifi.size(); ++i) {
        if (a.wifi[i].ssid != b.wifi[i].ssid || a.wifi[i].password != b.wifi[i].password) return false;
    }
    for (const auto& field : settings) {
        if (a.openai.*field.member != b.openai.*field.member) return false;
    }
    if (!a.identity) return true;
    const auto& x = *a.identity;
    const auto& y = *b.identity;
    return der(x.certificate(), x.cert_len) == der(y.certificate(), y.cert_len) &&
           der(x.private_key(), x.key_len) == der(y.private_key(), y.key_len);
}

bool encode(const Backup_t& backup, const Key& key, std::string& json)
{
    json.clear();
    Json root(cJSON_CreateObject(), cJSON_Delete);
    if (!root || !cJSON_AddNumberToObject(root.get(), "version", 2)) return false;
    auto* wifi = cJSON_AddArrayToObject(root.get(), "wifi");
    if (!wifi) return false;
    for (const auto& cred : backup.wifi) {
        Json item(cJSON_CreateObject(), cJSON_Delete);
        if (!item || cred.ssid.empty() || !cJSON_AddStringToObject(item.get(), "ssid", cred.ssid.c_str()) ||
            !put(item.get(), "password", key, "v2:wifi.password:" + cred.ssid, cred.password) ||
            !cJSON_AddItemToArray(wifi, item.get())) return false;
        item.release();
    }

    auto* ai = cJSON_AddObjectToObject(root.get(), "openai");
    if (!ai || !put(ai, "api_key", key, api_context(backup), backup.openai.apiKey)) return false;
    // A replacement speech destination must also be authenticated before restoring it.
    if (!backup.openai.ttsBaseUrl.empty() &&
        !put(ai, "tts_base_url", key, "v2:openai.tts_base_url", backup.openai.ttsBaseUrl)) return false;
    if (!backup.activation.empty() &&
        !put(root.get(), "activation", key, "v2:wake.activation", backup.activation)) return false;
    for (const auto& field : settings) {
        const auto& value = backup.openai.*field.member;
        if (!value.empty() && !cJSON_AddStringToObject(ai, field.name, value.c_str())) return false;
    }
    if (backup.identity) {
        const auto& id = *backup.identity;
        auto* tls = cJSON_AddObjectToObject(root.get(), "https");
        if (!tls || !id.cert_len || id.cert_len > sizeof(id.cert) || !id.key_len || id.key_len > sizeof(id.key) ||
            !put(tls, "certificate", key, "v2:https.certificate", der(id.certificate(), id.cert_len)) ||
            !put(tls, "private_key", key, "v2:https.private_key", der(id.private_key(), id.key_len))) return false;
    }
    std::unique_ptr<char, decltype(&cJSON_free)> text(cJSON_Print(root.get()), cJSON_free);
    if (!text) return false;
    json = text.get();
    return true;
}

Format decode(const std::string& json, const Key& key, Backup_t& out)
{
    out = {};
    if (json.find('\0') != std::string::npos || json.find("\\u0000") != std::string::npos) return Format::Invalid;
    Json root(cJSON_ParseWithLengthOpts(json.c_str(), json.size() + 1, nullptr, true), cJSON_Delete);
    if (!object(root.get())) return Format::Invalid;
    const auto* version = cJSON_GetObjectItemCaseSensitive(root.get(), "version");
    const auto* wifi = cJSON_GetObjectItemCaseSensitive(root.get(), "wifi");
    const auto* ai = cJSON_GetObjectItemCaseSensitive(root.get(), "openai");
    const auto* tls = cJSON_GetObjectItemCaseSensitive(root.get(), "https");
    if (!cJSON_IsNumber(version) || !cJSON_IsArray(wifi) || !object(ai)) return Format::Invalid;
    const bool legacy = version->valuedouble == 1;
    if ((!legacy && version->valuedouble != 2) || (legacy && tls)) return Format::Invalid;

    Backup_t parsed;
    const cJSON* item = nullptr;
    cJSON_ArrayForEach(item, wifi) {
        const auto* ssid = cJSON_GetObjectItemCaseSensitive(item, "ssid");
        if (!object(item) || !cJSON_IsString(ssid) || !ssid->valuestring[0]) return Format::Invalid;
        auto& cred = parsed.wifi.emplace_back();
        cred.ssid = ssid->valuestring;
        if (legacy) {
            if (!legacy_secret(item, "password", cred.password)) return Format::Invalid;
        } else if (!get(item, "password", key, "v2:wifi.password:" + cred.ssid, cred.password)) return Format::Invalid;
    }
    for (const auto& field : settings) {
        const auto* value = cJSON_GetObjectItemCaseSensitive(ai, field.name);
        if (!value) continue;
        if (!cJSON_IsString(value)) return Format::Invalid;
        parsed.openai.*field.member = value->valuestring;
    }
    if (tls) {
        if (!object(tls)) return Format::Invalid;
        parsed.identity = std::make_unique<admin::Identity>();
        auto& id = *parsed.identity;
        std::string fingerprint;
        if (!read_der(tls, "certificate", key, id.cert, sizeof(id.cert), id.cert_len) ||
            !read_der(tls, "private_key", key, id.key, sizeof(id.key), id.key_len) ||
            !id.validate(fingerprint)) return Format::Invalid;
    }
    if (legacy) {
        if (!legacy_secret(ai, "api_key", parsed.openai.apiKey)) return Format::Invalid;
    } else if (!get(ai, "api_key", key, api_context(parsed), parsed.openai.apiKey)) return Format::Invalid;
    if (cJSON_GetObjectItemCaseSensitive(ai, "tts_base_url") &&
        (legacy || !get(ai, "tts_base_url", key, "v2:openai.tts_base_url", parsed.openai.ttsBaseUrl))) {
        return Format::Invalid;
    }
    if (cJSON_GetObjectItemCaseSensitive(root.get(), "activation") &&
        (legacy || !get(root.get(), "activation", key, "v2:wake.activation", parsed.activation))) {
        return Format::Invalid;
    }
    out = std::move(parsed);
    return legacy ? Format::Legacy : Format::Encrypted;
}

} // namespace hal_sd_backup
