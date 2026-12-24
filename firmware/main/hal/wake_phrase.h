// SPDX-License-Identifier: MIT
#pragma once

#include <string>
#include <string_view>

namespace wake_phrase {

inline std::string normalize(std::string_view text)
{
    // Pad both ends so a phrase can only match at word boundaries.
    std::string words(" ");
    for (size_t i = 0; i < text.size(); ++i) {
        auto c = static_cast<unsigned char>(text[i]);
        const bool unicode_space = c == 0xc2 && i + 1 < text.size() &&
                                   static_cast<unsigned char>(text[i + 1]) == 0xa0;
        const bool unicode_punctuation = c == 0xe2 && i + 2 < text.size() &&
                                         static_cast<unsigned char>(text[i + 1]) == 0x80;
        if (unicode_space || unicode_punctuation) {
            i += unicode_space ? 1 : 2;
            c = ' ';
        }
        if (c >= 'A' && c <= 'Z') {
            words += static_cast<char>(c - 'A' + 'a');
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 0x80) {
            words += static_cast<char>(c);
        } else if (words.back() != ' ') {
            words += ' ';
        }
    }
    if (words.back() != ' ') words += ' ';
    return words;
}

inline bool matches(std::string_view transcript, std::string_view phrase)
{
    const auto expected = normalize(phrase);
    if (expected.size() <= 1) return false;
    const auto spoken = normalize(transcript);
    if (spoken.find(expected) != std::string::npos) return true;
    // Transcription providers can split the built-in name into two words.
    return expected == " hi stackchan " && spoken.find(" hi stack chan ") != std::string::npos;
}

}  // namespace wake_phrase
