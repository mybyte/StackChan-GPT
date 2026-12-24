// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>

#include "../../avatar/elements/emotion.h"

namespace stackchan::avatar {

class AvatarPack {
public:
    static constexpr size_t Width    = 320;
    static constexpr size_t Height   = 240;
    static constexpr size_t MaxBytes = 768 * 1024;

    // Keep the bytes alive and immutable while playing. A failed open clears the previous pack.
    bool open(const uint8_t* data, size_t size);
    uint16_t frameCount(Emotion clip) const;
    uint16_t frameMs(Emotion clip) const;

    struct Region {
        int left = Width, top = Height, right = -1, bottom = -1;
    };

    // Pass the frame already in the buffer to skip unchanged blocks. The
    // inclusive rectangle is empty (right < left) when nothing changed.
    Region decode(Emotion clip, uint16_t frame, uint16_t* rgb565,
                  Emotion previous = Emotion::Count, uint16_t previousFrame = 0) const;

private:
    struct Animation {
        const uint8_t* frames;
        uint16_t count;
        uint16_t ms;
    };

    void decodeBlock(const uint8_t* block, uint16_t* output) const;

    static constexpr size_t ClipCount = static_cast<size_t>(Emotion::Count);
    Animation _clips[ClipCount];
    uint16_t _palette[256];
    const uint8_t* _tiles  = nullptr;
    const uint8_t* _blocks = nullptr;
};

}  // namespace stackchan::avatar
