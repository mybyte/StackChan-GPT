// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// What every gateway request says about who sent it and which conversation it belongs to.
namespace openai_identity {

struct Ids {
    std::string conversation;
    std::string predecessor;  // The conversation whose summary this one carries on from, if any.
};

using Headers = std::vector<std::pair<const char*, std::string>>;
Headers headers(const std::string& client_id, const Ids& ids);
std::string uuid_v4(std::array<uint8_t, 16> random);

// The open conversation's IDs. Thread safe: network tests read them while the assistant runs.
class Conversations {
public:
    explicit Conversations(std::function<std::string()> new_id) : new_id_(std::move(new_id)) {}

    // The IDs for a request made now. Starts a conversation if none is open.
    Ids Current(int64_t now_us);
    // Dialogue restarts the quiet time.
    void Touch(int64_t now_us);
    // A summary replaced the history: carry on under a new ID that names the old one.
    void Continue();
    // The next request starts an unrelated conversation.
    void End();
    bool Open() const;
    bool Idle(int64_t now_us, int64_t idle_us) const;

private:
    std::function<std::string()> new_id_;
    mutable std::mutex mutex_;
    Ids ids_;
    int64_t last_activity_us_ = 0;
};

}  // namespace openai_identity
