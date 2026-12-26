/*
 * SPDX-FileCopyrightText: 2026 StackChan-GPT Contributors
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include "openai_identity.h"
#include <cstdint>
#include <string>
#include <string_view>

struct OpenaiConfig_t {
    std::string apiKey;
    std::string baseUrl;
    std::string chatModel;
    std::string sttModel;
    std::string ttsModel;
    std::string ttsVoice;
    std::string legacySystemPrompt;  // Import only, from older SD backups.
    std::string wakeWord;
    std::string ttsBaseUrl;  // Optional speech-only provider, never receives the chat credential.
    std::string compactTokens;  // Summarize the conversation at this many tokens. Blank means default.
    std::string idleMinutes;    // Quiet minutes before a new conversation. Blank means default.
};

namespace hal_openai {

OpenaiConfig_t get_config();
// Read the card once per conversation turn, never in the audio/config hot path.
bool load_system_prompt(std::string& text, std::string& error);
// Raw NVS values without compiled-in defaults; unset fields are empty.
OpenaiConfig_t get_stored_config();
void set_config(const OpenaiConfig_t& config);
std::string get_wake_word();
void set_wake_word(std::string_view wake_word);
bool has_api_key();
std::string mask_api_key(std::string_view key);

// The conversation reported to the gateway. The assistant's worker ends and continues it.
openai_identity::Conversations& conversations();
// X-Client-Id (this robot), X-Conversation-Id and, after a summary, X-Predecessor-Conversation-Id.
// Every gateway request carries them.
openai_identity::Headers identity_headers();  // For the open conversation.
openai_identity::Headers identity_headers(const openai_identity::Ids& ids);

void apply_boot_defaults();

void set_custom_led_active(bool active);
bool is_custom_led_active();

void set_thinking_led_active(bool active);
bool is_thinking_led_active();
void update_status_leds();

void notify_voice_playback_frame();
bool is_voice_playback_active();

bool start_web_config_server();
void stop_web_config_server();
bool is_web_config_server_running();
std::string get_web_config_url();
std::string web_certificate_fingerprint();
uint32_t web_setup_code();
void show_web_setup_code(bool visible);
void set_last_web_search(const std::string& result);
// The current conversation, for the portal. context_tokens is its size at the last reply.
void set_conversation_stats(int turns, int context_tokens);

}  // namespace hal_openai
