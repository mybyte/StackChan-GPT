// SPDX-License-Identifier: MIT
#include "openai_identity.h"

#include <cstdio>
#include <cstdlib>
#include <string>

#define CHECK(condition)                                                            \
    do {                                                                            \
        if (!(condition)) {                                                         \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
            std::exit(1);                                                           \
        }                                                                           \
    } while (false)

int main()
{
    using namespace openai_identity;

    CHECK(uuid_v4({}) == "00000000-0000-4000-8000-000000000000");
    std::array<uint8_t, 16> ones;
    ones.fill(0xff);
    CHECK(uuid_v4(ones) == "ffffffff-ffff-4fff-bfff-ffffffffffff");

    int issued = 0;
    Conversations conversations([&] { return "c" + std::to_string(++issued); });
    CHECK(!conversations.Open());
    CHECK(!conversations.Idle(1000, 1));

    // One ID from the first request until the conversation times out.
    CHECK(conversations.Current(100).conversation == "c1");
    CHECK(conversations.Current(900).conversation == "c1");
    CHECK(conversations.Current(900).predecessor.empty());
    CHECK(!conversations.Idle(599, 500));
    CHECK(conversations.Idle(600, 500));  // Requests alone do not keep it open.
    conversations.Touch(1000);
    CHECK(!conversations.Idle(1499, 500));
    CHECK(conversations.Idle(1500, 500));

    // A summary links each new ID to the one before, without restarting the quiet time.
    conversations.Continue();
    auto ids = conversations.Current(1400);
    CHECK(ids.conversation == "c2" && ids.predecessor == "c1");
    CHECK(conversations.Idle(1500, 500));
    conversations.Continue();
    ids = conversations.Current(1600);
    CHECK(ids.conversation == "c3" && ids.predecessor == "c2");

    // A timeout starts an unrelated conversation.
    conversations.End();
    CHECK(!conversations.Open());
    conversations.Continue();
    CHECK(!conversations.Open());
    ids = conversations.Current(5000);
    CHECK(ids.conversation == "c4" && ids.predecessor.empty());

    auto sent = headers("robot", ids);
    CHECK(sent.size() == 2);
    CHECK(std::string(sent[0].first) == "X-Client-Id" && sent[0].second == "robot");
    CHECK(std::string(sent[1].first) == "X-Conversation-Id" && sent[1].second == "c4");
    sent = headers("robot", {"c3", "c2"});
    CHECK(sent.size() == 3);
    CHECK(std::string(sent[2].first) == "X-Predecessor-Conversation-Id" && sent[2].second == "c2");
}
