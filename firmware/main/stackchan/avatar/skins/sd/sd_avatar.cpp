// SPDX-License-Identifier: MIT
#include "sd_avatar.h"

#include <hal/board/sd_card.h>
#include <hal/hal_openai.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <cstdio>
#include <new>
#include <string>

namespace stackchan::avatar {
namespace {
constexpr size_t PixelBytes = AvatarPack::Width * AvatarPack::Height * sizeof(uint16_t);
constexpr int Caps          = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
struct CloseFile {
    void operator()(FILE* file) const { fclose(file); }
};
using File = std::unique_ptr<FILE, CloseFile>;

// Keep names compatible with FAT 8.3 even when long filenames are disabled.
std::string selection(const std::string& directory)
{
    File file(fopen((directory + "active.txt").c_str(), "rb"));
    if (!file) return {};
    char buffer[12];
    const auto count = fread(buffer, 1, sizeof(buffer), file.get());
    if (ferror(file.get()) || count == sizeof(buffer)) return {};
    std::string name(buffer, count);
    while (!name.empty() && (name.back() == '\r' || name.back() == '\n')) name.pop_back();
    constexpr char allowed[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
    if (name.size() > 8 || name.find_first_not_of(allowed) != std::string::npos) return {};
    return name;
}
}  // namespace

void SdAvatar::FreeBuffer::operator()(void* ptr) const
{
    heap_caps_free(ptr);
}

bool SdAvatar::readCard(const char* root)
{
    const std::string directory = std::string(root) + "/avatars/";
    const auto name = selection(directory);
    if (name.empty()) return false;
    File file(fopen((directory + name + ".sca").c_str(), "rb"));
    if (!file || fseek(file.get(), 0, SEEK_END) != 0) return false;
    const long length = ftell(file.get());
    if (length <= 0 || static_cast<size_t>(length) > AvatarPack::MaxBytes || fseek(file.get(), 0, SEEK_SET) != 0) {
        return false;
    }
    _bytes.reset(static_cast<uint8_t*>(heap_caps_malloc(length, Caps)));
    if (!_bytes || fread(_bytes.get(), 1, length, file.get()) != static_cast<size_t>(length)) return false;
    return _pack.open(_bytes.get(), length);
}

std::unique_ptr<SdAvatar> SdAvatar::load()
{
    std::unique_ptr<SdAvatar> candidate(new (std::nothrow) SdAvatar);
    if (!candidate) return nullptr;
    bool ready = false;
    hal_bridge::board_sd_card_session([&](const char* root) { ready = candidate->readCard(root); });
    if (!ready) return nullptr;
    candidate->_pixels.reset(static_cast<uint16_t*>(heap_caps_malloc(PixelBytes, Caps)));
    if (!candidate->_pixels) {
        ESP_LOGW("SdAvatar", "No PSRAM for animation framebuffer");
        return nullptr;
    }
    return candidate;
}

void SdAvatar::createFace(lv_obj_t* panel)
{
    // Existing motion and speech modifiers expect these handles even when the
    // clip itself supplies the eyes and mouth.
    _key_elements.leftEye  = std::make_unique<Feature>();
    _key_elements.rightEye = std::make_unique<Feature>();
    _key_elements.mouth    = std::make_unique<Feature>();
    _descriptor.header.magic  = LV_IMAGE_HEADER_MAGIC;
    _descriptor.header.cf     = LV_COLOR_FORMAT_RGB565;
    _descriptor.header.w      = AvatarPack::Width;
    _descriptor.header.h      = AvatarPack::Height;
    _descriptor.header.stride = AvatarPack::Width * sizeof(uint16_t);
    _descriptor.data_size     = PixelBytes;
    _descriptor.data          = reinterpret_cast<const uint8_t*>(_pixels.get());
    _image = std::make_unique<uitk::lvgl_cpp::Image>(panel);
    _image->removeFlag(LV_OBJ_FLAG_CLICKABLE);
    _image->center();
    render(Emotion::Neutral, lv_tick_get());
    _image->setSrc(&_descriptor);
}

void SdAvatar::update()
{
    Avatar::update();
    Emotion clip = getEmotion();
    if (clip == Emotion::Neutral) {
        if (_activity == Emotion::Listening) clip = Emotion::Listening;
        if (_activity == Emotion::Speaking && hal_openai::is_voice_playback_active()) clip = Emotion::Speaking;
    }
    render(clip, lv_tick_get());
}

void SdAvatar::render(Emotion clip, uint32_t now)
{
    if (clip >= Emotion::Count) clip = Emotion::Neutral;
    if (clip != _playing) {
        _start = now;
    }
    const uint16_t next = ((now - _start) / _pack.frameMs(clip)) % _pack.frameCount(clip);
    if (clip == _playing && next == _frame) return;
    const auto dirty = _pack.decode(clip, next, _pixels.get(), _playing, _frame);
    _playing         = clip;
    _frame           = next;
    if (dirty.right < dirty.left) return;

    lv_area_t bounds;
    lv_obj_get_coords(_image->get(), &bounds);
    const lv_area_t area = {bounds.x1 + dirty.left, bounds.y1 + dirty.top,
                            bounds.x1 + dirty.right, bounds.y1 + dirty.bottom};
    lv_obj_invalidate_area(_image->get(), &area);
}

}  // namespace stackchan::avatar
