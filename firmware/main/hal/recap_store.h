// SPDX-License-Identifier: MIT
#pragma once

#include "backup_cipher.h"

#include <cstddef>
#include <string>
#include <vector>

// Short recaps of finished conversations, kept on the microSD card in recaps.json. Each one is
// sealed with a key that stays in the robot, so the card alone does not reveal them.
namespace recap_store {

struct Recap {
    std::string when;  // Local date and time, or empty if the clock was not set.
    std::string text;
};

constexpr size_t kMaxRecaps     = 20;
constexpr size_t kMaxRecapBytes = 4 * 1024;
constexpr size_t kPromptBytes   = 8 * 1024;  // About 2,000 tokens, at four bytes per token.

// load(), append() and protect() need the board's exclusive SD session.
// A card without recaps gives an empty list. False means the file is there but unreadable.
bool load(const char* mount, const backup_cipher::Key& key, std::vector<Recap>& recaps);
// Adds the newest recap and drops the oldest beyond kMaxRecaps.
bool append(const char* mount, const backup_cipher::Key& key, Recap recap);
// Seals recaps that an earlier build saved in the open and removes the plain copies.
bool protect(const char* mount, const backup_cipher::Key& key);

// What a new conversation starts with: the newest recaps that fit, oldest first. Empty without any.
std::string prompt_text(const std::vector<Recap>& recaps);
// Plain text for the portal download.
std::string export_text(const std::vector<Recap>& recaps);

}  // namespace recap_store
