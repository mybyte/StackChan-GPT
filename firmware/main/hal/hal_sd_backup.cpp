/*
 * SPDX-FileCopyrightText: 2026 StackChan-GPT Contributors
 *
 * SPDX-License-Identifier: MIT
 */
#include "hal_sd_backup.h"
#include "admin_identity_store.h"
#include "backup_key.h"
#include "backup_store.h"
#include "wake_activation.h"
#include "prompt_store.h"
#include "recap_store.h"
#include "board/hal_bridge.h"
#include "local_wake.h"
#include <ssid_manager.h>
#include <mooncake_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mutex>

namespace hal_sd_backup {
namespace {

constexpr std::string_view kTag = "HAL-SDBackup";
backup_cipher::Key device_key;
bool key_ready = false;
std::mutex card_mutex;
std::mutex worker_mutex;
bool worker_running = false;
bool save_pending   = false;
// The stack must be internal because saving reads NVS. A save used 5.2 KB of it in the emulator.
constexpr uint32_t kSaveStack = 8192;

void report(CardStatus status)
{
    if (status == CardStatus::Error) {
        mclog::tagWarn(kTag, "SD backup unavailable or authentication failed. Check the original backup key and card");
    } else if (status == CardStatus::PlaintextRemaining) {
        mclog::tagWarn(kTag, "Check SD card for unmatched or read-only legacy plaintext files");
    }
}

void save_now()
{
    Backup_t snapshot;
    for (const auto& item : SsidManager::GetInstance().GetSsidList()) {
        snapshot.wifi.push_back({item.ssid, item.password});
    }
    snapshot.openai = hal_openai::get_stored_config();
    snapshot.activation = wake_activation::stored_settings();
    snapshot.identity = std::make_unique<admin::Identity>();
    switch (admin::read_identity(*snapshot.identity)) {
        case admin::IdentityState::Valid: break;
        case admin::IdentityState::Missing: snapshot.identity.reset(); break;
        case admin::IdentityState::Error:
            mclog::tagWarn(kTag, "Cannot read HTTPS identity, preserving SD backup");
            return;
    }
    std::lock_guard<std::mutex> guard(card_mutex);
    hal_bridge::board_sd_card_session([&](const char* mount) {
        report(save_card(mount, device_key, snapshot));
    });
}

// Saves are rare, so the task and its stack exist only until there is nothing left to save.
void save_task(void*)
{
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1500));  // Collect changes made close together.
        {
            std::lock_guard<std::mutex> lock(worker_mutex);
            save_pending = false;
        }
        save_now();
        std::lock_guard<std::mutex> lock(worker_mutex);
        if (!save_pending) {
            worker_running = false;
            break;
        }
    }
    vTaskDelete(nullptr);
}

} // namespace

void init_key()
{
    key_ready = backup_key::load_or_create(device_key);
    if (!key_ready) {
        mclog::tagWarn(kTag, "SD backup disabled. Check the backup_key partition and firmware partition table");
    }
}

const backup_cipher::Key* card_key()
{
    return key_ready ? &device_key : nullptr;
}

LoadResult_t load(std::string_view old_prompt)
{
    LoadResult_t result;
    {
        std::lock_guard<std::mutex> guard(card_mutex);
        result.cardPresent = hal_bridge::board_sd_card_session([&](const char* mount) {
            // The wake model and prompt are independent of encrypted settings.
            local_wake::load_from_card(mount);
            if (key_ready) {
                const auto status = read_card(mount, device_key, result.backup);
                report(status);
                result.hasBackup = status == CardStatus::Ready || status == CardStatus::PlaintextRemaining;
                if (!recap_store::protect(mount, device_key)) {
                    mclog::tagWarn(kTag, "Could not encrypt the recaps on the SD card");
                }
            }
            const std::string_view legacy = old_prompt.empty() ? std::string_view(result.backup.openai.legacySystemPrompt)
                                                               : old_prompt;
            if (!legacy.empty()) {
                result.promptMigrated = prompt_store::migrate(mount, legacy);
                if (!result.promptMigrated) {
                    mclog::tagWarn(kTag, "Keeping the legacy prompt until the SD prompt can be saved");
                }
            }
        });
    }
    if (!result.cardPresent) local_wake::load_from_card(nullptr);
    if (result.hasBackup && result.backup.identity) {
        auto current = std::make_unique<admin::Identity>();
        const auto state = admin::read_identity(*current);
        if (state == admin::IdentityState::Error ||
            (state == admin::IdentityState::Missing && !admin::restore_identity(*result.backup.identity))) {
            mclog::tagWarn(kTag, "Could not restore HTTPS identity");
        }
    }
    return result;
}

void request_save()
{
    if (!key_ready) return;
    std::lock_guard<std::mutex> lock(worker_mutex);
    save_pending = true;
    if (worker_running) return;
    worker_running =
        xTaskCreate(save_task, "sd_backup", kSaveStack, nullptr, tskIDLE_PRIORITY + 1, nullptr) == pdPASS;
    if (!worker_running) {
        mclog::tagWarn(kTag, "Could not start SD backup task. The next change will try again");
    }
}

} // namespace hal_sd_backup
