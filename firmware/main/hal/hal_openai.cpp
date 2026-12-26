/*
 * SPDX-FileCopyrightText: 2026 StackChan-GPT Contributors
 *
 * SPDX-License-Identifier: MIT
 */
#include "hal_openai.h"
#include "openai_conversation.h"
#include "admin_pages.h"
#include "admin_server.h"
#include "tls_endpoint.h"
#include "hal.h"
#include "hal_sd_backup.h"
#include "board/hal_bridge.h"
#include "local_wake.h"
#include "wake_leds.h"
#include "wake_activation.h"
#include "prompt_store.h"
#include "recap_store.h"
#include <openai_config.h>
#include <board.h>
#include <settings.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <nvs.h>
#include <ssid_manager.h>
#include <mooncake_log.h>
#include <stackchan/stackchan.h>
#include <cJSON.h>
#include <atomic>
#include <cmath>
#include <mutex>
#include <algorithm>

static const std::string_view _tag    = "HAL-OpenAI";
static const std::string_view _nvs_ns = "openai";

static std::mutex _config_mutex;
static std::mutex _web_search_mutex;
static std::string _last_web_search = R"({"ok":false,"error":"No web search yet since startup."})";
static std::atomic<bool> _custom_led_active{false};
static std::atomic<bool> _thinking_led_active{false};
static std::atomic<uint32_t> _last_voice_playback_ms{0};
static std::atomic<int> _conversation_turns{0};
static std::atomic<int> _context_tokens{0};

