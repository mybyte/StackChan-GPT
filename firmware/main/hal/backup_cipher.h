/* SPDX-License-Identifier: MIT */
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace backup_cipher {

using Key = std::array<uint8_t, 32>;

// Initialize PSA Crypto first. Use a distinct authenticated context (aad) for
// each field. Inputs may contain zero bytes, and outputs are cleared on error.
bool seal(const Key& key, std::string_view aad, std::string_view plain, std::string& encoded);
bool open(const Key& key, std::string_view aad, std::string_view encoded, std::string& plain);

}  // namespace backup_cipher
