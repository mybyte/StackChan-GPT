// SPDX-License-Identifier: MIT
#include "openai_prompt.h"

#include <cstdlib>
#include <iostream>

namespace {
void check(bool ok, const char* message)
{
    if (ok) return;
    std::cerr << "FAILED: " << message << '\n';
    std::exit(1);
}

std::string field(cJSON* object, const char* name)
{
    auto* value = cJSON_GetObjectItemCaseSensitive(object, name);
    check(cJSON_IsString(value), name);
    return value->valuestring;
}
}  // namespace

int main()
{
    using namespace openai_prompt;
    check(time_prefix(0).empty() && time_prefix(1704067199).empty(), "omit unset clock");
    const auto first = time_prefix(1704067200);
    const auto next = time_prefix(1704067201);
    const std::string label = "Current local date and time: ";
    check(local_date_time(0).empty(), "an unset clock has no local time");
    check(first == label + local_date_time(1704067200) + "\n" &&
          next == label + local_date_time(1704067201) + "\n", "tool and prompt use the same local clock");
    check(first.rfind(label, 0) == 0 && first.size() == label.size() + 26, "timestamp length");
    const auto iso = first.substr(label.size());
    check(iso[4] == '-' && iso[7] == '-' && iso[10] == 'T' && iso[13] == ':' && iso[16] == ':' &&
          (iso[19] == '+' || iso[19] == '-') && iso[22] == ':' && iso.back() == '\n', "ISO date and offset");
    check(first != next && next.substr(label.size() + 17, 2) == "01", "clock refreshed each second");

    const std::string base = "Personal prompt with \"quotes\".\n" + std::string(66000, 'a');
    for (const auto& prefix : {std::string{}, first, next}) {
        const auto instructions = prefix + base;
        auto* message = system_message(instructions);
        check(field(message, "role") == "system" && field(message, "content") == instructions, "chat prompt");
        cJSON_Delete(message);

        auto* event = realtime_response(instructions);
        check(field(event, "type") == "response.create", "Realtime event");
        check(field(cJSON_GetObjectItem(event, "response"), "instructions") == instructions, "complete override");
        cJSON_Delete(event);
    }

    auto* update = live_clock_update(next);
    check(field(update, "type") == "session.instructions.append" && field(update, "content") == next,
          "refresh Live time without replacing the conversation");
    check(cJSON_IsNull(cJSON_GetObjectItem(update, "delegation_id")), "session-wide context");
    cJSON_Delete(update);

    update = live_delegation_update(next);
    auto* session = cJSON_GetObjectItem(update, "session");
    auto* delegation = cJSON_GetObjectItem(session, "delegation");
    auto* responses = cJSON_GetObjectItem(delegation, "responses");
    check(field(update, "type") == "session.update" && field(delegation, "type") == "responses", "Live backend");
    check(cJSON_GetArraySize(responses) == 1 && field(responses, "instructions") == next + delegation_instructions(""),
          "timestamp delegated tools without changing model or tool selection");
    cJSON_Delete(update);
}
