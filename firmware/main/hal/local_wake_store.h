// SPDX-License-Identifier: MIT
#pragma once

#include "local_wake.h"

namespace local_wake {

// Called only inside the board's exclusive SD session.
enum class CardModel { Missing, Loaded, Error };
CardModel read_model(const char* mount, Detector& candidate);
bool save_model(const char* mount, const Detector& candidate);

}  // namespace local_wake
