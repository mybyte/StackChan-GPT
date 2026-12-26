/* SPDX-License-Identifier: MIT */
#pragma once

#include "backup_cipher.h"

#include <array>
#include <cstdint>

namespace backup_key {

// Call once at boot, before the ADC, Wi-Fi or Bluetooth are in use.
// Initializes PSA and clears out on failure. Never erases the key partition.
bool load_or_create(backup_cipher::Key& out);

// Not thread safe, so seal only inside the exclusive SD session. A failed write still consumes its nonce.
bool next_nonce(std::array<uint8_t, 12>& out);

}  // namespace backup_key
