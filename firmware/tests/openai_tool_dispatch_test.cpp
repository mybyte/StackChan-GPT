// SPDX-License-Identifier: MIT
#include "hal/openai_tool_dispatch.h"

#include <memory>
#include <stdexcept>

namespace {
void check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}
}  // namespace

int main()
{
    using openai_tool::Dispatch;
    constexpr int64_t start = 10000000000LL;
    constexpr auto deadline = start + 5000000;

    auto old_call = std::make_shared<Dispatch>(start);
    auto queued = [old_call]() { return old_call->TryStart(start + 100000); };
    old_call->Cancel();
    old_call.reset();
    Dispatch new_call(start + 10000);
    check(!queued(), "An interrupted action stays cancelled after a new turn starts");
    check(new_call.TryStart(start + 100000), "The new turn can execute its own action");
    check(!new_call.TryStart(start + 200000), "Never run an action twice");

    Dispatch timeout(start);
    check(!timeout.Expired(deadline - 1) && timeout.Expired(deadline), "Five-second deadline");
    check(!timeout.TryStart(deadline), "A late main-loop callback cannot perform the action");
    check(openai_tool::ResultOrError({}).find("\"error\"") != std::string::npos, "Empty results are errors");
    const std::string reply = R"({"result":{"content":[]}})";
    check(openai_tool::ResultOrError(reply) == reply, "Preserve real replies");
}