namespace hal_openai {

void set_last_web_search(const std::string& result)
{
    std::lock_guard<std::mutex> lock(_web_search_mutex);
    _last_web_search = result.size() <= 96000 ? result :
        R"({"ok":false,"error":"Search result too large to display."})";
}

static std::string trim_trailing_slash(std::string url)
{
    while (!url.empty() && url.back() == '/') {
        url.pop_back();
    }
    return url;
}

static std::string trim_whitespace(std::string s)
{
    size_t first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    size_t last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

static std::string sanitize_api_key(std::string s)
{
    s = trim_whitespace(std::move(s));
    while (!s.empty() && (s.front() == '"' || s.front() == '\'')) {
        s.erase(s.begin());
    }
    while (!s.empty() && (s.back() == '"' || s.back() == '\'')) {
        s.pop_back();
    }
    s = trim_whitespace(std::move(s));
    // Strip accidental prefix (e.g. "Bearer " or a pasted terminal prompt/path before "sk-")
    size_t sk_pos = s.find("sk-");
    if (sk_pos != std::string::npos && sk_pos > 0) {
        s.erase(0, sk_pos);
    }
    size_t end_pos = s.find_first_of(" \t\r\n\"'");
    if (end_pos != std::string::npos) {
        s.erase(end_pos);
    }
    return s;
}

OpenaiConfig_t get_config()
{
    std::lock_guard<std::mutex> lock(_config_mutex);
    Settings settings(_nvs_ns.data(), false);

    OpenaiConfig_t cfg;
    cfg.apiKey       = settings.GetString("api_key", OPENAI_API_KEY_DEFAULT);
    cfg.baseUrl      = settings.GetString("base_url", OPENAI_BASE_URL_DEFAULT);
    cfg.chatModel    = settings.GetString("chat_model", OPENAI_CHAT_MODEL_DEFAULT);
    cfg.sttModel     = settings.GetString("stt_model", OPENAI_STT_MODEL_DEFAULT);
    cfg.ttsModel     = settings.GetString("tts_model", OPENAI_TTS_MODEL_DEFAULT);
    cfg.ttsVoice     = settings.GetString("tts_voice", OPENAI_TTS_VOICE_DEFAULT);
    cfg.ttsBaseUrl   = settings.GetString("tts_base_url", "");
    cfg.compactTokens = settings.GetString("compact_tokens", "");
    cfg.idleMinutes   = settings.GetString("idle_minutes", "");
    cfg.wakeWord     = settings.GetString("wake_word", "StackChan");

    if (cfg.apiKey.empty() && std::string_view(OPENAI_API_KEY_DEFAULT).size() > 0) {
        cfg.apiKey = OPENAI_API_KEY_DEFAULT;
    }
    if (cfg.baseUrl.empty()) {
        cfg.baseUrl = OPENAI_BASE_URL_DEFAULT;
    }
    if (cfg.chatModel.empty()) {
        cfg.chatModel = OPENAI_CHAT_MODEL_DEFAULT;
    }
    if (cfg.chatModel == "gpt5.5") {
        cfg.chatModel = "gpt-5.5";
    }
    if (cfg.sttModel.empty()) {
        cfg.sttModel = OPENAI_STT_MODEL_DEFAULT;
    }
    if (cfg.ttsModel.empty()) {
        cfg.ttsModel = OPENAI_TTS_MODEL_DEFAULT;
    }
    if (cfg.ttsVoice.empty()) {
        cfg.ttsVoice = OPENAI_TTS_VOICE_DEFAULT;
    }
    if (cfg.wakeWord.empty()) {
        cfg.wakeWord = "StackChan";
    }

    cfg.apiKey = sanitize_api_key(cfg.apiKey);
    cfg.baseUrl = trim_trailing_slash(cfg.baseUrl);
    return cfg;
}

OpenaiConfig_t get_stored_config()
{
    std::lock_guard<std::mutex> lock(_config_mutex);
    Settings settings(_nvs_ns.data(), false);

    OpenaiConfig_t cfg;
    cfg.apiKey       = sanitize_api_key(settings.GetString("api_key", ""));
    cfg.baseUrl      = settings.GetString("base_url", "");
    cfg.chatModel    = settings.GetString("chat_model", "");
    cfg.sttModel     = settings.GetString("stt_model", "");
    cfg.ttsModel     = settings.GetString("tts_model", "");
    cfg.ttsVoice     = settings.GetString("tts_voice", "");
    cfg.ttsBaseUrl   = settings.GetString("tts_base_url", "");
    cfg.compactTokens = settings.GetString("compact_tokens", "");
    cfg.idleMinutes   = settings.GetString("idle_minutes", "");
    cfg.wakeWord     = settings.GetString("wake_word", "");
    return cfg;
}

// Fills only the NVS keys that are currently unset, so newer local edits always win.
static bool restore_missing_config(const OpenaiConfig_t& backup)
{
    const OpenaiConfig_t stored = get_stored_config();
    std::lock_guard<std::mutex> lock(_config_mutex);
    Settings settings(_nvs_ns.data(), true);

    bool restored     = false;
    auto restore_once = [&](const char* key, const std::string& current, const std::string& saved) {
        if (current.empty() && !saved.empty()) {
            settings.SetString(key, saved);
            restored = true;
        }
    };
    // Keep each credential paired with its authenticated destination. Never
    // apply a card's URL to an existing key or move its key to a different URL.
    if (stored.apiKey.empty() && (stored.baseUrl.empty() || stored.baseUrl == backup.baseUrl)) {
        restore_once("base_url", stored.baseUrl, backup.baseUrl);
        restore_once("api_key", stored.apiKey, sanitize_api_key(backup.apiKey));
    }
    restore_once("chat_model", stored.chatModel, backup.chatModel);
    restore_once("stt_model", stored.sttModel, backup.sttModel);
    restore_once("tts_model", stored.ttsModel, backup.ttsModel);
    restore_once("tts_voice", stored.ttsVoice, backup.ttsVoice);
    restore_once("compact_tokens", stored.compactTokens, backup.compactTokens);
    restore_once("idle_minutes", stored.idleMinutes, backup.idleMinutes);
    if (tls_endpoint::valid_base_url(backup.ttsBaseUrl)) {
        restore_once("tts_base_url", stored.ttsBaseUrl, backup.ttsBaseUrl);
    }
    if (stored.wakeWord.empty() && !backup.wakeWord.empty()) {
        settings.SetString("wake_word", backup.wakeWord);
        Settings sc_settings("stackchan", true);
        sc_settings.SetString("device_name", backup.wakeWord);
        restored = true;
    }
    return restored;
}

// Erase only after a verified migration or an explicit replacement on the card.
static void retire_legacy_prompt()
{
    std::lock_guard<std::mutex> lock(_config_mutex);
    nvs_handle_t handle;
    if (nvs_open(_nvs_ns.data(), NVS_READWRITE, &handle) != ESP_OK) return;
    auto result = nvs_erase_key(handle, "sys_prompt");
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
    if (result != ESP_OK && result != ESP_ERR_NVS_NOT_FOUND) {
        mclog::tagWarn(_tag, "Could not remove the legacy system prompt from NVS");
    }
}

static size_t prompt_read_budget()
{
    // Reserve room for JSON escaping, serialization, audio and TLS.
    return std::min(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) / 4,
                    heap_caps_get_free_size(MALLOC_CAP_8BIT) / 10);
}

bool load_system_prompt(std::string& text, std::string& error)
{
    using prompt_store::Status;
    Status status = Status::Unavailable;
    hal_bridge::board_sd_card_session([&](const char* mount) {
        status = prompt_store::read(mount, text, prompt_read_budget());
    });
    if (status == Status::Ready) return true;
    if (status == Status::Missing || status == Status::Unavailable) {
        text = OPENAI_SYSTEM_PROMPT_DEFAULT;
        return true;
    }
    error = status == Status::TooLarge ? "Not enough memory for the SD system prompt. Shorten it in the portal."
                                       : "Cannot read system_prompt.txt. Check the SD card and UTF-8 text.";
    return false;
}

static void restore_from_sd_card()
{
    const auto old_prompt = Settings(_nvs_ns.data(), false).GetString("sys_prompt");
    const auto result = hal_sd_backup::load(old_prompt);
    if (!old_prompt.empty() && result.promptMigrated) retire_legacy_prompt();
    if (!result.cardPresent) {
        return;
    }

    if (result.hasBackup) {
        wake_activation::restore_settings(result.backup.activation);
        auto& ssid_mgr = SsidManager::GetInstance();
        // Only repopulate an empty list (post full-flash) so networks removed on
        // the device are not resurrected from a stale backup.
        if (ssid_mgr.GetSsidList().empty() && !result.backup.wifi.empty()) {
            // AddSsid prepends, so add in reverse to keep the saved priority order.
            for (auto it = result.backup.wifi.rbegin(); it != result.backup.wifi.rend(); ++it) {
                ssid_mgr.AddSsid(it->ssid, it->password);
            }
            mclog::tagInfo(_tag, "Restored {} Wi-Fi network(s) from SD card", result.backup.wifi.size());
        }
        if (restore_missing_config(result.backup.openai)) {
            mclog::tagInfo(_tag, "Restored OpenAI settings from SD card");
        }
    }

    // Create or refresh the backup now that a card is known to be present.
    hal_sd_backup::request_save();
}

void set_config(const OpenaiConfig_t& config)
{
    std::lock_guard<std::mutex> lock(_config_mutex);
    Settings settings(_nvs_ns.data(), true);

    std::string clean_key = sanitize_api_key(config.apiKey);
    if (!clean_key.empty()) {
        settings.SetString("api_key", clean_key);
    }
    if (!config.baseUrl.empty()) {
        settings.SetString("base_url", trim_trailing_slash(config.baseUrl));
    }
    if (!config.chatModel.empty()) {
        std::string model = (config.chatModel == "gpt5.5") ? std::string("gpt-5.5") : config.chatModel;
        settings.SetString("chat_model", model);
    }
    if (!config.sttModel.empty()) {
        settings.SetString("stt_model", config.sttModel);
    }
    if (!config.ttsModel.empty()) {
        settings.SetString("tts_model", config.ttsModel);
    }
    if (!config.ttsVoice.empty()) {
        settings.SetString("tts_voice", config.ttsVoice);
    }
    settings.SetString("tts_base_url", trim_trailing_slash(config.ttsBaseUrl));
    settings.SetString("compact_tokens", config.compactTokens);  // Blank restores the default.
    settings.SetString("idle_minutes", config.idleMinutes);
    std::string clean_wake = trim_whitespace(config.wakeWord);
    if (!clean_wake.empty()) {
        settings.SetString("wake_word", clean_wake);
    }

    mclog::tagInfo(_tag, "OpenAI config saved (name={}, model={}, voice={})",
                   clean_wake.empty() ? "StackChan" : clean_wake, config.chatModel, config.ttsVoice);
    hal_sd_backup::request_save();
}

std::string get_wake_word()
{
    return get_config().wakeWord;
}

void set_wake_word(std::string_view wake_word)
{
    std::string clean = trim_whitespace(std::string(wake_word));
    if (clean.empty()) {
        clean = "StackChan";
    }
    {
        std::lock_guard<std::mutex> lock(_config_mutex);
        Settings settings(_nvs_ns.data(), true);
        settings.SetString("wake_word", clean);
    }
    // Also save as device_name in stackchan namespace for consistency
    {
        Settings sc_settings("stackchan", true);
        sc_settings.SetString("device_name", clean);
    }
    mclog::tagInfo(_tag, "Device name set to: {}", clean);
    hal_sd_backup::request_save();
}

bool has_api_key()
{
    auto cfg = get_config();
    return !cfg.apiKey.empty() && cfg.apiKey != "your_openai_api_key";
}

openai_identity::Conversations& conversations()
{
    static openai_identity::Conversations open([] {
        std::array<uint8_t, 16> random{};
        esp_fill_random(random.data(), random.size());
        return openai_identity::uuid_v4(random);
    });
    return open;
}

openai_identity::Headers identity_headers()
{
    return identity_headers(conversations().Current(esp_timer_get_time()));
}

openai_identity::Headers identity_headers(const openai_identity::Ids& ids)
{
    return openai_identity::headers(Board::GetInstance().GetUuid(), ids);
}

std::string mask_api_key(std::string_view key)
{
    if (key.empty()) {
        return "Not Configured";
    }
    if (key.size() <= 10) {
        return "Configured (***)";
    }
    return std::string(key.substr(0, 6)) + "..." + std::string(key.substr(key.size() - 4));
}

void apply_boot_defaults()
{
    wake_activation::initialize();
    {
        std::lock_guard<std::mutex> lock(_config_mutex);
        Settings ro_settings(_nvs_ns.data(), false);
        std::string raw_key   = ro_settings.GetString("api_key", "");
        std::string clean_key = sanitize_api_key(raw_key);
        if (!raw_key.empty() && clean_key != raw_key) {
            Settings rw_settings(_nvs_ns.data(), true);
            rw_settings.SetString("api_key", clean_key);
            mclog::tagInfo(_tag, "Sanitized stored OpenAI API key in NVS");
        }
    }
    restore_from_sd_card();

    std::string default_ssid(OPENAI_WIFI_SSID_DEFAULT);
    std::string default_pass(OPENAI_WIFI_PASSWORD_DEFAULT);
    if (!default_ssid.empty()) {
        auto& ssid_mgr = SsidManager::GetInstance();
        auto list      = ssid_mgr.GetSsidList();
        bool found     = false;
        for (const auto& item : list) {
            if (item.ssid == default_ssid) {
                found = true;
                break;
            }
        }
        if (!found) {
            mclog::tagInfo(_tag, "Adding default Wi-Fi SSID from openai_config.h: {}", default_ssid);
            ssid_mgr.AddSsid(default_ssid, default_pass);
        }
    }

    if (!SsidManager::GetInstance().GetSsidList().empty() || has_api_key()) {
        Settings app_settings("app_config", true);
        if (!app_settings.GetBool("is_configed", false)) {
            app_settings.SetBool("is_configed", true);
            mclog::tagInfo(_tag, "Marked device as configured (bypassing original server sign-in)");
        }
    }
}

void set_custom_led_active(bool active)
{
    _custom_led_active.store(active);
}

bool is_custom_led_active()
{
    return _custom_led_active.load();
}

void set_thinking_led_active(bool active)
{
    _thinking_led_active.store(active);
}

bool is_thinking_led_active()
{
    return _thinking_led_active.load();
}

void update_status_leds()
{
    const bool thinking = _thinking_led_active.load();
    const bool custom = _custom_led_active.load();
    const auto now = GetHAL().millis();
    static auto previous = wake_leds::Stage::Off;
    const auto stage = wake_leds::stage(now, hal_bridge::is_xiaozhi_idle(), thinking || custom);
    if (stage != previous) {
        previous = stage;
        switch (stage) {
            case wake_leds::Stage::Speech:   GetHAL().setRgbOverlay(160, 128, 0); break;
            case wake_leds::Stage::Checking: GetHAL().setRgbOverlay(112, 0, 168); break;
            case wake_leds::Stage::Off:      GetHAL().setRgbOverlay(0, 0, 0); break;
        }
        if (now < 1200000 && stage != wake_leds::Stage::Off) {
            ESP_LOGI("WakeLED", "%s", stage == wake_leds::Stage::Speech ? "yellow" : "purple");
        }
    }
    if (!thinking || custom) return;

    // 20 BPM (3000 ms per cycle) smooth cosine breathing wave:
    //   0..1500 ms    : gradual cosine rise from soft blue (8) up to peak blue (160)
    //   1500..3000 ms : gradual cosine fall from peak blue (160) back to soft blue (8)
    constexpr uint32_t kCycleMs = 3000;
    const uint32_t phase        = now % kCycleMs;
    const float angle           = (static_cast<float>(phase) / static_cast<float>(kCycleMs)) * 6.2831853f;
    const float wave            = 0.5f * (1.0f - std::cos(angle));  // Smooth 0.0 -> 1.0 -> 0.0
    const uint8_t blue          = static_cast<uint8_t>(8.0f + wave * 152.0f);
    const uint8_t green         = static_cast<uint8_t>(1.0f + wave * 24.0f);

    GetHAL().showRgbColor(0, green, blue);
}

void notify_voice_playback_frame()
{
    _last_voice_playback_ms.store(GetHAL().millis());
}

bool is_voice_playback_active()
{
    const uint32_t last = _last_voice_playback_ms.load();
    if (last == 0) {
        return false;
    }
    return (GetHAL().millis() - last) <= 220;
}

static esp_err_t handle_get_root(httpd_req_t* req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, kWebPortalHtml.data(), HTTPD_RESP_USE_STRLEN);
}

