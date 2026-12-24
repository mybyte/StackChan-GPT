/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <cstdint>
#include <string_view>

namespace stackchan::avatar {

// SCA1 stores the clips in this order.
enum class Emotion : uint8_t {
    Neutral,
    Happy,
    Laughing,
    Angry,
    Sad,
    Crying,
    Sleepy,
    Doubt,
    Speaking,
    Listening,
    Thinking,
    Smug,
    Wink,
    Love,
    Surprised,
    Scared,
    Confused,
    Annoyed,
    Bored,
    RollingEyes,
    Suspicious,
    Embarrassed,
    Dizzy,
    Sick,
    Cool,
    Greedy,
    Cheering,
    Waving,
    Facepalm,
    Shrug,
    ThumbsUp,
    Dancing,
    Furious,
    Evil,
    Shocked,
    Toasting,
    Count
};

// The simple face uses its closest eye pose for each full-frame animation.
struct Expression {
    std::string_view name;
    Emotion pose;
};

inline constexpr Expression expressions[] = {
    {"neutral", Emotion::Neutral},     {"happy", Emotion::Happy},       {"laughing", Emotion::Happy},
    {"angry", Emotion::Angry},         {"sad", Emotion::Sad},           {"crying", Emotion::Sad},
    {"sleepy", Emotion::Sleepy},       {"doubtful", Emotion::Doubt},    {"speaking", Emotion::Neutral},
    {"listening", Emotion::Neutral},   {"thinking", Emotion::Doubt},    {"smug", Emotion::Happy},
    {"wink", Emotion::Happy},          {"love", Emotion::Happy},        {"surprised", Emotion::Doubt},
    {"scared", Emotion::Sad},          {"confused", Emotion::Doubt},    {"annoyed", Emotion::Angry},
    {"bored", Emotion::Sleepy},        {"rollingeyes", Emotion::Doubt}, {"suspicious", Emotion::Doubt},
    {"embarrassed", Emotion::Sad},     {"dizzy", Emotion::Doubt},       {"sick", Emotion::Sad},
    {"cool", Emotion::Happy},          {"greedy", Emotion::Happy},      {"cheering", Emotion::Happy},
    {"waving", Emotion::Happy},        {"facepalm", Emotion::Sad},      {"shrug", Emotion::Doubt},
    {"thumbsup", Emotion::Happy},      {"dancing", Emotion::Happy},     {"furious", Emotion::Angry},
    {"evil", Emotion::Angry},          {"shocked", Emotion::Doubt},     {"toasting", Emotion::Happy},
};
static_assert(sizeof(expressions) / sizeof(Expression) == static_cast<size_t>(Emotion::Count));

constexpr Emotion findEmotion(std::string_view name)
{
    for (size_t i = 0; i < static_cast<size_t>(Emotion::Count); ++i) {
        if (expressions[i].name == name) return static_cast<Emotion>(i);
    }
    return Emotion::Count;
}

}  // namespace stackchan::avatar
