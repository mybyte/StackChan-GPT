/* SPDX-License-Identifier: MIT */
#pragma once
#include "backup_codec.h"

namespace hal_sd_backup {
enum class CardStatus { Empty, Ready, Error, PlaintextRemaining };

// Called only while the board holds an exclusive SD session.
CardStatus read_card(const char* mount, const backup_cipher::Key& key, Backup_t& out);
CardStatus save_card(const char* mount, const backup_cipher::Key& key, const Backup_t& snapshot);
} // namespace hal_sd_backup
