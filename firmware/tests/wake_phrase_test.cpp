// SPDX-License-Identifier: MIT
#include "hal/wake_phrase.h"

#include <cstdlib>
#include <string_view>

namespace {
void check(std::string_view transcript, std::string_view phrase, bool expected)
{
    if (wake_phrase::matches(transcript, phrase) != expected) std::abort();
}
}

int main()
{
    check("hey Bender", "Hey Bender", true);
    check("Hey bender", "Hey Bender", true);
    check("HEY,\tBENDER!", "Hey Bender", true);
    check("\xe2\x80\x9c" "Hey Bender" "\xe2\x80\x9d", "Hey Bender", true);
    check("Hey\xc2\xa0" "Bender", "Hey Bender", true);
    check("Well, hey Bender. What time is it?", "Hey Bender", true);
    check("Hi, Stack Chan!", "Hi StackChan", true);
    check("Hi, Stack Chandler!", "Hi StackChan", false);
    check("Hi, Bender.", "Hey Bender", false);
    check("Hey big Bender", "Hey Bender", false);
    check("They Bender", "Hey Bender", false);
    check("Hey Benders", "Hey Bender", false);
    check("HeyBender", "Hey Bender", false);
    check("Hey Bender", "?!", false);
    check("", "Hey Bender", false);
}
