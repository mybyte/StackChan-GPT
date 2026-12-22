/* SPDX-License-Identifier: MIT */
#pragma once
#include "backup_cipher.h"
#include "hal_sd_backup.h"

namespace hal_sd_backup {
enum class Format { Invalid, Legacy, Encrypted };
bool encode(const Backup_t& backup, const backup_cipher::Key& key, std::string& json);
Format decode(const std::string& json, const backup_cipher::Key& key, Backup_t& out);
bool same_settings(const Backup_t& a, const Backup_t& b);
} // namespace hal_sd_backup
