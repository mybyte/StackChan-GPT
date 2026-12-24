// SPDX-License-Identifier: MIT
#pragma once

#include "wake_tuning.h"

#include <esp_http_server.h>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

struct cJSON;

namespace wake_activation {

struct Provider {
    bool custom = false;
    std::string url;
    std::string model;
    std::string key;
    bool ready() const;
};

struct Request {
    Tuning tuning;
    Provider provider;
    uint32_t model_generation = 0;
};

enum class Outcome {
    LocalMiss, LocalPass, Queued, Connecting, Connected, Uploaded, Answered, Matched, Listening,
    Busy, Cooldown, Unavailable, EmptyClip, Cancelled, Timeout, ConnectFailed, UploadFailed,
    ReadFailed, HttpError, InvalidJson, MissingText, EmptyText, Mismatch, ConnectionOk,
    Countdown, Capturing, LocalOnly,
};

void initialize();
std::string stored_settings();
void restore_settings(const std::string& encoded);
void model_changed(uint32_t fingerprint, bool supported);
LocalSettings local_settings();
void observe(Levels levels, ScorePair pair, bool hit);
Request request();
bool same_model(uint32_t generation);

uint32_t candidate();
void update(uint32_t id, Outcome outcome, int http_status = 0);
void clip_levels(uint32_t id, ClipLevels clip, bool custom);
void transcript(uint32_t id, std::string_view text);

enum class Test { None, Connection, Transcription };
bool testing();
bool test_pending(uint32_t id);
Test test_kind(uint32_t id);
bool capture_frame(const int16_t* pcm, size_t count);
std::vector<int16_t> record_test(uint32_t id, const std::function<bool()>& current);
void finish_test(uint32_t id);
void end_session();
void expire_diagnostics();

struct SettingsView {
    Tuning saved;
    Tuning effective;
    uint32_t revision;
    bool preview;
    bool tunable;
};

SettingsView settings();
bool save_room_controls(uint32_t revision, int gate_db, int sensitivity);
esp_err_t serve(httpd_req_t* req, std::string_view path, cJSON* payload);

}  // namespace wake_activation
