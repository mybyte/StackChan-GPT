// SPDX-License-Identifier: MIT
#pragma once

#include <cJSON.h>
#include <cstddef>
#include <cstdint>
#include <string>

namespace openai_conversation {

constexpr int kDefaultCompactTokens = 30000, kMinCompactTokens = 2000, kMaxCompactTokens = 100000;
constexpr int kDefaultIdleMinutes = 5, kMinIdleMinutes = 1, kMaxIdleMinutes = 1440;
constexpr size_t kMinNewBytes     = 8 * 1024;    // New chat needed before another summary.
constexpr size_t kMaxHistoryBytes = 512 * 1024;  // Memory ceiling, whatever the token setting.
constexpr size_t kLiveHistoryBytes = 8 * 1024;   // Bounded context when replacing a voice session.

struct Limits {
    int compact_tokens = kDefaultCompactTokens;
    int idle_minutes   = kDefaultIdleMinutes;
};

// A stored setting is blank (use the default) or a whole number in range.
bool valid_setting(const std::string& text, int minimum, int maximum);
// Blank and invalid settings fall back to their defaults.
Limits limits(const std::string& compact_tokens, const std::string& idle_minutes);

// Empty when the model did not return a complete, speakable assistant message.
std::string final_answer(const cJSON* choice);

// The chat history as already serialized messages. Every request splices in the same bytes,
// so the provider's prompt cache keeps matching, and a long chat stays in one large (PSRAM)
// block instead of thousands of small ones. It only grows until it is summarized or reset.
class Conversation {
public:
    // Names the messages a summary covers.
    struct Mark {
        uint32_t revision;
        size_t bytes;
    };

    void SetLimits(Limits limits) { limits_ = limits; }
    const Limits& limits() const { return limits_; }

    // True once there is a chat and it has been quiet for the idle time.
    bool Expired(int64_t now_us) const;
    void Touch(int64_t now_us) { last_activity_us_ = now_us; }

    void Add(const std::string& user, const std::string& assistant);
    void AddAnnouncement(const std::string& assistant);
    void AppendTo(cJSON* messages) const;
    std::string LiveContext() const;
    void Clear();

    bool empty() const { return json_.empty(); }
    int turns() const { return turns_; }  // Including those a summary replaced.
    size_t bytes() const { return json_.size(); }

    // total_tokens is the API's count for the last request and reply, or 0 if unknown.
    bool NeedsCompaction(int total_tokens) const;
    // Predict whether to keep this request for a summary, without storing an unspoken answer.
    bool WillNeedCompaction(int total_tokens, const std::string& user, const std::string& assistant) const;
    Mark mark() const { return {revision_, json_.size()}; }
    // Replaces the marked messages with the summary and keeps anything added since.
    bool Compact(Mark mark, const std::string& summary);

private:
    void AppendTurn(const std::string& turn);
    bool NeedsCompactionAt(int total_tokens, size_t bytes) const;
    Limits limits_;
    std::string json_;  // "{...},{...}" without the surrounding brackets
    size_t summary_bytes_     = 0;  // How much of json_ is the last summary.
    uint32_t revision_        = 0;
    int turns_                = 0;
    int64_t last_activity_us_ = 0;
};

// The message appended to a request to have the model summarize it, so the chat can continue.
cJSON* summary_request();
// The same for a conversation that has ended: a short recap to keep for later ones.
cJSON* recap_request();

}  // namespace openai_conversation
