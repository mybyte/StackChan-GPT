// SPDX-License-Identifier: MIT
#include "apps/common/reminder/reminder.h"

#include <cstdlib>
#include <iostream>
#include <thread>

namespace {

int64_t now_ms = 0;

void check(bool condition, const char* message)
{
    if (condition) return;
    std::cerr << message << '\n';
    std::exit(EXIT_FAILURE);
}

}  // namespace

extern "C" int64_t esp_timer_get_time()
{
    return now_ms * 1000;
}

int main()
{
    using namespace tools;
    ReminderDelivery delivery;
    check(delivery.take_due().empty() && !delivery.active(), "No timer on startup");
    now_ms = static_cast<int64_t>(UINT32_MAX) - 500;
    const std::string description = "Take the \"bread\" out of the oven";
    const int first = create_reminder(1000, std::string(description));
    const int cancelled = create_reminder(500, "cancel me");
    const int repeating = create_reminder(1000, "stretch", true);
    stop_reminder(cancelled);
    stop_reminder(cancelled);
    check(get_active_reminders().size() == 2, "Stopping twice should remove only one timer");
    check(delivery.take_due().empty(), "No premature expiry before the millis rollover");
    now_ms += 999;
    check(delivery.take_due().empty(), "No premature expiry after the millis rollover");
    now_ms += 1;
    const auto due = delivery.take_due();
    check(due.size() == 2, "Return simultaneous expiries together");
    check(due[0].id == first && due[0].durationMs == 1000 && due[0].message == description && !due[0].repeat,
          "One-shot expiry owns its complete metadata");
    check(due[1].id == repeating && due[1].durationMs == 1000 && due[1].repeat, "Keep repeat metadata");
    check(delivery.active() && delivery.take_due().empty(), "Each expiry can be claimed only once");
    const auto active = get_active_reminders();
    check(active.size() == 2, "Keep one-shots until the speaker confirms delivery");
    // Both the agent request and the last queued PCM frame belong to the same turn.
    const int tea = create_reminder(1000, "tea");
    const int oven = create_reminder(2000, "oven");
    const int stop = create_reminder(2000, "cancel during speech");
    now_ms += 1500;
    check(delivery.take_due().empty(), "Do not interrupt generation");
    now_ms += 2000;
    check(delivery.take_due().empty(), "Do not interrupt playback");
    stop_reminder(stop);
    delivery.finish(DeliveryResult::Delivered);
    const auto next = delivery.take_due();
    check(next.size() == 2 && next[0].id == tea && next[1].id == oven, "Announce all other due timers next");
    delivery.finish(DeliveryResult::Delivered);
    check(delivery.take_due().empty(), "An overdue repeat cannot immediately take the microphone back");
    now_ms += 9999;
    check(delivery.take_due().empty(), "Protect the follow-up listening window");
    now_ms += 1;
    check(delivery.take_due().size() == 1, "Rearm after each repeat");
    stop_reminder(repeating);
    delivery.finish(DeliveryResult::Delivered);
    now_ms += 1000;
    check(delivery.take_due().empty() && due[1].message == "stretch", "Stop preserves the dispatched message");

    const int a = create_reminder(1000, "A", true);
    const int b = create_reminder(2000, "B", true);
    now_ms += 1000;
    check(delivery.take_due().size() == 1, "First staggered repeat");
    now_ms += 3000;
    delivery.finish(DeliveryResult::Delivered);
    check(delivery.take_due().size() == 1, "A new repeat can still announce");
    now_ms += 3000;
    delivery.finish(DeliveryResult::Delivered);
    now_ms += 9999;
    check(delivery.take_due().empty(), "Two repeats cannot alternate forever");
    ++now_ms;
    check(delivery.take_due().size() == 2, "Coalesce repeats when follow-up ends");
    delivery.finish(DeliveryResult::Failed);
    now_ms += 4999;
    check(delivery.take_due().empty(), "Failed repeats still back off");
    ++now_ms;
    check(delivery.take_due().size() == 2, "An unsuccessful repeat does not open a follow-up window");
    delivery.finish(DeliveryResult::Dismissed);
    stop_reminder(a);
    stop_reminder(b);

    const int retry = create_reminder(1000, "retry");
    now_ms += 1000;
    check(delivery.take_due().size() == 1, "Claim before failure");
    for (int delay : {5000, 20000, 60000}) {
        delivery.finish(DeliveryResult::Failed);
        now_ms += delay - 1;
        check(delivery.take_due().empty() && has_pending_reminders(), "Back off after failed generation or playback");
        ++now_ms;
        auto attempt = delivery.take_due();
        check(attempt.size() == 1 && attempt[0].id == retry, "Retry original one-shot");
    }
    delivery.finish(DeliveryResult::Failed);
    now_ms += 600000;
    check(delivery.take_due().empty() && has_pending_reminders(), "Bound repeated failures");
    retry_reminders_on_reconnect();
    check(delivery.take_due().size() == 1, "Retry on reconnect");
    delivery.finish(DeliveryResult::Dismissed);
    check(!has_pending_reminders(), "Dismissal is final");

    for (const char* name : {"one", "two", "three", "four"}) create_reminder(100, name);
    now_ms += 100;
    check(delivery.take_due().size() == 4, "Group simultaneous timers first");
    delivery.finish(DeliveryResult::Truncated);
    check(delivery.take_due().size() == 2, "Retry a truncated answer in smaller groups");
    delivery.finish(DeliveryResult::Truncated);
    auto single = delivery.take_due();
    check(single.size() == 1 && single[0].message == "one", "Split again without losing the first timer");
    delivery.finish(DeliveryResult::Truncated);
    auto second = delivery.take_due();
    check(second.size() == 1 && second[0].message == "two", "Back off a single truncated timer");
    delivery.finish(DeliveryResult::Delivered);
    check(delivery.take_due().size() == 2, "Still deliver the rest of the original batch");
    delivery.finish(DeliveryResult::Delivered);
    now_ms += 5000;
    single = delivery.take_due();
    check(single.size() == 1 && single[0].message == "one", "Only the undelivered timer remains");
    delivery.finish(DeliveryResult::Delivered);
    check(!has_pending_reminders(), "Split batch finished");

    constexpr int64_t utc = 1800000000000LL;
    std::string json;
    uint32_t version;
    const auto once = create_reminder(5000, description);
    const auto recurring = create_reminder(10000, "stretch", true);
    const auto future = create_reminder(60000, "later");
    check(!reminder_backup::snapshot(0, json, version), "Never persist a bogus deadline");
    check(reminder_backup::snapshot(utc, json, version), "Snapshot all timers");
    stop_reminder(once);
    stop_reminder(recurring);
    stop_reminder(future);
    check(reminder_backup::revision() != version, "Concurrent edits remain dirty after an old save");
    now_ms = 250; // Restart, monotonic clock reset, 35 seconds elapsed on the RTC.
    ReminderDelivery restarted;
    check(!reminder_backup::restore(0, json) && !has_pending_reminders(), "Wait for valid time");
    check(!reminder_backup::restore(utc, R"({"version":1,"timers":[[1,1000,"ok",true,1800000000010],[]]})") &&
              !has_pending_reminders(), "Reject corrupt data without partial restore");
    check(reminder_backup::restore(utc + 35000, json), "Restore after reboot");
    auto missed = restarted.take_due();
    check(missed.size() == 2 && missed[0].id == once && missed[0].message == description &&
              missed[0].missed == 1 && missed[1].missed == 3, "Batch missed timers and count repeated deadlines");
    check(reminder_backup::snapshot(utc + 35000, json, version), "Snapshot during speech");
    for (const auto& timer : get_active_reminders()) stop_reminder(timer.id);
    ReminderDelivery reboot;
    check(reminder_backup::restore(utc + 35000, json) && reboot.take_due().size() == 2,
          "A reboot during speech cannot lose the notification");
    reboot.finish(DeliveryResult::Delivered);
    now_ms += 10000;
    auto repeat = reboot.take_due();
    check(repeat.size() == 1 && repeat[0].id == recurring && !repeat[0].missed, "Resume normal repeats");
    reboot.finish(DeliveryResult::Delivered);
    stop_reminder(recurring);
    now_ms += 14999;
    check(reboot.take_due().empty(), "Future timer keeps absolute deadline");
    ++now_ms;
    auto last = reboot.take_due();
    check(last.size() == 1 && last[0].id == future && !last[0].missed, "Future timer fires normally");
    reboot.finish(DeliveryResult::Delivered);
    check(reminder_backup::snapshot(utc + 60000, json, version) && reminder_backup::restore(utc + 61000, json) &&
          !has_pending_reminders(), "Completed timers do not return on reboot");
    check(create_reminder(1000, std::string(8192, 'x')) < 0, "Reject oversized timer rather than lose the backup");

    // The MCP worker can change the list during an expiry poll. Hold time fixed while both tasks run.
    std::thread worker([] {
        for (int i = 0; i < 100; ++i) {
            const int id = create_reminder(1000, "concurrent");
            if (i % 2 == 0) stop_reminder(id);
        }
    });
    for (int i = 0; i < 100; ++i) {
        check(delivery.take_due().empty(), "Concurrent creation must respect the deadline");
        for (const auto& timer : get_active_reminders()) check(timer.message == "concurrent", "Consistent snapshot");
    }
    worker.join();
    now_ms += 1000;
    check(delivery.take_due().size() == 50, "Exactly the uncancelled timers fire");
    delivery.finish(DeliveryResult::Delivered);
    check(get_active_reminders().empty(), "Acknowledged timers are removed");
}
