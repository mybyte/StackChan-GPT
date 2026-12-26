// SPDX-License-Identifier: MIT
#pragma once

#include <atomic>
#include <cstdint>

namespace reminder_clock {

// Restoration converts wall-clock deadlines to monotonic time only once.
// A plausible RTC date can still be minutes off, even without a voltage alarm.
inline std::atomic<bool> network_time_synced{false};

inline bool ready(int64_t utc_ms)
{
    return network_time_synced.load() && utc_ms >= 1704067200000LL;
}

}  // namespace reminder_clock
