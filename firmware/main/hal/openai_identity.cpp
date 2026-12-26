// SPDX-License-Identifier: MIT
#include "openai_identity.h"

namespace openai_identity {

Headers headers(const std::string& client_id, const Ids& ids)
{
    Headers result{{"X-Client-Id", client_id}, {"X-Conversation-Id", ids.conversation}};
    if (!ids.predecessor.empty()) result.emplace_back("X-Predecessor-Conversation-Id", ids.predecessor);
    return result;
}

std::string uuid_v4(std::array<uint8_t, 16> random)
{
    random[6] = (random[6] & 0x0F) | 0x40;  // Version 4
    random[8] = (random[8] & 0x3F) | 0x80;  // RFC 4122 variant
    constexpr char hex[] = "0123456789abcdef";
    std::string text;
    text.reserve(36);
    for (size_t i = 0; i < random.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) text += '-';
        text += hex[random[i] >> 4];
        text += hex[random[i] & 0x0F];
    }
    return text;
}

Ids Conversations::Current(int64_t now_us)
{
    const std::lock_guard<std::mutex> lock(mutex_);
    if (ids_.conversation.empty()) {
        ids_.conversation = new_id_();
        last_activity_us_ = now_us;
    }
    return ids_;
}

void Conversations::Touch(int64_t now_us)
{
    const std::lock_guard<std::mutex> lock(mutex_);
    last_activity_us_ = now_us;
}

void Conversations::Continue()
{
    const std::lock_guard<std::mutex> lock(mutex_);
    if (ids_.conversation.empty()) return;
    ids_.predecessor  = std::move(ids_.conversation);
    ids_.conversation = new_id_();
}

void Conversations::End()
{
    const std::lock_guard<std::mutex> lock(mutex_);
    ids_ = {};
}

bool Conversations::Open() const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    return !ids_.conversation.empty();
}

bool Conversations::Idle(int64_t now_us, int64_t idle_us) const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    return !ids_.conversation.empty() && now_us - last_activity_us_ >= idle_us;
}

}  // namespace openai_identity
