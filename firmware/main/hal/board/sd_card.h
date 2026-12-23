// SPDX-License-Identifier: MIT
#pragma once

#include <functional>

namespace hal_bridge {

// Serializes card access, mounts the microSD for the callback, then unmounts.
// Returns false without running the callback when mounting fails.
bool board_sd_card_session(const std::function<void(const char* mount_point)>& fn);

}  // namespace hal_bridge
