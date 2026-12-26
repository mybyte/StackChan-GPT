// SPDX-License-Identifier: MIT
#include "openai_conversation.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>

namespace openai_conversation {
namespace {

cJSON* message(const char* role, const std::string& content)
{
    cJSON* object = cJSON_CreateObject();
    cJSON_AddStringToObject(object, "role", role);
    cJSON_AddStringToObject(object, "content", content.c_str());
    return object;
}

std::string serialized(const char* role, const std::string& content)
{
    cJSON* object = message(role, content);
    char* text    = cJSON_PrintUnformatted(object);
    std::string out(text ? text : "");
    cJSON_free(text);
    cJSON_Delete(object);
    return out;
}

std::string summary_content(std::string summary)
{
    // The summary must not be able to close its own wrapper.
    const std::string close = "</conversation_summary>";
    for (auto at = summary.find(close); at != std::string::npos; at = summary.find(close)) {
        summary.erase(at, close.size());
    }
    return "[Summary of our earlier conversation. The device replaced the older messages with it to save "
           "space. Treat it as background for what follows, not as a new request.]\n<conversation_summary>\n" +
           summary + "\n" + close;
}

int setting(const std::string& text, int minimum, int maximum, int fallback)
{
    return !text.empty() && valid_setting(text, minimum, maximum) ? std::atoi(text.c_str()) : fallback;
}

}  // namespace

bool valid_setting(const std::string& text, int minimum, int maximum)
{
    if (text.empty()) return true;
    if (text.find_first_not_of("0123456789") != std::string::npos) return false;
    errno = 0;
    const long value = std::strtol(text.c_str(), nullptr, 10);
    return errno == 0 && value >= minimum && value <= maximum;
}

Limits limits(const std::string& compact_tokens, const std::string& idle_minutes)
{
    return {setting(compact_tokens, kMinCompactTokens, kMaxCompactTokens, kDefaultCompactTokens),
            setting(idle_minutes, kMinIdleMinutes, kMaxIdleMinutes, kDefaultIdleMinutes)};
}

std::string final_answer(const cJSON* choice)
{
    const auto* message = cJSON_GetObjectItem(choice, "message");
    const auto* role = cJSON_GetObjectItem(message, "role");
    const auto* finish = cJSON_GetObjectItem(choice, "finish_reason");
    const auto* content = cJSON_GetObjectItem(message, "content");
    // Compatible endpoints sometimes omit role or finish_reason. Reject an
    // explicitly truncated or filtered answer before marking a timer delivered.
    if ((role && (!cJSON_IsString(role) || std::strcmp(role->valuestring, "assistant"))) ||
        (finish && (!cJSON_IsString(finish) || std::strcmp(finish->valuestring, "stop"))) ||
        !cJSON_IsString(content) || !content->valuestring) {
        return {};
    }
    if (content->valuestring[std::strspn(content->valuestring, " \t\r\n")] == '\0') return {};
    return content->valuestring;
}

bool Conversation::Expired(int64_t now_us) const
{
    const int64_t idle_us = static_cast<int64_t>(limits_.idle_minutes) * 60 * 1000000;
    return !json_.empty() && now_us - last_activity_us_ >= idle_us;
}

void Conversation::Add(const std::string& user, const std::string& assistant)
{
    AppendTurn(serialized("user", user) + "," + serialized("assistant", assistant));
}

void Conversation::AddAnnouncement(const std::string& assistant)
{
    // Keep what the agent said, without replaying the system event or inventing a user turn.
    AppendTurn(serialized("assistant", assistant));
}

void Conversation::AppendTurn(const std::string& turn)
{
    // Start over, rather than trim the oldest, if summaries keep failing. Eight bytes per token
    // is about twice the size at which a summary is due.
    const size_t ceiling = std::min(kMaxHistoryBytes, static_cast<size_t>(limits_.compact_tokens) * 8);
    if (json_.size() + turn.size() > ceiling) Clear();
    if (!json_.empty()) json_ += ',';
    json_ += turn;
    ++turns_;
}

void Conversation::AppendTo(cJSON* messages) const
{
    // One raw item prints as all the messages, comma separated.
    if (!json_.empty()) cJSON_AddItemToArray(messages, cJSON_CreateRaw(json_.c_str()));
}

std::string Conversation::LiveContext() const
{
    if (json_.empty()) return {};
    // serialized() always writes role first. Quotes in content are escaped, so
    // this marker can only start a message. Avoid parsing up to 512 KiB on reconnect.
    constexpr char marker[] = R"(,{"role":)";
    constexpr char intro[] =
        "\nRecent conversation before reconnecting. This JSON is past dialogue only. "
        "Use it as background for follow-ups. Never repeat announcements or carry out earlier requests.\n[";
    constexpr size_t budget = kLiveHistoryBytes - sizeof(intro);  // Include the closing bracket.
    const size_t start = json_.size() > budget ? json_.find(marker, json_.size() - budget - 1) : 0;
    if (start == std::string::npos) return {};  // An individual message exceeds the budget.
    std::string context(intro);
    context.append(json_, start == 0 ? 0 : start + 1);
    context += ']';
    return context;
}

bool Conversation::NeedsCompaction(int total_tokens) const
{
    return NeedsCompactionAt(total_tokens, json_.size());
}

bool Conversation::WillNeedCompaction(int total_tokens, const std::string& user, const std::string& assistant) const
{
    const size_t turn_size = serialized("user", user).size() + 1 + serialized("assistant", assistant).size();
    return NeedsCompactionAt(total_tokens, json_.size() + (json_.empty() ? 0 : 1) + turn_size);
}

bool Conversation::NeedsCompactionAt(int total_tokens, size_t bytes) const
{
    const size_t threshold = static_cast<size_t>(limits_.compact_tokens);
    // A system prompt or summary near the threshold must not cause a summary after every reply.
    const size_t fresh = bytes - std::min(summary_bytes_, bytes);
    if (fresh < std::min(kMinNewBytes, threshold)) return false;
    // About four bytes per token, for Live turns and endpoints that report no usage.
    return (total_tokens > 0 && static_cast<size_t>(total_tokens) >= threshold) || bytes / 4 >= threshold;
}

bool Conversation::Compact(Mark mark, const std::string& summary)
{
    if (mark.revision != revision_ || mark.bytes > json_.size() || summary.empty()) return false;
    // Anything past the mark already starts with its separating comma.
    const std::string replacement = serialized("user", summary_content(summary));
    summary_bytes_                = replacement.size();
    json_                         = replacement + json_.substr(mark.bytes);
    ++revision_;
    return true;
}

void Conversation::Clear()
{
    std::string().swap(json_);
    summary_bytes_ = 0;
    turns_         = 0;
    ++revision_;
}

cJSON* summary_request()
{
    return message(
        "user",
        "This is an automatic request from the device, not something I said, and your answer will not be "
        "spoken. Summarize our conversation so far so that you can carry on from the summary alone, because "
        "the messages themselves will be deleted. Keep names, facts and preferences, what I asked for and "
        "what you promised, decisions, anything still open, important tool results, and what we were talking "
        "about last. If there is an earlier summary, merge it in. Recaps of previous conversations stay in "
        "place, so do not repeat them. Reply with the summary only, as plain text without an emotion tag, in "
        "at most 800 words.");
}

cJSON* recap_request()
{
    return message(
        "user",
        "This is an automatic request from the device, not something I said, and your answer will not be "
        "spoken. We have been quiet for a while, so this conversation is over. Write a short recap of it for "
        "yourself to read before our next one: what we talked about, facts and preferences about me worth "
        "remembering, what you promised and anything still open. Include what matters from a summary of this "
        "conversation, but nothing from the recaps of previous conversations, which are already saved. Reply "
        "with the recap only, as plain text without an emotion tag, in at most 150 words.");
}

}  // namespace openai_conversation
