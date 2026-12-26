/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tools {

struct ReminderInfo_t {
    int id              = -1;
    uint32_t durationMs = 0;
    std::string message;
    bool repeat = false;
    // Overdue at startup. A repeat is represented once, with its missed count.
    uint32_t missed = 0;
};

int create_reminder(uint32_t durationMs, std::string_view message, bool repeat = false);
void stop_reminder(int id);
std::vector<ReminderInfo_t> get_active_reminders();
bool has_pending_reminders();
void retry_reminders_on_reconnect();

enum class DeliveryResult { Delivered, Dismissed, Failed, Truncated };

// Owned by the application event loop. There is only one speaker, even while
// the agent is preparing the next utterance or waiting for the audio to drain.
class ReminderDelivery {
public:
    bool active() const { return claimed_count_ != 0; }
    std::vector<ReminderInfo_t> take_due();
    void finish(DeliveryResult result);

private:
    std::size_t claimed_count_ = 0;
    int64_t repeat_hold_until_ms_ = 0;
};

// Coalesces changes and dispatches SD work off the application and audio tasks.
void service_reminder_backup();

namespace reminder_backup {
// Snapshot under the scheduler lock, then perform file I/O unlocked. A save
// that raced a creation, cancellation or delivery leaves a newer revision dirty.
uint32_t revision();
bool snapshot(int64_t utc_ms, std::string& json, uint32_t& version);
bool restore(int64_t utc_ms, const std::string& json);
}  // namespace reminder_backup

}  // namespace tools
