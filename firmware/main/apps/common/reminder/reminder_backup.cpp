// SPDX-License-Identifier: MIT
#include "reminder.h"
#include "hal/reminder_clock.h"
#include "hal/reminder_store.h"

#include <atomic>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <sys/time.h>

namespace tools {
namespace {

// One short-lived task serializes all card access. The main loop reads these
// fields only after the previous task has published its result via running.
std::atomic<bool> running{false};
bool loaded = false;
uint32_t saved = 0;
int64_t retry_at_us = 0;

int64_t utc_ms()
{
    timeval tv{};
    gettimeofday(&tv, nullptr);
    return static_cast<int64_t>(tv.tv_sec) * 1000 + tv.tv_usec / 1000;
}

bool sync_card()
{
    using reminder_store::Status;
    std::string json;
    if (!loaded) {
        const auto status = reminder_store::read(json);
        if (status == Status::Success) {
            if (!reminder_backup::restore(utc_ms(), json)) return false;
        } else if (status != Status::Missing) {
            return false;
        }
        loaded = true;
    }
    if (saved == reminder_backup::revision()) return true;
    uint32_t version;
    if (!reminder_backup::snapshot(utc_ms(), json, version) ||
        reminder_store::write(json) != Status::Success) return false;
    saved = version;
    return true;
}

void sync_task(void*)
{
    if (!sync_card()) {
        ESP_LOGW("Timers", "Encrypted timer backup unavailable. Keeping timers in memory and retrying");
        retry_at_us = esp_timer_get_time() + 60000000;
    } else {
        retry_at_us = 0;
    }
    running.store(false);
    vTaskDelete(nullptr);
}

}  // namespace

void service_reminder_backup()
{
    // Called only on the main event loop. Never overwrite an unreadable card,
    // or interpret a reboot's unset clock as a real timer deadline.
    if (running.load() || (loaded && saved == reminder_backup::revision()) ||
        esp_timer_get_time() < retry_at_us || !reminder_clock::ready(utc_ms())) return;
    running.store(true);
    if (xTaskCreate(sync_task, "timer_backup", 8192, nullptr, tskIDLE_PRIORITY + 1, nullptr) != pdPASS) {
        retry_at_us = esp_timer_get_time() + 5000000;
        running.store(false);
        ESP_LOGW("Timers", "Cannot start timer backup task. Will retry");
    }
}

}  // namespace tools
