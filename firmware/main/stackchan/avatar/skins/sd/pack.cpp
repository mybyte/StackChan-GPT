// SPDX-License-Identifier: MIT
#include "pack.h"

#include <algorithm>
#include <cstring>

namespace stackchan::avatar {
namespace {

constexpr size_t TileSize    = 8;
constexpr size_t TileBytes   = TileSize * TileSize;
constexpr size_t BlockWidth  = 4 * TileSize;
constexpr size_t BlockHeight = 3 * TileSize;
constexpr size_t BlockBytes  = 4 * 3 * 2;
constexpr size_t FrameBytes  = (AvatarPack::Width / BlockWidth) * (AvatarPack::Height / BlockHeight) * 2;

uint16_t read16(const uint8_t* p)
{
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

}  // namespace

bool AvatarPack::open(const uint8_t* data, size_t size)
{
    _tiles = nullptr;
    constexpr size_t headerBytes = 8 + ClipCount * 4;
    constexpr size_t tileOffset  = headerBytes + sizeof(_palette);
    if (!data || size < tileOffset || size > MaxBytes || std::memcmp(data, "SCA1", 4) != 0) {
        return false;
    }

    const size_t tileCount = read16(data + 4);
    if (!tileCount || tileCount > (size - tileOffset) / TileBytes) {
        return false;
    }

    const size_t blockOffset = tileOffset + tileCount * TileBytes;
    const size_t blockCount  = read16(data + 6);
    if (!blockCount || blockCount > (size - blockOffset) / BlockBytes) {
        return false;
    }

    const size_t mapOffset = blockOffset + blockCount * BlockBytes;
    size_t offset          = mapOffset;
    const uint8_t* entry   = data + 8;
    for (auto& clip : _clips) {
        clip.count = read16(entry);
        clip.ms    = read16(entry + 2);
        entry += 4;
        if (clip.count < 1 || clip.count > 64 || clip.ms < 50 || clip.ms > 3000 ||
            clip.count > (size - offset) / FrameBytes) {
            return false;
        }
        clip.frames = data + offset;
        offset += clip.count * FrameBytes;
    }
    if (offset != size) {
        return false;
    }

    // Validate both levels of references once so playback needs no bounds checks per pixel.
    for (size_t pos = blockOffset; pos < mapOffset; pos += 2) {
        if (read16(data + pos) >= tileCount) {
            return false;
        }
    }
    for (size_t pos = mapOffset; pos < size; pos += 2) {
        if (read16(data + pos) >= blockCount) {
            return false;
        }
    }
    for (auto& color : _palette) {
        color = read16(entry);
        entry += 2;
    }
    _tiles  = data + tileOffset;
    _blocks = data + blockOffset;
    return true;
}

uint16_t AvatarPack::frameCount(Emotion clip) const
{
    const size_t index = static_cast<size_t>(clip);
    return _tiles && index < ClipCount ? _clips[index].count : 0;
}

uint16_t AvatarPack::frameMs(Emotion clip) const
{
    const size_t index = static_cast<size_t>(clip);
    return _tiles && index < ClipCount ? _clips[index].ms : 0;
}

AvatarPack::Region AvatarPack::decode(Emotion clip, uint16_t frame, uint16_t* rgb565,
                                      Emotion previous, uint16_t previousFrame) const
{
    Region dirty;
    if (!rgb565 || frame >= frameCount(clip)) {
        return dirty;
    }
    const uint8_t* map = _clips[static_cast<size_t>(clip)].frames + frame * FrameBytes;
    const uint8_t* old = previousFrame < frameCount(previous)
                             ? _clips[static_cast<size_t>(previous)].frames + previousFrame * FrameBytes
                             : nullptr;
    size_t index = 0;
    for (size_t y = 0; y < Height; y += BlockHeight) {
        for (size_t x = 0; x < Width; x += BlockWidth, index += 2) {
            const auto block = read16(map + index);
            if (old && read16(old + index) == block) continue;
            decodeBlock(_blocks + block * BlockBytes, rgb565 + y * Width + x);
            dirty.left   = std::min(dirty.left, static_cast<int>(x));
            dirty.top    = std::min(dirty.top, static_cast<int>(y));
            dirty.right  = std::max(dirty.right, static_cast<int>(x + BlockWidth - 1));
            dirty.bottom = static_cast<int>(y + BlockHeight - 1);
        }
    }
    return dirty;
}

void AvatarPack::decodeBlock(const uint8_t* block, uint16_t* output) const
{
    for (size_t y = 0; y < BlockHeight; y += TileSize) {
        for (size_t x = 0; x < BlockWidth; x += TileSize) {
            const uint8_t* pixel = _tiles + read16(block) * TileBytes;
            block += 2;
            for (size_t row = 0; row < TileSize; ++row) {
                for (size_t col = 0; col < TileSize; ++col) {
                    output[(y + row) * Width + x + col] = _palette[*pixel++];
                }
            }
        }
    }
}

}  // namespace stackchan::avatar
