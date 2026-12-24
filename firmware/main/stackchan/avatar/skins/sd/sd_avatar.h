// SPDX-License-Identifier: MIT
#pragma once

#include "../default/default.h"
#include "pack.h"

namespace stackchan::avatar {

class SdAvatar final : public DefaultAvatar {
public:
    // Call before taking the display lock. The card session takes it internally.
    static std::unique_ptr<SdAvatar> load();
    void update() override;
    bool usesClips() const override
    {
        return true;
    }

private:
    struct FreeBuffer {
        void operator()(void* ptr) const;
    };

    SdAvatar() = default;
    void createFace(lv_obj_t* panel) override;
    bool readCard(const char* root);
    void render(Emotion clip, uint32_t now);

    std::unique_ptr<uint8_t, FreeBuffer> _bytes;
    std::unique_ptr<uint16_t, FreeBuffer> _pixels;
    AvatarPack _pack;
    lv_image_dsc_t _descriptor{};
    std::unique_ptr<uitk::lvgl_cpp::Image> _image;
    Emotion _playing = Emotion::Count;
    uint32_t _start  = 0;
    uint16_t _frame  = 0;
};

}  // namespace stackchan::avatar
