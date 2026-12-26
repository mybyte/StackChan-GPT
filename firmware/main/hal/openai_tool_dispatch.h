// SPDX-License-Identifier: MIT
#pragma once

#include <atomic>
#include <cstdint>
#include <string>

namespace openai_tool {

inline std::string ResultOrError(std::string reply)
{
    if (reply.empty()) {
        return R"({"error":"No tool result received. Outcome unknown. Do not retry automatically."})";
    }
    return reply;
}

// One ticket per queued main-loop action. A later turn cannot revive a
// cancelled ticket, even after the protocol clears its global abort flag.
class Dispatch {
public:
    static constexpr int kTimeoutMs = 5000;
    explicit Dispatch(int64_t now_us) : deadline_us_(now_us + kTimeoutMs * 1000) {}

    bool Expired(int64_t now_us) const { return now_us >= deadline_us_; }
    bool TryStart(int64_t now_us) { return pending_.exchange(false) && !Expired(now_us); }
    void Cancel() { pending_ = false; }

private:
    const int64_t deadline_us_;
    std::atomic<bool> pending_{true};
};

}  // namespace openai_tool
