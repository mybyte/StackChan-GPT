// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <string>

namespace reminder_store {

// Keep the whole snapshot in one authenticated field, including IDs and deadlines.
constexpr size_t kMaxBytes = 8192;
enum class Status { Success, Missing, Unavailable, Error };

// Both operations mount the card. Call from a worker, outside scheduler and UI locks.
// Only Missing indicates a fresh card. A failed read always clears json.
Status read(std::string& json);
Status write(const std::string& json);

}  // namespace reminder_store
