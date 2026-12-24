// SPDX-License-Identifier: MIT
#include "wake_activation.h"

#include "hal_openai.h"
#include "hal_sd_backup.h"
#include "local_wake.h"
#include "robot_dance.h"
#include "tls_endpoint.h"
#include "wake_leds.h"
#include <application.h>
#include <cJSON.h>
#include <esp_timer.h>
#include <nvs.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <utility>

namespace wake_activation {
namespace {

using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
constexpr size_t kHistory = 10;
constexpr size_t kCaptureSamples = 32000;
constexpr uint32_t kPreviewMs = 120000;
constexpr uint32_t kTranscriptMs = 60000;

struct Stored {
    Tuning tuning;
    uint32_t model = 0;
    Provider provider;
};
struct Attempt {
    uint32_t id = 0;
    uint32_t start = 0;
    uint32_t elapsed = 0;
    uint32_t stages = 0;
    Outcome outcome = Outcome::LocalMiss;
    bool manual = false;
    bool custom = false;
    bool speech = false;
    bool led_override = false;
    int status = 0;
    ScorePair pair;
    ClipLevels clip;
};

std::mutex mutex;
Stored saved;
Tuning preview;
uint32_t model = 0;
std::atomic<uint32_t> model_generation{0};
bool tunable = false;
uint32_t revision = 1;
bool stored_present = false;
std::atomic<uint32_t> preview_until{0};
// Publish one complete detector settings snapshot without locking the audio task.
std::atomic<uint32_t> saved_local{6 | (50 << 5)};
std::atomic<uint32_t> preview_local{6 | (50 << 5)};
std::array<Attempt, kHistory> history;
uint32_t sequence = 0;
uint32_t local_id = 0;
uint32_t last_hit = 0;
uint32_t local_passes = 0, requests = 0, accepted = 0, listening = 0, voiced_attempts = 0, quiet_hits = 0;
bool previously_voiced = false;
Levels current_levels;
uint32_t level_time = 0;
std::atomic<uint32_t> active_test{0};
Test kind = Test::None;
std::vector<int16_t> recording;
bool capturing = false;
uint32_t transcript_until = 0;
uint32_t transcript_id = 0;
std::string temporary_transcript;

uint32_t now() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

bool future(uint32_t deadline, uint32_t time)
{
    return deadline && static_cast<int32_t>(deadline - time) > 0;
}

bool session_preview()
{
    auto deadline = preview_until.load();
    if (future(deadline, now())) return true;
    if (deadline) preview_until.compare_exchange_strong(deadline, 0);
    return false;
}

Tuning saved_tuning()
{
    auto values = saved.tuning;
    if (model != saved.model) values.sensitivity = 50;
    return values;
}

uint32_t packed(const Tuning& t)
{
    // Five bits for the gate, seven for sensitivity, then the filter step indices.
    return (t.gate_db - kMinGateDb) | (t.sensitivity << 5) |
           ((t.high_pass_hz / kHighPassStepHz) << 12) | ((t.low_pass_hz / kLowPassStepHz) << 18);
}

const cJSON* item(const cJSON* obj, const char* name)
{
    return cJSON_GetObjectItemCaseSensitive(obj, name);
}

bool integer(const cJSON* obj, const char* name, int min, int max, int& value)
{
    const auto* v = item(obj, name);
    if (!cJSON_IsNumber(v) || !(v->valuedouble >= min && v->valuedouble <= max) ||
        v->valuedouble != v->valueint) return false;
    value = v->valueint;
    return true;
}

bool tuning_from(const cJSON* obj, Tuning& out)
{
    const auto* normalize = item(obj, "normalize");
    const auto* verify = item(obj, "verifyTranscription");
    if (verify) {
        if (!cJSON_IsBool(verify)) return false;
        out.verify_transcription = cJSON_IsTrue(verify);
    }
    if ((item(obj, "highPassHz") && !integer(obj, "highPassHz", 0, kHighPassMaxHz, out.high_pass_hz)) ||
        (item(obj, "lowPassHz") && !integer(obj, "lowPassHz", 0, kLowPassMaxHz, out.low_pass_hz))) return false;
    if (out.high_pass_hz % kHighPassStepHz || out.low_pass_hz % kLowPassStepHz ||
        (out.low_pass_hz && out.high_pass_hz >= out.low_pass_hz)) return false;
    out.normalize = cJSON_IsTrue(normalize);
    return cJSON_IsBool(normalize) &&
           integer(obj, "gateDb", kMinGateDb, kMaxGateDb, out.gate_db) &&
           integer(obj, "sensitivity", 0, 100, out.sensitivity) &&
           integer(obj, "timeoutMs", 2000, 12000, out.timeout_ms) &&
           integer(obj, "cooldownMs", 1000, 15000, out.cooldown_ms);
}

std::string field(const cJSON* obj, const char* name)
{
    const auto* value = item(obj, name);
    return cJSON_IsString(value) ? value->valuestring : "";
}

bool printable(std::string_view value, size_t max)
{
    if (value.empty() || value.size() > max) return false;
    for (unsigned char c : value) {
        if (c <= ' ' || c >= 127) return false;
    }
    return true;
}

bool valid_profile(const Provider& provider)
{
    return provider.url.size() <= 512 && tls_endpoint::valid_base_url(provider.url) &&
           printable(provider.model, 128) && (provider.key.empty() || printable(provider.key, 1024));
}

void tuning_json(cJSON* obj, const Tuning& t)
{
    cJSON_AddNumberToObject(obj, "gateDb", t.gate_db);
    cJSON_AddNumberToObject(obj, "sensitivity", t.sensitivity);
    cJSON_AddNumberToObject(obj, "highPassHz", t.high_pass_hz);
    cJSON_AddNumberToObject(obj, "lowPassHz", t.low_pass_hz);
    cJSON_AddBoolToObject(obj, "normalize", t.normalize);
    cJSON_AddNumberToObject(obj, "timeoutMs", t.timeout_ms);
    cJSON_AddNumberToObject(obj, "cooldownMs", t.cooldown_ms);
    cJSON_AddBoolToObject(obj, "verifyTranscription", t.verify_transcription);
}

void provider_json(cJSON* obj, const Provider& p)
{
    cJSON_AddBoolToObject(obj, "custom", p.custom);
    cJSON_AddStringToObject(obj, "url", p.url.c_str());
    cJSON_AddStringToObject(obj, "model", p.model.c_str());
    cJSON_AddBoolToObject(obj, "keyConfigured", !p.key.empty());
}

std::string encode(const Stored& values)
{
    Json root(cJSON_CreateObject(), cJSON_Delete);
    if (!root) return {};
    tuning_json(root.get(), values.tuning);
    cJSON_AddNumberToObject(root.get(), "version", 1);
    cJSON_AddNumberToObject(root.get(), "fingerprint", values.model);
    provider_json(root.get(), values.provider);
    cJSON_AddStringToObject(root.get(), "credential", values.provider.key.c_str());
    std::unique_ptr<char, decltype(&cJSON_free)> encoded(cJSON_PrintUnformatted(root.get()), cJSON_free);
    return encoded ? encoded.get() : "";
}

bool decode(const std::string& data, Stored& values)
{
    Json root(cJSON_ParseWithLengthOpts(data.c_str(), data.size() + 1, nullptr, true), cJSON_Delete);
    const auto* fingerprint = item(root.get(), "fingerprint");
    const auto* custom = item(root.get(), "custom");
    int version;
    if (!cJSON_IsBool(custom) || !integer(root.get(), "version", 1, 1, version) ||
        !cJSON_IsNumber(fingerprint) || !(fingerprint->valuedouble >= 0 && fingerprint->valuedouble <= UINT32_MAX) ||
        !tuning_from(root.get(), values.tuning)) return false;
    values.model = static_cast<uint32_t>(fingerprint->valuedouble);
    values.provider = {cJSON_IsTrue(custom) != 0, field(root.get(), "url"), field(root.get(), "model"),
                       field(root.get(), "credential")};
    return values.provider.url.empty() ? !values.provider.custom && values.provider.key.empty() &&
           values.provider.model.empty() : valid_profile(values.provider);
}

bool persist(const Stored& values)
{
    auto encoded = encode(values);
    nvs_handle_t handle;
    if (encoded.empty() || nvs_open("wake_activation", NVS_READWRITE, &handle) != ESP_OK) return false;
    const auto error = nvs_set_str(handle, "profile", encoded.c_str());
    const bool success = error == ESP_OK && nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    if (success) {
        saved = values;
        stored_present = true;
        saved_local.store(packed(saved_tuning()));
    }
    return success;
}

Attempt& new_attempt(bool manual)
{
    do { ++sequence; } while (!sequence);
    auto& a = history[sequence % kHistory];
    a = {};
    a.id = sequence;
    a.start = now();
    a.manual = manual;
    return a;
}

Attempt* find_attempt(uint32_t id)
{
    auto& a = history[id % kHistory];
    return id && a.id == id ? &a : nullptr;
}

void mark(Attempt& a, Outcome outcome)
{
    if (a.outcome == Outcome::Cancelled) return;
    if (!a.manual && a.outcome != outcome) {
        if (outcome == Outcome::Connecting) ++requests;
        if (outcome == Outcome::Matched) ++accepted;
        if (outcome == Outcome::Listening) ++listening;
    }
    a.outcome = outcome;
    a.elapsed = now() - a.start;
    const auto bit = static_cast<unsigned>(outcome);
    a.stages |= UINT32_C(1) << bit;
}

const char* label(Outcome o)
{
    switch (o) {
        case Outcome::LocalMiss: return "Below local cutoff";
        case Outcome::LocalPass: return "Local model passed";
        case Outcome::LocalOnly: return "Transcription skipped (local only)";
        case Outcome::Queued: return "Queued";
        case Outcome::Connecting: return "Opening HTTPS connection";
        case Outcome::Connected: return "Connected";
        case Outcome::Uploaded: return "Audio uploaded";
        case Outcome::Answered: return "Response received";
        case Outcome::Matched: return "Phrase accepted";
        case Outcome::Listening: return "Listening";
        case Outcome::Busy: return "Busy";
        case Outcome::Cooldown: return "Skipped during cooldown";
        case Outcome::Unavailable: return "Wake service or microphone unavailable";
        case Outcome::EmptyClip: return "No microphone audio";
        case Outcome::Cancelled: return "Cancelled";
        case Outcome::Timeout: return "Timed out";
        case Outcome::ConnectFailed: return "HTTPS connection failed";
        case Outcome::UploadFailed: return "Upload failed";
        case Outcome::ReadFailed: return "Response read failed";
        case Outcome::HttpError: return "HTTP error";
        case Outcome::InvalidJson: return "Invalid transcription JSON";
        case Outcome::MissingText: return "Response has no text string";
        case Outcome::EmptyText: return "Transcription was empty";
        case Outcome::Mismatch: return "Phrase did not match";
        case Outcome::ConnectionOk: return "TLS connected. Run a transcription test to check credentials and model.";
        case Outcome::Countdown: return "Get ready to speak";
        case Outcome::Capturing: return "Recording now";
    }
    return "";
}

float dbfs(float power)
{
    return 10 * std::log10(std::max(1.0f, power) / (32768.0f * 32768.0f));
}

esp_err_t reply(httpd_req_t* req, Json json, const char* status = "200 OK")
{
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_status(req, status);
    std::unique_ptr<char, decltype(&cJSON_free)> body(cJSON_PrintUnformatted(json.get()), cJSON_free);
    return body ? httpd_resp_sendstr(req, body.get()) : ESP_FAIL;
}

esp_err_t error(httpd_req_t* req, const char* message, const char* status = "400 Bad Request")
{
    Json body(cJSON_CreateObject(), cJSON_Delete);
    cJSON_AddStringToObject(body.get(), "message", message);
    return reply(req, std::move(body), status);
}

bool commit(const Stored& values)
{
    if (!persist(values)) return false;
    preview_until.store(0);
    ++revision;
    hal_sd_backup::request_save();
    return true;
}

void reset_transcript()
{
    transcript_until = 0;
    transcript_id = 0;
    temporary_transcript.clear();
}

}  // namespace

bool Provider::ready() const
{
    return valid_profile(*this) && (custom || !key.empty());
}

void initialize()
{
    std::lock_guard lock(mutex);
    nvs_handle_t handle;
    if (nvs_open("wake_activation", NVS_READONLY, &handle) != ESP_OK) return;
    size_t size = 0;
    auto err = nvs_get_str(handle, "profile", nullptr, &size);
    stored_present = err != ESP_ERR_NVS_NOT_FOUND;
    if (err == ESP_OK && size && size <= 4096) {
        std::string data(size, '\0');
        Stored values;
        if (nvs_get_str(handle, "profile", data.data(), &size) == ESP_OK) {
            data.resize(size - 1);
            if (decode(data, values)) saved = std::move(values);
        }
    }
    nvs_close(handle);
    saved_local.store(packed(saved_tuning()));
}

std::string stored_settings()
{
    std::lock_guard lock(mutex);
    return stored_present ? encode(saved) : "";
}

void restore_settings(const std::string& encoded)
{
    std::lock_guard lock(mutex);
    Stored values;
    if (!stored_present && !encoded.empty() && decode(encoded, values)) persist(values);
}

void model_changed(uint32_t fingerprint, bool supported)
{
    std::lock_guard lock(mutex);
    model = fingerprint;
    ++model_generation;
    tunable = supported;
    preview_until.store(0);
    saved_local.store(packed(saved_tuning()));
    ++revision;
    last_hit = local_id = 0;
    previously_voiced = false;
    current_levels = {};
    history = {};
    reset_transcript();
}

LocalSettings local_settings()
{
    const auto values = session_preview() ? preview_local.load() : saved_local.load();
    return {static_cast<int>(values & 31) + kMinGateDb, static_cast<int>((values >> 5) & 127),
            static_cast<int>((values >> 12) & 63) * kHighPassStepHz,
            static_cast<int>((values >> 18) & 127) * kLowPassStepHz};
}

void observe(Levels levels, ScorePair pair, bool hit)
{
    std::unique_lock lock(mutex, std::try_to_lock);
    if (!lock) return;
    current_levels = levels;
    const auto time = now();
    level_time = time;
    auto* a = find_attempt(local_id);
    if (levels.speech && (!previously_voiced || (a && time - a->start >= 5000))) {
        a = &new_attempt(false);
        a->speech = true;
        ++voiced_attempts;
        local_id = a->id;
    }
    if (hit && (!a || a->outcome != Outcome::LocalMiss)) {
        a = &new_attempt(false);
    }
    if (a && a->outcome == Outcome::LocalMiss) {
        a->pair.consider(pair);
        if (hit) {
            mark(*a, Outcome::LocalPass);
            last_hit = a->id;
            ++local_passes;
            if (!a->speech) ++quiet_hits;
        } else {
            a->elapsed = time - a->start;
        }
    }
    if (hit || !levels.speech) local_id = 0;
    previously_voiced = levels.speech && !hit;
}

Request request()
{
    Request result;
    {
        std::lock_guard lock(mutex);
        result = {session_preview() ? preview : saved_tuning(), saved.provider, model_generation.load()};
    }
    if (!result.provider.custom) {
        auto cfg = hal_openai::get_config();
        result.provider = {false, std::move(cfg.baseUrl), std::move(cfg.sttModel), std::move(cfg.apiKey)};
    }
    return result;
}

bool same_model(uint32_t generation) { return model_generation.load() == generation; }

uint32_t candidate()
{
    std::lock_guard lock(mutex);
    auto* a = find_attempt(std::exchange(last_hit, 0));
    if (a && a->outcome == Outcome::LocalPass && now() - a->start < 6500) return a->id;
    ++local_passes;
    ++quiet_hits;
    auto& attempt = new_attempt(false);
    mark(attempt, Outcome::LocalPass);
    return attempt.id;
}

void update(uint32_t id, Outcome outcome, int http_status)
{
    const bool override = hal_openai::is_custom_led_active();
    std::lock_guard lock(mutex);
    if (auto* a = find_attempt(id)) {
        if (http_status) a->status = http_status;
        a->led_override = override;
        mark(*a, outcome);
    }
}

void clip_levels(uint32_t id, ClipLevels clip, bool custom)
{
    std::lock_guard lock(mutex);
    if (auto* a = find_attempt(id)) {
        a->clip = clip;
        a->custom = custom;
    }
}

void transcript(uint32_t id, std::string_view text)
{
    std::lock_guard lock(mutex);
    if (test_pending(id) && future(transcript_until, now()) && find_attempt(id)) {
        transcript_id = id;
        temporary_transcript = text.substr(0, 256);
    }
}

bool testing() { return active_test.load() != 0; }
bool test_pending(uint32_t id) { return id && active_test.load() == id; }

Test test_kind(uint32_t id)
{
    std::lock_guard lock(mutex);
    return test_pending(id) ? kind : Test::None;
}

bool capture_frame(const int16_t* pcm, size_t count)
{
    if (!testing()) return false;
    std::unique_lock lock(mutex, std::try_to_lock);
    if (lock && capturing && pcm && count) {
        count = std::min(count, kCaptureSamples - recording.size());
        recording.insert(recording.end(), pcm, pcm + count);
    }
    return true;
}

std::vector<int16_t> record_test(uint32_t id, const std::function<bool()>& current)
{
    const auto started = now();
    update(id, Outcome::Countdown);
    while (current() && now() - started < 1500) vTaskDelay(pdMS_TO_TICKS(20));
    if (!current()) return {};
    {
        std::lock_guard lock(mutex);
        if (!test_pending(id)) return {};
        recording.reserve(kCaptureSamples);
        capturing = true;
        if (auto* a = find_attempt(id)) mark(*a, Outcome::Capturing);
    }
    const auto capture_start = now();
    while (current() && now() - capture_start < 2600) {
        {
            std::lock_guard lock(mutex);
            if (recording.size() == kCaptureSamples) break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    std::lock_guard lock(mutex);
    capturing = false;
    if (!test_pending(id) || recording.size() < kCaptureSamples / 2) {
        recording = std::vector<int16_t>{};
        return {};
    }
    return std::exchange(recording, {});
}

void finish_test(uint32_t id)
{
    std::lock_guard lock(mutex);
    if (!test_pending(id)) return;
    active_test.store(0);
    capturing = false;
    recording = std::vector<int16_t>{};
}

void end_session()
{
    std::lock_guard lock(mutex);
    reset_transcript();
    // Invalidate ownership of an outstanding one-shot request.
    const auto id = active_test.exchange(0);
    if (auto* a = find_attempt(id)) mark(*a, Outcome::Cancelled);
    capturing = false;
    recording = std::vector<int16_t>{};
}

void expire_diagnostics()
{
    std::unique_lock lock(mutex, std::try_to_lock);
    if (lock && transcript_until && !future(transcript_until, now())) reset_transcript();
}

SettingsView settings()
{
    std::lock_guard lock(mutex);
    const auto values = saved_tuning();
    const bool active = session_preview();
    return {values, active ? preview : values, revision, active, tunable};
}

bool save_room_controls(uint32_t expected, int gate_db, int sensitivity)
{
    std::lock_guard lock(mutex);
    if (expected != revision || !tunable) return false;
    auto next = saved;
    next.tuning = saved_tuning();
    next.tuning.gate_db = std::clamp(gate_db, kMinGateDb, kMaxGateDb);
    next.tuning.sensitivity = std::clamp(sensitivity, 0, 100);
    next.model = model;
    return commit(next);
}

namespace {

const char* change_tuning(const cJSON* payload)
{
    std::lock_guard lock(mutex);
    int expected;
    if (!integer(payload, "revision", 1, INT32_MAX, expected) || revision != static_cast<uint32_t>(expected)) {
        return "Settings changed. Reload the current values.";
    }
    const auto action = field(payload, "action");
    if (action == "revert") {
        preview_until.store(0);
        ++revision;
        return nullptr;
    }
    Tuning next;
    if (action != "defaults") {
        next = session_preview() ? preview : saved_tuning();
        if (!tuning_from(payload, next)) return "Invalid activation settings.";
    }
    if (!tunable && (next.gate_db || next.sensitivity != 50 || next.high_pass_hz || next.low_pass_hz)) {
        return "This model does not support local tuning.";
    }
    if (action == "save") {
        auto updated = saved;
        updated.tuning = next;
        updated.model = model;
        return commit(updated) ? nullptr : "Could not save activation settings.";
    }
    if (action == "defaults" || action == "preview") {
        preview = next;
        preview_local.store(packed(next));
        preview_until.store(now() + kPreviewMs);
        ++revision;
        return nullptr;
    }
    return "Unknown activation action.";
}

const char* change_provider(const cJSON* payload)
{
    std::lock_guard lock(mutex);
    int expected;
    if (!integer(payload, "revision", 1, INT32_MAX, expected) || revision != static_cast<uint32_t>(expected)) {
        return "Settings changed. Reload the current values.";
    }
    if (testing()) return "Finish or cancel the current test first.";
    auto next = saved;
    if (cJSON_IsTrue(item(payload, "clear"))) {
        next.provider = {};
    } else {
        const auto* custom = item(payload, "custom");
        if (!cJSON_IsBool(custom)) return "Select a wake transcription provider.";
        if (cJSON_IsFalse(custom)) {
            next.provider.custom = false;
        } else {
            auto url = field(payload, "url");
            while (!url.empty() && url.back() == '/') url.pop_back();
            const auto* no_key_field = item(payload, "noKey");
            if (no_key_field && !cJSON_IsBool(no_key_field)) return "Choose how the wake service authenticates.";
            const bool no_key = cJSON_IsTrue(no_key_field);
            auto key = field(payload, "key");
            if (no_key) {
                key.clear();
            } else {
                if (key.empty() && url == saved.provider.url) key = saved.provider.key;
                if (key.empty()) return "Enter a key or select Use without an API key.";
            }
            next.provider = {true, std::move(url), field(payload, "model"), std::move(key)};
            if (!next.provider.ready()) return "Enter a valid HTTPS address, transcription model and credential option.";
        }
    }
    // A provider save leaves a tuning preview in effect.
    if (!persist(next)) return "Could not save the wake service.";
    ++revision;
    hal_sd_backup::request_save();
    return nullptr;
}

void number(cJSON* obj, const char* key, float value)
{
    if (std::isfinite(value)) cJSON_AddNumberToObject(obj, key, value);
}

void attempt_json(cJSON* obj, const Attempt& a)
{
    cJSON_AddNumberToObject(obj, "id", a.id);
    cJSON_AddStringToObject(obj, "outcome", label(a.outcome));
    cJSON_AddBoolToObject(obj, "manual", a.manual);
    cJSON_AddBoolToObject(obj, "custom", a.custom);
    cJSON_AddBoolToObject(obj, "ledOverride", a.led_override);
    cJSON_AddNumberToObject(obj, "elapsedMs", a.elapsed);
    if (a.status) cJSON_AddNumberToObject(obj, "httpStatus", a.status);
    auto* stages = cJSON_AddArrayToObject(obj, "stages");
    const auto append_stage = [&](Outcome stage) {
        if (a.stages & (UINT32_C(1) << static_cast<unsigned>(stage))) {
            cJSON_AddItemToArray(stages, cJSON_CreateString(label(stage)));
        }
    };
    for (auto stage : {Outcome::LocalMiss, Outcome::LocalPass, Outcome::LocalOnly,
                       Outcome::Queued, Outcome::Countdown, Outcome::Capturing}) {
        append_stage(stage);
    }
    for (auto i = static_cast<unsigned>(Outcome::Connecting); i < static_cast<unsigned>(Outcome::Countdown); ++i) {
        append_stage(static_cast<Outcome>(i));
    }
    if (a.pair.valid) {
        auto* pair = cJSON_AddObjectToObject(obj, "pair");
        number(pair, "first", a.pair.first);
        number(pair, "second", a.pair.second);
        number(pair, "firstCutoff", a.pair.first_cutoff);
        number(pair, "secondCutoff", a.pair.second_cutoff);
        number(pair, "margin", a.pair.margin());
        cJSON_AddBoolToObject(pair, "filtered", a.pair.filtered);
    }
    if (a.clip.duration_ms) {
        auto* clip = cJSON_AddObjectToObject(obj, "clip");
        cJSON_AddNumberToObject(clip, "durationMs", a.clip.duration_ms);
        cJSON_AddNumberToObject(clip, "clipped", a.clip.clipped);
        cJSON_AddBoolToObject(clip, "trailingSpeech", a.clip.trailing_speech);
        number(clip, "peakDb", dbfs(a.clip.peak * a.clip.peak));
        number(clip, "inputDb", dbfs(a.clip.rms * a.clip.rms));
        number(clip, "outputDb", dbfs(a.clip.rms * a.clip.rms * a.clip.gain * a.clip.gain));
    }
}

Json status_json()
{
    Json out(cJSON_CreateObject(), cJSON_Delete);
    std::array<Attempt, kHistory> attempts;
    uint32_t first;
    uint32_t test;
    uint32_t counts[6];
    uint32_t text_id;
    std::string text;
    Levels levels;
    {
        std::lock_guard lock(mutex);
        if (!future(transcript_until, now())) reset_transcript();
        text_id = transcript_id;
        text = temporary_transcript;
        attempts = history;
        first = sequence;
        test = active_test.load();
        if (now() - level_time <= 500 && !test) levels = current_levels;
        counts[0] = voiced_attempts;
        counts[1] = local_passes;
        counts[2] = quiet_hits;
        counts[3] = requests;
        counts[4] = accepted;
        counts[5] = listening;
    }
    const char* names[] = {"speech", "localPasses", "quietHits", "requests", "accepted", "listening"};
    auto* counters = cJSON_AddObjectToObject(out.get(), "counts");
    for (size_t i = 0; i < std::size(names); ++i) cJSON_AddNumberToObject(counters, names[i], counts[i]);
    cJSON_AddNumberToObject(out.get(), "testId", test);
    cJSON_AddBoolToObject(out.get(), "ready", levels.ready);
    cJSON_AddBoolToObject(out.get(), "speech", levels.speech);
    number(out.get(), "inputDb", dbfs(levels.power));
    number(out.get(), "backgroundDb", dbfs(levels.background));
    number(out.get(), "gateDb", dbfs(levels.gate));
    auto* rows = cJSON_AddArrayToObject(out.get(), "attempts");
    for (uint32_t i = 0; i < attempts.size() && i < first; ++i) {
        const uint32_t id = first - i;
        const auto& a = attempts[id % kHistory];
        if (id != a.id) continue;
        auto* row = cJSON_CreateObject();
        if (!row) break;
        attempt_json(row, a);
        if (id == text_id && !text.empty()) cJSON_AddStringToObject(row, "transcript", text.c_str());
        cJSON_AddItemToArray(rows, row);
    }
    return out;
}

esp_err_t test_action(httpd_req_t* req, const cJSON* payload)
{
    const auto action = field(payload, "action");
    if (action == "cancel") {
        end_session();
        return reply(req, Json(cJSON_CreateObject(), cJSON_Delete));
    }
    if (action == "hideTranscript") {
        std::lock_guard lock(mutex);
        reset_transcript();
        return reply(req, Json(cJSON_CreateObject(), cJSON_Delete));
    }
    if (action != "connection" && action != "transcription") return error(req, "Unknown test.");
    const bool connection = action == "connection";
    if (Application::GetInstance().GetDeviceState() != kDeviceStateIdle || robot_dance::is_active()) {
        return error(req, "Return to standby before testing.", "409 Conflict");
    }
    uint32_t id = 0;
    {
        std::lock_guard lock(mutex);
        if (!testing()) {
            auto& attempt = new_attempt(true);
            id = attempt.id;
            mark(attempt, Outcome::Queued);
            kind = connection ? Test::Connection : Test::Transcription;
            reset_transcript();
            if (cJSON_IsTrue(item(payload, "showTranscript"))) transcript_until = now() + kTranscriptMs;
            active_test.store(id);
        }
    }
    if (!id) return error(req, "A test is already running.", "409 Conflict");
    auto selected = request();
    if (selected.provider.url != field(payload, "destination")) {
        update(id, Outcome::Cancelled);
        finish_test(id);
        return error(req, "The saved destination changed. Reload the service settings.", "409 Conflict");
    }
    Application::GetInstance().Schedule([id, selected = std::move(selected)]() mutable {
        Application::GetInstance().RunWakeActivationTest(id, std::move(selected));
    });
    Json out(cJSON_CreateObject(), cJSON_Delete);
    cJSON_AddNumberToObject(out.get(), "testId", id);
    return reply(req, std::move(out));
}

}  // namespace

esp_err_t serve(httpd_req_t* req, std::string_view path, cJSON* payload)
{
    const bool get = req->method == HTTP_GET;
    if (path == "/api/activation/status" && get) return reply(req, status_json());
    if (path == "/api/activation/test" && !get) return test_action(req, payload);
    if (path == "/api/activation/provider") {
        if (!get) {
            if (const auto* failure = change_provider(payload)) return error(req, failure);
        }
        Json out(cJSON_CreateObject(), cJSON_Delete);
        const auto resolved = request();
        {
            std::lock_guard lock(mutex);
            provider_json(out.get(), saved.provider);
            cJSON_AddNumberToObject(out.get(), "revision", revision);
            cJSON_AddStringToObject(out.get(), "destination",
                                   (saved.provider.custom ? saved.provider.url : resolved.provider.url).c_str());
        }
        return reply(req, std::move(out));
    }
    if (path == "/api/activation") {
        if (!get) {
            if (const auto* failure = change_tuning(payload)) return error(req, failure);
        }
        const auto view = settings();
        Json out(cJSON_CreateObject(), cJSON_Delete);
        tuning_json(cJSON_AddObjectToObject(out.get(), "saved"), view.saved);
        tuning_json(cJSON_AddObjectToObject(out.get(), "effective"), view.effective);
        cJSON_AddNumberToObject(out.get(), "revision", view.revision);
        cJSON_AddBoolToObject(out.get(), "preview", view.preview);
        cJSON_AddBoolToObject(out.get(), "tunable", view.tunable);
        cJSON_AddStringToObject(out.get(), "phrase", local_wake::status().c_str());
        return reply(req, std::move(out));
    }
    return error(req, "Unknown activation route.", "404 Not Found");
}

}  // namespace wake_activation
