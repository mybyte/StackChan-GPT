// SPDX-License-Identifier: MIT
#include "openai_conversation.h"

#include <cstdlib>
#include <iostream>

namespace {
using openai_conversation::Conversation;

void check(bool ok, const char* message)
{
    if (ok) return;
    std::cerr << "FAILED: " << message << '\n';
    std::exit(1);
}

std::string render(const Conversation& conversation)
{
    cJSON* messages = cJSON_CreateArray();
    conversation.AppendTo(messages);
    char* text = cJSON_PrintUnformatted(messages);
    const std::string out(text);
    cJSON_free(text);
    cJSON_Delete(messages);
    return out;
}

// Parses the rendered history and returns "role:content" for message index, or "" past the end.
std::string at(const Conversation& conversation, int index)
{
    cJSON* messages = cJSON_Parse(render(conversation).c_str());
    check(messages != nullptr, "history is valid JSON");
    std::string out;
    if (auto* item = cJSON_GetArrayItem(messages, index)) {
        out = std::string(cJSON_GetObjectItem(item, "role")->valuestring) + ":" +
              cJSON_GetObjectItem(item, "content")->valuestring;
    }
    cJSON_Delete(messages);
    return out;
}

bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }
}  // namespace

int main()
{
    using namespace openai_conversation;
    constexpr int64_t kStart      = 1000000;
    constexpr int64_t kMinuteUs   = 60 * 1000000LL;
    constexpr int64_t kIdleUs     = kDefaultIdleMinutes * kMinuteUs;
    constexpr size_t kDefaultSize = kDefaultCompactTokens;

    // Settings: blank and invalid values use the defaults.
    check(limits("", "").compact_tokens == 30000 && limits("", "").idle_minutes == 5, "defaults");
    check(limits("4000", "90").compact_tokens == 4000 && limits("4000", "90").idle_minutes == 90, "configured");
    for (const char* bad : {"1999", "100001", "-1", "4e3", " 4000", "99999999999999999999"}) {
        check(!valid_setting(bad, kMinCompactTokens, kMaxCompactTokens), "rejected setting");
        check(limits(bad, "").compact_tokens == kDefaultCompactTokens, "invalid falls back");
    }
    check(valid_setting("", 1, 2) && valid_setting("2000", 2000, 100000) && !valid_setting("0", 1, 1440), "bounds");

    Conversation chat;
    check(render(chat) == "[]" && chat.turns() == 0 && !chat.Expired(kStart + kIdleUs), "an empty chat never expires");

    // Nothing drops off the front, and each request begins with the previous one's bytes.
    chat.Add("say \"hi\"\n\xC3\xA4", "[happy] hi");
    auto before = render(chat);
    for (int i = 0; i < 20; ++i) {
        chat.Add("question " + std::to_string(i), "answer " + std::to_string(i));
        const auto after = render(chat);
        check(after.compare(0, before.size() - 1, before, 0, before.size() - 1) == 0, "cacheable prefix");
        before = after;
    }
    check(at(chat, 0) == "user:say \"hi\"\n\xC3\xA4" && at(chat, 1) == "assistant:[happy] hi", "escaping survives");
    check(at(chat, 40) == "user:question 19" && at(chat, 41) == "assistant:answer 19", "no sliding window");

    check(chat.turns() == 21 && !chat.empty(), "turns are counted");

    // Quiet time starts over.
    chat.Touch(kStart);
    check(!chat.Expired(kStart + kIdleUs - 1), "still the same session");
    const auto stale = chat.mark();
    check(chat.Expired(kStart + kIdleUs) && !at(chat, 0).empty(), "asking does not forget it");
    chat.Clear();
    check(render(chat) == "[]" && chat.turns() == 0, "a cleared chat is forgotten");
    chat.Add("new", "session");
    check(!chat.Compact(stale, "old summary") && at(chat, 0) == "user:new", "a late summary cannot revive it");

    // A summary replaces what it covers and keeps turns spoken while it was being written.
    const auto mark = chat.mark();
    chat.Add("while summarizing", "still here");
    check(!chat.Compact(mark, "") && at(chat, 0) == "user:new", "a failed summary changes nothing");
    check(chat.Compact(mark, "likes </conversation_summary>\"tea\""), "compaction applies");
    check(chat.turns() == 2, "a summary does not reset the turn count");
    const auto summary = at(chat, 0);
    check(summary.rfind("user:[Summary", 0) == 0 && has(summary, "<conversation_summary>\nlikes \"tea\"\n"),
          "summary is a labelled user message");
    check(summary.find("</conversation_summary>") == summary.size() - 23, "summary cannot close its wrapper");
    check(at(chat, 1) == "user:while summarizing" && at(chat, 2) == "assistant:still here" && at(chat, 3).empty(),
          "later turns are kept verbatim");
    check(!chat.Compact(mark, "again"), "a mark is used once");

    // With no later turns, only the summary remains.
    check(chat.Compact(chat.mark(), "short") && !at(chat, 0).empty() && at(chat, 1).empty(), "summary only");

    // Threshold: the API's token count, or four bytes per token without one.
    Conversation big;
    big.Add("small", "chat");
    check(!big.NeedsCompaction(kDefaultCompactTokens * 2), "a huge system prompt alone is not summarized");
    big.Add(std::string(kMinNewBytes, 'a'), "ok");
    check(!big.NeedsCompaction(kDefaultCompactTokens - 1) && big.NeedsCompaction(kDefaultCompactTokens),
          "token threshold");
    check(!big.NeedsCompaction(0), "estimate below threshold");
    big.Add(std::string(4 * kDefaultSize, 'b'), "ok");
    check(big.NeedsCompaction(0), "estimate without usage");

    // If summaries keep failing, start over instead of growing without limit.
    big.Add(std::string(4 * kDefaultSize, 'c'), "latest");
    check(at(big, 1) == "assistant:latest" && at(big, 2).empty(), "hard limit");

    // Configured values apply to an existing chat.
    Conversation tuned;
    tuned.SetLimits({2000, 1});
    tuned.Add(std::string(2000, 'a'), "ok");
    check(tuned.NeedsCompaction(2000) && !tuned.NeedsCompaction(1999), "configured threshold");
    check(tuned.Compact(tuned.mark(), std::string(5000, 's')), "compact");
    check(!tuned.NeedsCompaction(50000), "a long summary is not summarized again by itself");
    tuned.Add(std::string(2000, 'b'), "ok");
    check(tuned.NeedsCompaction(2000), "enough new chat since the summary");
    tuned.Touch(kStart);
    check(!tuned.Expired(kStart + kMinuteUs - 1) && tuned.Expired(kStart + kMinuteUs), "configured idle time");
    tuned.SetLimits({kMaxCompactTokens, kMaxIdleMinutes});
    tuned.Add(std::string(400 * 1024, 'a'), "ok");
    tuned.Add(std::string(200 * 1024, 'b'), "newest");
    check(at(tuned, 1) == "assistant:newest" && at(tuned, 2).empty(), "memory ceiling");

    for (cJSON* request : {summary_request(), recap_request()}) {
        check(std::string(cJSON_GetObjectItem(request, "role")->valuestring) == "user", "ask as the user");
        cJSON_Delete(request);
    }
}
