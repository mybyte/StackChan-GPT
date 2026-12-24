// SPDX-License-Identifier: MIT
#include "avatar_fixture.h"
#include "hal/board/sd_card.h"
#include "hal/hal_openai.h"
#include "stackchan/avatar/skins/sd/sd_avatar.h"
#include <esp_heap_caps.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace stackchan::avatar;

namespace {
const fs::path card = "sd-avatar-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
bool mounted = false;
bool fail_framebuffer = false;
bool voice = false;
int sessions = 0;
using Frame = std::array<uint16_t, AvatarPack::Width * AvatarPack::Height>;
alignas(4) Frame pixels;

void check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

std::unique_ptr<SdAvatar> loadAvatar(const avatar_fixture::Bytes& bytes)
{
    check(!SdAvatar::load(), "missing card");
    const auto dir = card / "avatars";
    check(fs::create_directory(card) && fs::create_directory(dir), "create card fixture");
    mounted = true;
    check(!SdAvatar::load(), "missing selection");
    std::ofstream(card / "a.sca", std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    std::ofstream(dir / "active.txt") << "../a";
    check(!SdAvatar::load(), "selection escaped avatars directory");
    std::ofstream(dir / "active.txt", std::ios::binary) << "robot_01\r\n";
    check(!SdAvatar::load(), "missing pack");
    std::ofstream(dir / "robot_01.sca") << "SCA1";
    check(!SdAvatar::load(), "truncated pack");
    fs::remove(dir / "robot_01.sca");
    fs::rename(card / "a.sca", dir / "robot_01.sca");
    fail_allocation = true;
    check(!SdAvatar::load(), "pack allocation failure");
    fail_framebuffer = true;
    check(!SdAvatar::load(), "framebuffer allocation failure");
    fail_framebuffer = fail_allocation = false;
    auto avatar = SdAvatar::load();
    check(avatar && avatar->usesClips(), "valid pack rejected");
    mounted = false;
    fs::remove_all(card);
    return avatar;
}
}  // namespace

bool hal_bridge::board_sd_card_session(const std::function<void(const char*)>& fn)
{
    ++sessions;
    if (mounted) fn(card.string().c_str());
    // The animation framebuffer is allocated after the card session.
    fail_allocation = fail_framebuffer;
    return mounted;
}

bool hal_openai::is_voice_playback_active()
{
    return voice;
}

int main()
{
    const auto bytes = avatar_fixture::makePack();
    AvatarPack pack;
    check(pack.open(bytes.data(), bytes.size()), "invalid reference pack");
    lv_init();
    auto* display = lv_display_create(320, 240);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, pixels.data(), nullptr, sizeof(pixels), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, [](lv_display_t* d, const lv_area_t*, uint8_t*) { lv_display_flush_ready(d); });

    auto avatar = loadAvatar(bytes);
    const int loads = sessions;
    avatar->init(lv_screen_active());
    Frame reference;
    auto expect = [&](Emotion clip, uint16_t frame = 0) {
        avatar->update();
        lv_refr_now(display);
        pack.decode(clip, frame, reference.data());
        if (reference != pixels) {
            const auto name = expressions[static_cast<size_t>(clip)].name;
            throw std::runtime_error(std::string(name) + " frame " + std::to_string(frame));
        }
    };
    expect(Emotion::Neutral);
    avatar->setActivity(Emotion::Listening);
    expect(Emotion::Listening);
    avatar->setEmotion(Emotion::Waving);
    expect(Emotion::Waving);
    const auto ms = pack.frameMs(Emotion::Waving);
    const auto count = pack.frameCount(Emotion::Waving);
    check(count > 1, "expected animated wave");
    lv_tick_inc(ms - 1);
    expect(Emotion::Waving);
    lv_tick_inc(1);
    expect(Emotion::Waving, 1);
    lv_tick_inc((count - 1) * ms);
    expect(Emotion::Waving);

    avatar->setEmotion(Emotion::Neutral);
    expect(Emotion::Listening);
    avatar->setActivity(Emotion::Speaking);
    expect(Emotion::Neutral);
    voice = true;
    expect(Emotion::Speaking);
    avatar->setSpeech("Hello!");
    avatar->setEmotion(Emotion::Laughing);
    avatar->update();
    lv_refr_now(display);
    pack.decode(Emotion::Laughing, 0, reference.data());
    check(std::equal(pixels.begin(), pixels.begin() + 160 * 320, reference.begin()), "caption covered the face");
    check(reference != pixels, "caption missing from animation");
    avatar->clearSpeech();
    expect(Emotion::Laughing);
    avatar->setEmotion(Emotion::Neutral);
    expect(Emotion::Speaking);
    voice = false;
    expect(Emotion::Neutral);
    check(sessions == loads, "card accessed during playback");
}