static esp_err_t handle_get_web_search(httpd_req_t* req)
{
    std::lock_guard<std::mutex> lock(_web_search_mutex);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, _last_web_search.c_str(), _last_web_search.size());
}

static esp_err_t handle_get_web_search_page(httpd_req_t* req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, kWebSearchHtml, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t prompt_error(httpd_req_t* req, prompt_store::Status status)
{
    using prompt_store::Status;
    httpd_resp_set_type(req, "application/json");
    if (status == Status::Invalid) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, R"({"ok":false,"message":"Use nonempty UTF-8 text without control characters."})");
    }
    httpd_resp_set_status(req, "503 Service Unavailable");
    if (status == Status::Unavailable) {
        return httpd_resp_sendstr(req, R"({"ok":false,"message":"Cannot mount microSD. Insert a writable card and retry."})");
    }
    return httpd_resp_sendstr(req, R"({"ok":false,"message":"Prompt transfer failed. Check the microSD card and retry."})");
}

static esp_err_t handle_prompt(httpd_req_t* req)
{
    using prompt_store::Status;
    const bool upload = req->method == HTTP_POST;
    bool started = false;
    Status status = Status::Unavailable;
    // The SD slot shares pins with the display. Bound network waits while mounted.
    hal_bridge::board_sd_card_session([&](const char* mount) {
        const auto deadline = esp_timer_get_time() + 15'000'000;
        auto expired = [deadline] { return esp_timer_get_time() >= deadline; };
        if (upload) {
            status = prompt_store::write_stream(mount, req->content_len, [&](char* data, size_t count) {
                return httpd_req_recv(req, data, count);
            }, expired);
        } else {
            status = prompt_store::read_stream(mount, [&](const char* data, size_t count) {
                if (!started) {
                    httpd_resp_set_type(req, "text/plain; charset=utf-8");
                    httpd_resp_set_hdr(req, "X-Prompt-Source", "sd");
                    started = true;
                }
                return httpd_resp_send_chunk(req, data, count) == ESP_OK;
            }, expired);
        }
    });
    if (started) return status == Status::Ready ? httpd_resp_send_chunk(req, nullptr, 0) : ESP_FAIL;
    if (!upload && (status == Status::Unavailable || status == Status::Missing)) {
        httpd_resp_set_type(req, "text/plain; charset=utf-8");
        httpd_resp_set_hdr(req, "X-Prompt-Source", status == Status::Missing ? "default" : "no-card");
        return httpd_resp_sendstr(req, OPENAI_SYSTEM_PROMPT_DEFAULT);
    }
    if (status != Status::Ready) return prompt_error(req, status);
    retire_legacy_prompt();
    httpd_resp_set_type(req, "application/json");
    if (req->content_len > prompt_read_budget()) {
        return httpd_resp_sendstr(req, R"({"ok":true,"message":"Saved to microSD. This prompt exceeds the currently available memory for a conversation."})");
    }
    return httpd_resp_sendstr(req, R"({"ok":true,"message":"System prompt saved to microSD."})");
}

