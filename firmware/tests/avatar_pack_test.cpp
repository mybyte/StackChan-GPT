// SPDX-License-Identifier: MIT
#include "avatar_fixture.h"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <vector>

namespace {

using stackchan::avatar::AvatarPack;
using namespace avatar_fixture;

void check(bool success, const char* message)
{
    if (!success) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

void testDecode()
{
    const auto data = makePack();
    AvatarPack pack;
    check(pack.open(data.data(), data.size()), "valid pack rejected");
    check(pack.frameCount(Emotion::Neutral) == 64 && pack.frameMs(Emotion::Neutral) == 50, "first clip metadata");
    check(pack.frameCount(Emotion::Toasting) == 1 && pack.frameMs(Emotion::Toasting) == 3000, "last clip metadata");
    std::vector<uint16_t> pixels(320 * 240);
    pack.decode(Emotion::Neutral, 63, pixels.data());
    for (size_t y = 0; y < 240; ++y) {
        for (size_t x = 0; x < 320; ++x) {
            const bool gradient = x / 8 == 10 && y / 8 == 4;
            const auto expected = gradient ? 0x12c0 + y % 8 * 8 + x % 8 : 0x1200;
            check(pixels[y * 320 + x] == expected, "incorrect tile, palette or pixel order");
        }
    }
    const auto same = pack.decode(Emotion::Neutral, 63, pixels.data(), Emotion::Neutral, 63);
    check(same.left > same.right, "repeated frames should skip the LCD");
    const auto diff = pack.decode(Emotion::Toasting, 0, pixels.data(), Emotion::Neutral, 63);
    check(diff.left == 64 && diff.top == 24 && diff.right == 319 && diff.bottom == 239, "changed bounds");
    check(pixels.back() == 0x12ff && pixels[32 * 320 + 80] == 0x1200, "last frame placement");
    pack.decode(Emotion::Count, 0, pixels.data());
    pack.decode(Emotion::Thinking, 2, pixels.data());
    pack.decode(Emotion::Happy, 0, nullptr);
    check(pixels.back() == 0x12ff && !pack.frameMs(Emotion::Count), "invalid decode must have no effect");

    check(!pack.open(nullptr, data.size()), "null bytes accepted");
    check(!pack.frameCount(Emotion::Neutral) && !pack.frameMs(Emotion::Thinking), "stale clip after failed open");
    pack.decode(Emotion::Neutral, 0, pixels.data());
    check(pixels.back() == 0x12ff, "invalidated pack rendered a frame");
}

void testMalformed()
{
    AvatarPack pack;
    auto reject = [&](const Bytes& data) {
        check(!pack.open(data.data(), data.size()), "malformed pack accepted");
    };
    reject(makePack(0));
    reject(makePack(65));
    auto data = makePack();
    for (size_t length : {size_t{0}, Tiles - 1, Blocks - 1, Maps - 1, data.size() - 1}) {
        check(!pack.open(data.data(), length), "truncated pack accepted");
    }
    data[3] = '2';
    reject(data);
    data[3] = '1';
    put16(data, 4, 0);
    reject(data);
    put16(data, 4, 65535);
    reject(data);
    put16(data, 4, TileCount);
    put16(data, 6, 0);
    reject(data);
    put16(data, 6, 65535);
    reject(data);
    put16(data, 6, BlockCount);
    put16(data, 10, 49);
    reject(data);
    put16(data, Palette - 2, 3001);
    put16(data, 10, 50);
    reject(data);
    put16(data, Palette - 2, 3000);
    put16(data, Maps - 2, TileCount);
    reject(data);
    put16(data, Maps - 2, 0);
    put16(data, data.size() - 2, BlockCount);
    reject(data);
    put16(data, data.size() - 2, 1);
    data.push_back(0);
    reject(data);
    data.pop_back();
    data.insert(data.begin() + Blocks, 12000 * 64, 0);
    put16(data, 4, TileCount + 12000);
    reject(data);
}

void testPlayback(const Bytes& data)
{
    AvatarPack pack;
    check(pack.open(data.data(), data.size()), "invalid avatar pack");
    std::vector<uint16_t> pixels(AvatarPack::Width * AvatarPack::Height);
    auto incremental = pixels;
    Emotion previous = Emotion::Count;
    uint16_t last = 0;
    for (size_t i = 0; i < ClipCount; ++i) {
        const auto clip = static_cast<Emotion>(i);
        const auto& expression = stackchan::avatar::expressions[i];
        check(stackchan::avatar::findEmotion(expression.name) == clip, "duplicate expression name");
        for (uint16_t frame = 0; frame < pack.frameCount(clip); ++frame) {
            pack.decode(clip, frame, pixels.data());
            pack.decode(clip, frame, incremental.data(), previous, last);
            check(incremental == pixels, "partial redraw differs from full decode");
            previous = clip;
            last = frame;
        }
    }
    check(stackchan::avatar::findEmotion("unknown") == Emotion::Count, "unknown expression");
}

}  // namespace

int main(int argc, char** argv)
{
    testDecode();
    testMalformed();
    testPlayback(makePack());
    for (int i = 1; i < argc; ++i) {
        std::ifstream file(argv[i], std::ios::binary);
        Bytes data(AvatarPack::MaxBytes + 1);
        file.read(reinterpret_cast<char*>(data.data()), data.size());
        check(file.eof(), "failed to read avatar file");
        data.resize(file.gcount());
        testPlayback(data);
    }
    return 0;
}
