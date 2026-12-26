/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "reminder.h"
#include "hal/reminder_store.h"

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <iterator>
#include <memory>
#include <mutex>
#include <utility>
#include <cJSON.h>

#ifdef ESP_PLATFORM
#include <esp_timer.h>
#else
extern "C" int64_t esp_timer_get_time();  // Supplied by the host test.
#endif

namespace tools {
namespace {

constexpr int64_t kFollowUpMs = 10000;
constexpr int64_t kFirstUtcMs = 1704067200000LL;  // 2024, as in the prompt clock.
constexpr int64_t kLastUtcMs = 4102444800000LL;   // 2100
constexpr uint32_t kMaxDurationMs = 86400000;
constexpr size_t kMaxTimers = 64;
constexpr int64_t kRetryMs[] = {5000, 20000, 60000};

struct Reminder {
    ReminderInfo_t info;
    int64_t due_ms;  // Monotonic, including negative values for missed timers.
    bool announcing = false;
    bool repeated = false;
    unsigned failures = 0;
    int64_t retry_ms = 0;
    int64_t claimed_ms = 0;
    size_t batch_limit = kMaxTimers;
};

std::mutex reminder_mutex;
std::vector<Reminder> reminders;
int next_id = 1;
std::atomic<uint32_t> changes{0};

int64_t now_ms() { return esp_timer_get_time() / 1000; }

// Reserve the maximum space for the numeric fields, JSON syntax and escaping.
// Refuse an oversized timer at creation rather than silently saving a partial list.
size_t record_bytes(std::string_view text)
{
    size_t bytes = 56;
    for (unsigned char ch : text) {
        bytes += ch < 32 ? 6 : (ch == '"' || ch == '\\' ? 2 : 1);
    }
    return bytes;
}

size_t storage_bytes(const std::vector<Reminder>& list)
{
    size_t bytes = 0;
    for (const auto& r : list) bytes += record_bytes(r.info.message);
    return bytes;
}

bool integer(const cJSON* item, double lo, double hi)
{
    return cJSON_IsNumber(item) && item->valuedouble >= lo && item->valuedouble <= hi &&
           std::trunc(item->valuedouble) == item->valuedouble;
}

using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;

}  // namespace

int create_reminder(uint32_t durationMs, std::string_view message, bool repeat)
{
    if (!durationMs || durationMs > kMaxDurationMs || message.empty() ||
        message.size() > reminder_store::kMaxBytes || message.find('\0') != std::string_view::npos) return -1;
    std::lock_guard<std::mutex> lock(reminder_mutex);
    if (reminders.size() >= kMaxTimers || next_id >= INT_MAX ||
        32 + storage_bytes(reminders) + record_bytes(message) > reminder_store::kMaxBytes) return -1;
    const int id = next_id++;
    reminders.push_back({{id, durationMs, std::string(message), repeat}, now_ms() + durationMs});
    ++changes;
    return id;
}

void stop_reminder(int id)
{
    std::lock_guard<std::mutex> lock(reminder_mutex);
    const auto it = std::find_if(reminders.begin(), reminders.end(),
                                 [id](const Reminder& r) { return r.info.id == id; });
    if (it != reminders.end()) {
        reminders.erase(it);
        ++changes;
    }
}

std::vector<ReminderInfo_t> get_active_reminders()
{
    std::lock_guard<std::mutex> lock(reminder_mutex);
    std::vector<ReminderInfo_t> active;
    active.reserve(reminders.size());
    for (const auto& r : reminders) active.push_back(r.info);
    return active;
}

bool has_pending_reminders()
{
    std::lock_guard<std::mutex> lock(reminder_mutex);
    return !reminders.empty();
}

void retry_reminders_on_reconnect()
{
    std::lock_guard<std::mutex> lock(reminder_mutex);
    for (auto& r : reminders) {
        r.retry_ms = 0;
        r.failures = 0;
    }
}

std::vector<ReminderInfo_t> ReminderDelivery::take_due()
{
    if (active()) return {};
    std::lock_guard<std::mutex> lock(reminder_mutex);
    std::vector<ReminderInfo_t> expired;
    size_t limit = kMaxTimers;
    const int64_t now = now_ms();
    for (auto& r : reminders) {
        if (now < r.due_ms || now < r.retry_ms || r.announcing) continue;
        if (r.repeated && now < repeat_hold_until_ms_) continue;
        if (expired.size() >= r.batch_limit) continue;
        limit = std::min(limit, r.batch_limit);
        r.announcing = true;
        r.claimed_ms = now;
        auto& info = expired.emplace_back(r.info);
        if (info.missed && info.repeat) {
            info.missed = static_cast<uint32_t>(std::min<int64_t>(UINT32_MAX, 1 + (now - r.due_ms) / info.durationMs));
        }
        if (expired.size() == limit) break;
    }
    claimed_count_ = expired.size();
    return expired;
}

void ReminderDelivery::finish(DeliveryResult result)
{
    if (!active()) return;
    const auto count = std::exchange(claimed_count_, 0);
    std::lock_guard<std::mutex> lock(reminder_mutex);
    const int64_t now = now_ms();
    // Protect the microphone across *all* previously announced repeats. New
    // one-shots and the first expiry of another timer can still go next.
    if (result == DeliveryResult::Delivered || result == DeliveryResult::Dismissed) {
        repeat_hold_until_ms_ = now + kFollowUpMs;
    }
    for (auto it = reminders.begin(); it != reminders.end();) {
        auto& r = *it;
        if (!r.announcing) {
            ++it;
            continue;
        }
        r.announcing = false;
        if (result == DeliveryResult::Truncated && count > 1) {
            // A shorter input can fit the response budget. Split only these
            // expiries and keep their original deadlines until actually spoken.
            r.batch_limit = (count + 1) / 2;
            ++it;
            continue;
        }
        if (result == DeliveryResult::Failed || result == DeliveryResult::Truncated) {
            // Keep the original deadline on disk throughout retries. After the
            // retry budget, wait for a reconnect or restart without spamming.
            r.retry_ms = r.failures < std::size(kRetryMs) ? now + kRetryMs[r.failures++] : INT64_MAX;
            ++it;
            continue;
        }
        ++changes;
        if (!r.info.repeat) {
            it = reminders.erase(it);
            continue;
        }
        r.repeated = true;
        r.batch_limit = kMaxTimers;
        r.info.missed = 0;
        r.retry_ms = 0;
        r.failures = 0;
        r.due_ms = r.claimed_ms + r.info.durationMs;
        if (r.due_ms <= now) r.due_ms = now + r.info.durationMs;
        ++it;
    }
}

namespace reminder_backup {

uint32_t revision() { return changes.load(); }

bool snapshot(int64_t utc_ms, std::string& json, uint32_t& version)
{
    if (utc_ms < kFirstUtcMs || utc_ms >= kLastUtcMs) return false;
    std::vector<Reminder> list;
    int64_t now;
    {
        std::lock_guard<std::mutex> lock(reminder_mutex);
        now = now_ms();
        list = reminders;
        version = revision();
    }

    Json root(cJSON_CreateObject(), cJSON_Delete);
    if (!root || !cJSON_AddNumberToObject(root.get(), "version", 1)) return false;
    auto* items = cJSON_AddArrayToObject(root.get(), "timers");
    if (!items) return false;
    for (const auto& r : list) {
        // [id, interval in ms, description, repeat, deadline in UTC ms]
        Json row(cJSON_CreateArray(), cJSON_Delete);
        if (!row || !cJSON_AddItemToArray(row.get(), cJSON_CreateNumber(r.info.id)) ||
            !cJSON_AddItemToArray(row.get(), cJSON_CreateNumber(r.info.durationMs)) ||
            !cJSON_AddItemToArray(row.get(), cJSON_CreateString(r.info.message.c_str())) ||
            !cJSON_AddItemToArray(row.get(), cJSON_CreateBool(r.info.repeat)) ||
            !cJSON_AddItemToArray(row.get(), cJSON_CreateNumber(utc_ms + r.due_ms - now)) ||
            !cJSON_AddItemToArray(items, row.get())) return false;
        row.release();
    }
    char* text = cJSON_PrintUnformatted(root.get());
    if (!text) return false;
    json.assign(text);
    cJSON_free(text);
    return json.size() <= reminder_store::kMaxBytes;
}

bool restore(int64_t utc_ms, const std::string& json)
{
    if (utc_ms < kFirstUtcMs || utc_ms >= kLastUtcMs || json.size() > reminder_store::kMaxBytes) return false;
    Json root(cJSON_ParseWithLengthOpts(json.c_str(), json.size() + 1, nullptr, true), cJSON_Delete);
    if (!integer(cJSON_GetObjectItemCaseSensitive(root.get(), "version"), 1, 1)) return false;
    const auto* items = cJSON_GetObjectItemCaseSensitive(root.get(), "timers");
    if (!cJSON_IsArray(items) || cJSON_GetArraySize(items) > static_cast<int>(kMaxTimers)) return false;
    std::vector<Reminder> restored;
    const int64_t now = now_ms();
    int next = 1;
    const cJSON* row = nullptr;
    cJSON_ArrayForEach(row, items) {
        if (!cJSON_IsArray(row) || cJSON_GetArraySize(row) != 5) return false;
        auto* id = cJSON_GetArrayItem(row, 0);
        auto* duration = cJSON_GetArrayItem(row, 1);
        auto* text = cJSON_GetArrayItem(row, 2);
        auto* repeat = cJSON_GetArrayItem(row, 3);
        auto* due = cJSON_GetArrayItem(row, 4);
        if (!integer(id, 1, INT_MAX - 1) || !integer(duration, 1, kMaxDurationMs) || !cJSON_IsString(text) ||
            !text->valuestring[0] || !cJSON_IsBool(repeat) || !integer(due, 1, kLastUtcMs + kMaxDurationMs) ||
            std::any_of(restored.begin(), restored.end(), [&](const Reminder& r) { return r.info.id == id->valueint; }))
            return false;
        const int64_t deadline = static_cast<int64_t>(due->valuedouble);
        if (deadline - utc_ms > kMaxDurationMs) return false;  // Stale RTC. Wait for clock sync.
        restored.push_back({{id->valueint, static_cast<uint32_t>(duration->valueint), text->valuestring,
                             cJSON_IsTrue(repeat) != 0, deadline <= utc_ms ? 1u : 0u}, now + deadline - utc_ms});
        next = std::max(next, id->valueint + 1);
    }

    // A user may already have set timers while waiting for the clock or card.
    // Preserve those IDs. Never partially import or overwrite an unreadable list.
    std::lock_guard<std::mutex> lock(reminder_mutex);
    if (reminders.size() + restored.size() > kMaxTimers ||
        32 + storage_bytes(reminders) + storage_bytes(restored) > reminder_store::kMaxBytes) return false;
    next = std::max(next_id, next);
    for (auto& r : restored) {
        if (std::any_of(reminders.begin(), reminders.end(), [&](const Reminder& a) { return a.info.id == r.info.id; })) {
            if (next >= INT_MAX) return false;
            r.info.id = next++;
        }
    }
    next_id = next;
    reminders.insert(reminders.end(), std::make_move_iterator(restored.begin()), std::make_move_iterator(restored.end()));
    return true;
}

}  // namespace reminder_backup
}  // namespace tools