void set_conversation_stats(int turns, int context_tokens)
{
    _conversation_turns = turns;
    _context_tokens     = context_tokens;
}

// False without a usable card. Only reads under the SD session, which stalls the display.
static bool read_recaps(std::vector<recap_store::Recap>& recaps)
{
    bool read       = false;
    const auto* key = hal_sd_backup::card_key();
    hal_bridge::board_sd_card_session(
        [&](const char* mount) { read = key && recap_store::load(mount, *key, recaps); });
    return read;
}

static esp_err_t handle_get_conversation(httpd_req_t* req)
{
    const auto cfg = get_config();
    std::vector<recap_store::Recap> recaps;
    const bool card = read_recaps(recaps);
    cJSON* root     = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "turns", _conversation_turns.load());
    cJSON_AddNumberToObject(root, "contextTokens", _context_tokens.load());
    cJSON_AddNumberToObject(root, "compactTokens",
                            openai_conversation::limits(cfg.compactTokens, cfg.idleMinutes).compact_tokens);
    cJSON_AddBoolToObject(root, "recapsEnabled", hal_sd_backup::card_key() != nullptr);
    if (card) {
        cJSON_AddNumberToObject(root, "recaps", recaps.size());
    } else {
        cJSON_AddNullToObject(root, "recaps");
    }
    char* json_str = cJSON_PrintUnformatted(root);
    httpd_resp_set_type(req, "application/json");
    esp_err_t err = httpd_resp_send(req, json_str ? json_str : "{}", HTTPD_RESP_USE_STRLEN);
    if (json_str) cJSON_free(json_str);
    cJSON_Delete(root);
    return err;
}

