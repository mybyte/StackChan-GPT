// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <string>
#include <vector>

// Short recaps of finished conversations, kept on the microSD card in recaps.json.
namespace recap_store {

struct Recap {
    std::string when;  // Local date and time, or empty if the clock was not set.
    std::string text;
};

constexpr size_t kMaxRecaps     = 20;
constexpr size_t kMaxRecapBytes = 4 * 1024;
constexpr size_t kPromptBytes   = 8 * 1024;  // About 2,000 tokens, at four bytes per token.

// load() and append() need the board's exclusive SD session.
// A card without recaps gives an empty list. False means the file is there but unreadable.
bool load(const char* mount, std::vector<Recap>& recaps);
// Adds the newest recap and drops the oldest beyond kMaxRecaps.
bool append(const char* mount, Recap recap);

// What a new conversation starts with: the newest recaps that fit, oldest first. Empty without any.
std::string prompt_text(const std::vector<Recap>& recaps);
// Plain text for the portal download.
std::string export_text(const std::vector<Recap>& recaps);

}  // namespace recap_store
