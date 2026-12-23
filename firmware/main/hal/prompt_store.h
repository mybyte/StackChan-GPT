// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace prompt_store {

enum class Status { Ready, Missing, Unavailable, Invalid, TooLarge, Error };

// Call while holding the board's exclusive SD session. The read budget excludes
// an optional UTF-8 BOM. All other bytes, including line endings, are preserved.
bool valid(std::string_view text);
Status read(const char* mount, std::string& out, size_t max_bytes = SIZE_MAX);
// Validate the full file before sending any bytes. The optional time check also
// covers validation and read-back while the card shares pins with the display.
using Expired = std::function<bool()>;
Status read_stream(const char* mount, const std::function<bool(const char*, size_t)>& send,
                   const Expired& expired = {});
Status probe(const char* mount);
// True only when the legacy text is safely represented by the file on this card.
bool migrate(const char* mount, std::string_view legacy);
Status write(const char* mount, std::string_view text);
// receive writes up to the requested count and returns the number of bytes
// supplied. Zero or a negative result aborts the replacement.
Status write_stream(const char* mount, size_t size, const std::function<int(char*, size_t)>& receive,
                    const Expired& expired = {});

}  // namespace prompt_store
