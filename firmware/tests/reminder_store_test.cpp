// SPDX-License-Identifier: MIT
#include "reminder_store.h"
#include "reminder_clock.h"
#include "openai_prompt.h"

#include "board/sd_card.h"
#include "hal_sd_backup.h"

#include <psa/crypto.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>

namespace {
namespace fs = std::filesystem;
const fs::path card = "timer-card-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
const fs::path path = card / "timers.enc";
const fs::path tmp  = card / "timers.enc.tmp";
const fs::path part = card / "timers.enc.part";
bool mounted = true;
int64_t clock_ms = 0;
const backup_cipher::Key* active_key = nullptr;

void check(bool ok, const char* message)
{
    if (ok) return;
    std::cerr << "FAILED: " << message << '\n';
    std::exit(1);
}

std::string stored()
{
    std::ifstream in(path, std::ios::binary);
    check(in.good(), "open snapshot");
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void put(const fs::path& target, const std::string& data)
{
    std::ofstream out(target, std::ios::binary);
    out << data;
    out.close();
    check(out.good(), "write fixture");
}
}  // namespace

extern "C" int64_t esp_timer_get_time() { return clock_ms * 1000; }

bool hal_bridge::board_sd_card_session(const std::function<void(const char*)>& fn)
{
    if (mounted) fn(card.string().c_str());
    return mounted;
}

const backup_cipher::Key* hal_sd_backup::card_key()
{
    return active_key;
}

int main()
{
    using reminder_store::Status;
    check(psa_crypto_init() == PSA_SUCCESS, "crypto starts");
    check(fs::create_directory(card), "create card");
    const backup_cipher::Key key{1, 2, 3}, other{4, 5, 6};
    const std::string first = R"([{"message":"Tee \"fertig\"","due":1800000100}])";
    const std::string second = R"([{"message":"Check bread","due":1800000200}])";
    std::string loaded = "stale";
    check(reminder_store::read(loaded) == Status::Unavailable && loaded.empty() &&
              reminder_store::write(first) == Status::Unavailable && fs::is_empty(card),
          "no key never writes plaintext");
    active_key = &key;
    mounted = false;
    check(reminder_store::read(loaded) == Status::Unavailable && reminder_store::write(first) == Status::Unavailable &&
              fs::is_empty(card), "no card");
    mounted = true;
    check(reminder_store::read(loaded) == Status::Missing && loaded.empty(), "fresh card");
    put(part, "enc:v1:001");
    check(reminder_store::read(loaded) == Status::Missing && loaded.empty(), "interrupted first save is uncommitted");
    check(reminder_store::write(first) == Status::Success && reminder_store::read(loaded) == Status::Success &&
              loaded == first && !fs::exists(part) && !fs::exists(tmp), "retry after interrupted first save");
    const auto sealed = stored();
    check(sealed.find("enc:v1:") == 0 && sealed.find("fertig") == std::string::npos &&
              sealed.find("message") == std::string::npos && sealed.find("due") == std::string::npos,
          "the entire snapshot is sealed");
    check(reminder_store::write(first) == Status::Success && stored() == sealed, "unchanged snapshot skips write");

    active_key = &other;
    check(reminder_store::read(loaded) == Status::Error && loaded.empty() &&
              reminder_store::write(second) == Status::Error && stored() == sealed,
          "wrong robot cannot read or overwrite the snapshot");
    fs::rename(path, tmp);
    check(reminder_store::read(loaded) == Status::Error && loaded.empty() &&
              reminder_store::write(second) == Status::Error && !fs::exists(path) && fs::exists(tmp),
          "wrong robot cannot replace the only verified staging file");
    active_key = &key;
    check(reminder_store::read(loaded) == Status::Success && loaded == first && stored() == sealed,
          "original robot can still recover the staging file");
    put(tmp, sealed.substr(0, sealed.size() / 2));
    check(reminder_store::read(loaded) == Status::Success && loaded == first, "partial save leaves original intact");
    check(reminder_store::write(second) == Status::Success, "replace after partial save");
    fs::rename(path, tmp);
    check(reminder_store::read(loaded) == Status::Success && loaded == second && !fs::exists(tmp),
          "recover a power cut between unlink and rename");
    check(reminder_store::write("[]") == Status::Success && reminder_store::read(loaded) == Status::Success &&
              loaded == "[]" && !fs::exists(tmp), "clearing all reminders does not revive expired ones");

    // Exercise the real scheduler, envelope, card, startup import and agent prompt together.
    constexpr int64_t epoch = 1800000000000LL;
    const int tea = tools::create_reminder(10000, "Earl Grey");
    const int stretch = tools::create_reminder(15000, "stretch", true);
    uint32_t version;
    check(tools::reminder_backup::snapshot(epoch, loaded, version) &&
          reminder_store::write(loaded) == Status::Success && stored().find("Earl Grey") == std::string::npos,
          "persist encrypted timer snapshot");
    tools::stop_reminder(tea);
    tools::stop_reminder(stretch);
    clock_ms = 220;
    check(!reminder_clock::ready(epoch - 1200000), "a plausible RTC twenty minutes slow cannot start recovery");
    reminder_clock::network_time_synced.store(true);
    check(!reminder_clock::ready(0), "reject an unset wall clock");
    check(reminder_clock::ready(epoch + 49000) && reminder_store::read(loaded) == Status::Success &&
              tools::reminder_backup::restore(epoch + 49000, loaded),
          "boot from the SD snapshot");
    tools::ReminderDelivery delivery;
    const auto batch = delivery.take_due();
    check(batch.size() == 2 && batch[0].id == tea && batch[1].missed == 3, "recover overdue one-shot and repeat");
    auto* event = openai_prompt::timer_event(batch);
    const std::string text = cJSON_GetObjectItem(event, "content")->valuestring;
    cJSON_Delete(event);
    check(text.find("Earl Grey") != std::string::npos && text.find("stretch") != std::string::npos &&
          text.find("\"missed_count\":3") != std::string::npos, "one catch-up includes both missed descriptions");
    delivery.finish(tools::DeliveryResult::Delivered);
    check(tools::reminder_backup::snapshot(epoch + 49000, loaded, version) &&
          reminder_store::write(loaded) == Status::Success, "save acknowledgement");
    tools::stop_reminder(stretch);
    check(reminder_store::read(loaded) == Status::Success && tools::reminder_backup::restore(epoch + 50000, loaded) &&
          tools::get_active_reminders().size() == 1 && tools::get_active_reminders().front().id == stretch,
          "only the future repeat survives the next reboot");

    const auto largest = "[" + std::string(reminder_store::kMaxBytes - 2, ' ') + "]";
    check(reminder_store::write(largest) == Status::Success &&
              reminder_store::write(largest + " ") == Status::Error && reminder_store::write("") == Status::Error &&
              reminder_store::read(loaded) == Status::Success && loaded == largest, "snapshot size bound");
    std::string recap;
    check(backup_cipher::seal(key, "v1:recap", first, recap), "create unrelated sealed data");
    const std::string damaged = sealed.substr(0, sealed.size() - 1) + (sealed.back() == 'a' ? "b" : "a");
    for (const auto& bad : {first, damaged, recap, std::string(20000, 'a')}) {
        put(path, bad);
        loaded = "stale";
        check(reminder_store::read(loaded) == Status::Error && loaded.empty() &&
                  reminder_store::write(second) == Status::Error && stored() == bad,
              "plain, damaged, unrelated or oversized data is rejected and preserved");
    }
    fs::remove(path);
    fs::remove(card);
}