static esp_err_t handle_get_recaps(httpd_req_t* req)
{
    std::vector<recap_store::Recap> recaps;
    if (!read_recaps(recaps)) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, R"({"ok":false,"message":"Cannot read the recaps. Check the microSD card."})");
    }
    const auto text = recap_store::export_text(recaps);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"stackchan-recaps.txt\"");
    return httpd_resp_send(req, text.data(), text.size());
}

static esp_err_t handle_get_config(httpd_req_t* req)
{
    auto cfg    = get_config();
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "hasKey", has_api_key());
    cJSON_AddStringToObject(root, "wakeWord", cfg.wakeWord.c_str());
    cJSON_AddStringToObject(root, "localWakeWord", local_wake::status().c_str());
    cJSON_AddBoolToObject(root, "canUploadWakeWord", local_wake::supported());
    cJSON_AddStringToObject(root, "baseUrl", cfg.baseUrl.c_str());
    cJSON_AddStringToObject(root, "chatModel", cfg.chatModel.c_str());
    cJSON_AddStringToObject(root, "sttModel", cfg.sttModel.c_str());
    cJSON_AddStringToObject(root, "ttsModel", cfg.ttsModel.c_str());
    cJSON_AddStringToObject(root, "ttsVoice", cfg.ttsVoice.c_str());
    cJSON_AddStringToObject(root, "ttsBaseUrl", cfg.ttsBaseUrl.c_str());
    // Show the values in effect, defaults included.
    const auto limits = openai_conversation::limits(cfg.compactTokens, cfg.idleMinutes);
    cJSON_AddStringToObject(root, "compactTokens", std::to_string(limits.compact_tokens).c_str());
    cJSON_AddStringToObject(root, "idleMinutes", std::to_string(limits.idle_minutes).c_str());

    char* json_str = cJSON_PrintUnformatted(root);
    httpd_resp_set_type(req, "application/json");
    esp_err_t err = httpd_resp_send(req, json_str ? json_str : "{}", HTTPD_RESP_USE_STRLEN);
    if (json_str) cJSON_free(json_str);
    cJSON_Delete(root);
    return err;
}

