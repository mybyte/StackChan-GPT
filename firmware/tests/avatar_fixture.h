// SPDX-License-Identifier: MIT
#pragma once

#include "stackchan/avatar/skins/sd/pack.h"

#include <vector>

namespace avatar_fixture {

using stackchan::avatar::Emotion;
using Bytes = std::vector<uint8_t>;

constexpr size_t ClipCount  = 36;
constexpr size_t Palette    = 8 + ClipCount * 4;
constexpr size_t Tiles      = Palette + 512;
constexpr size_t TileCount  = 257;
constexpr size_t Blocks     = Tiles + TileCount * 64;
constexpr size_t BlockCount = 258;
constexpr size_t Maps       = Blocks + BlockCount * 24;
constexpr size_t FrameBytes = 10 * 10 * 2;
static_assert(ClipCount == static_cast<size_t>(Emotion::Count));

inline void put16(Bytes& data, size_t offset, uint16_t value)
{
    data[offset]     = static_cast<uint8_t>(value);
    data[offset + 1] = static_cast<uint8_t>(value >> 8);
}

inline Bytes makePack(uint16_t neutralFrames = 64)
{
    Bytes data{'S', 'C', 'A', '1'};
    constexpr size_t animatedFrames = (ClipCount - 2) * 2;
    data.resize(Maps + (neutralFrames + animatedFrames + 1) * FrameBytes);
    put16(data, 4, TileCount);
    put16(data, 6, BlockCount);
    for (size_t i = 0; i < ClipCount; ++i) {
        const uint16_t count = i == 0 ? neutralFrames : (i == ClipCount - 1 ? 1 : 2);
        put16(data, 8 + i * 4, count);
        put16(data, 10 + i * 4, i == 0 ? 50 : 3000);
    }
    // Tile 256 has a gradient and a distinctive last pixel. Tile zero is blank.
    for (size_t i = 0; i < 256; ++i) {
        put16(data, Palette + i * 2, static_cast<uint16_t>(0x1200 + i));
    }
    for (size_t i = 0; i < 64; ++i) {
        data[Tiles + 256 * 64 + i] = static_cast<uint8_t>(192 + i);
    }
    // Reuse the gradient in two different blocks. Leave block 257 unreferenced.
    put16(data, Blocks + 256 * 24 + (4 + 2) * 2, 256);
    put16(data, Blocks + 24 + 11 * 2, 256);
    if (neutralFrames) {
        put16(data, Maps + (neutralFrames - 1) * FrameBytes + (10 + 2) * 2, 256);
    }
    // Give each intermediate clip two distinct frames. The moving tile
    // exercises both erasing the previous block and drawing the next one.
    for (size_t i = 0; i < animatedFrames; ++i) {
        put16(data, Maps + (neutralFrames + i) * FrameBytes + (i % 100) * 2, 1);
    }
    put16(data, data.size() - 2, 1);
    return data;
}

}  // namespace avatar_fixture
