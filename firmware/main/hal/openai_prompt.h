// SPDX-License-Identifier: MIT
#pragma once

#include <cJSON.h>
#include <ctime>
#include <string>

namespace openai_prompt {

// Empty until the device has a plausible RTC or network time.
std::string local_date_time(std::time_t now = std::time(nullptr));
std::string time_prefix(std::time_t now = std::time(nullptr));

// Both builders borrow the supplied instructions until the JSON is deleted.
cJSON* system_message(const std::string& instructions);
cJSON* realtime_response(const std::string& instructions);

cJSON* live_clock_update(const std::string& prefix);
cJSON* live_delegation_update(const std::string& prefix);
std::string delegation_instructions(const std::string& prefix);

}  // namespace openai_prompt
