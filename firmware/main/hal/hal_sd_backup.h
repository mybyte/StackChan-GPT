/*
 * SPDX-FileCopyrightText: 2026 StackChan-GPT Contributors
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include "hal_openai.h"
#include "admin_security.h"
#include "backup_cipher.h"
#include <memory>
#include <string>
#include <vector>

// Key storage is separate from both the ordinary settings NVS and the SD card.
namespace hal_sd_backup {

void init_key();

// The key that protects private files on the card, or nullptr if this robot has none.
const backup_cipher::Key* card_key();

struct WifiCredential_t {
    std::string ssid;
    std::string password;
};

struct Backup_t {
    std::vector<WifiCredential_t> wifi;
    OpenaiConfig_t openai;  // Only fields that were explicitly stored; empty fields mean "unset".
    std::unique_ptr<admin::Identity> identity;
    std::string activation;  // Versioned settings, encrypted as a single profile on the card.
};

struct LoadResult_t {
    bool cardPresent = false;
    bool hasBackup   = false;
    bool promptMigrated = false;
    Backup_t backup;
};

LoadResult_t load(std::string_view old_prompt);

// Snapshots the current NVS state and writes it to the card from a background task.
void request_save();

}  // namespace hal_sd_backup