static esp_err_t handle_post_config(httpd_req_t* req, cJSON* root)
{
    auto* speech_url = cJSON_GetObjectItem(root, "ttsBaseUrl");
    if (speech_url && (!cJSON_IsString(speech_url) ||
        (speech_url->valuestring[0] && !tls_endpoint::valid_base_url(speech_url->valuestring)))) {
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, R"({"ok":false,"message":"Enter an HTTPS speech base URL or leave it blank."})");
    }
    if (auto* url = cJSON_GetObjectItem(root, "baseUrl");
        url && (!cJSON_IsString(url) || !tls_endpoint::valid_base_url(url->valuestring))) {
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, R"({"ok":false,"message":"Enter a valid HTTPS base URL."})");
    }

    auto* compact_tokens = cJSON_GetObjectItem(root, "compactTokens");
    auto* idle_minutes   = cJSON_GetObjectItem(root, "idleMinutes");
    const auto invalid = [](const cJSON* item, int minimum, int maximum) {
        return item && (!cJSON_IsString(item) ||
                        !openai_conversation::valid_setting(item->valuestring, minimum, maximum));
    };
    if (invalid(compact_tokens, openai_conversation::kMinCompactTokens, openai_conversation::kMaxCompactTokens) ||
        invalid(idle_minutes, openai_conversation::kMinIdleMinutes, openai_conversation::kMaxIdleMinutes)) {
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, R"({"ok":false,"message":"Enter 2000 to 100000 tokens and 1 to 1440 minutes, or leave them blank."})");
    }

    // Accept short prompts from older clients, but never send them to NVS.
    if (auto* item = cJSON_GetObjectItem(root, "systemPrompt")) {
        if (!cJSON_IsString(item)) return prompt_error(req, prompt_store::Status::Invalid);
        auto status = prompt_store::Status::Unavailable;
        hal_bridge::board_sd_card_session([&](const char* mount) {
            status = prompt_store::write(mount, item->valuestring);
        });
        if (status != prompt_store::Status::Ready) return prompt_error(req, status);
        retire_legacy_prompt();
    }
    auto cfg = get_config();
    if (auto* item = cJSON_GetObjectItem(root, "wakeWord"); cJSON_IsString(item) && item->valuestring[0] != '\0') {
        cfg.wakeWord = item->valuestring;
        set_wake_word(cfg.wakeWord);
    }
    if (auto* item = cJSON_GetObjectItem(root, "apiKey"); cJSON_IsString(item) && item->valuestring[0] != '\0') {
        cfg.apiKey = item->valuestring;
    }
    if (auto* item = cJSON_GetObjectItem(root, "baseUrl"); cJSON_IsString(item) && item->valuestring[0] != '\0') {
        cfg.baseUrl = item->valuestring;
    }
    if (auto* item = cJSON_GetObjectItem(root, "chatModel"); cJSON_IsString(item) && item->valuestring[0] != '\0') {
        cfg.chatModel = item->valuestring;
    }
    if (auto* item = cJSON_GetObjectItem(root, "sttModel"); cJSON_IsString(item) && item->valuestring[0] != '\0') {
        cfg.sttModel = item->valuestring;
    }
    if (auto* item = cJSON_GetObjectItem(root, "ttsModel"); cJSON_IsString(item) && item->valuestring[0] != '\0') {
        cfg.ttsModel = item->valuestring;
    }
    if (speech_url) cfg.ttsBaseUrl = speech_url->valuestring;
    if (compact_tokens) cfg.compactTokens = compact_tokens->valuestring;
    if (idle_minutes) cfg.idleMinutes = idle_minutes->valuestring;
    if (auto* item = cJSON_GetObjectItem(root, "ttsVoice"); cJSON_IsString(item) && item->valuestring[0] != '\0') {
        cfg.ttsVoice = item->valuestring;
    }
    set_config(cfg);

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, R"({"ok":true,"message":"OpenAI settings saved."})",
                           HTTPD_RESP_USE_STRLEN);
}

static esp_err_t handle_post_test_hardware(httpd_req_t* req)
{
    {
        LvglLockGuard lock;
        auto& stackchan = GetStackChan();
        stackchan.leftNeonLight().setColor(0, 168, 120);
        stackchan.rightNeonLight().setColor(0, 120, 168);
        GetHAL().showRgbColor(0, 140, 100);
        stackchan.motion().pitchServo().moveWithSpeed(250, 300);
        stackchan.motion().yawServo().moveWithSpeed(250, 300);
    }
    GetHAL().delay(400);
    {
        LvglLockGuard lock;
        auto& stackchan = GetStackChan();
        stackchan.motion().yawServo().moveWithSpeed(-250, 300);
    }
    GetHAL().delay(400);
    {
        LvglLockGuard lock;
        auto& stackchan = GetStackChan();
        stackchan.motion().goHome(250);
    }

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, R"({"ok":true})", HTTPD_RESP_USE_STRLEN);
}

esp_err_t serve_admin_request(httpd_req_t* req, std::string_view path, cJSON* payload)
{
    if (path == "/api/activation" || path.starts_with("/api/activation/")) {
        return wake_activation::serve(req, path, payload);
    }
    if (path == "/api/system-prompt" && (req->method == HTTP_GET || req->method == HTTP_POST)) return handle_prompt(req);
    if (req->method == HTTP_GET) {
        if (path == "/") return handle_get_root(req);
        if (path == "/web-search") return handle_get_web_search_page(req);
        if (path == "/api/web-search") return handle_get_web_search(req);
        if (path == "/api/config") return handle_get_config(req);
        if (path == "/api/conversation") return handle_get_conversation(req);
        if (path == "/api/conversation/recaps") return handle_get_recaps(req);
    } else if (req->method == HTTP_POST) {
        if (path == "/api/config") return handle_post_config(req, payload);
        if (path == "/api/test_hardware") return handle_post_test_hardware(req);
    }
    return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");
}

}  // namespace hal_openai
