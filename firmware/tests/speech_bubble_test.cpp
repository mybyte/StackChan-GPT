// SPDX-License-Identifier: MIT
#include <stackchan/avatar/skins/default/default.h>
#include <cstring>

namespace {
uint16_t pixels[320 * 240];

// Sample the flat part of the bubble, excluding its rounded corners and arrow.
bool text_is_centered()
{
    lv_refr_now(nullptr);
    bool has_ink = false;
    for (int y = 194; y < 240; ++y) {
        for (int x = 32; x < 288; ++x) {
            if (pixels[y * 320 + x] < 0x8000) {
                if (y < 202 || y >= 237) return false;
                has_ink = true;
            }
        }
    }
    return has_ink;
}
}  // namespace

int main()
{
    lv_init();
    auto* display = lv_display_create(320, 240);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, pixels, nullptr, sizeof(pixels), LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(display, [](lv_display_t* d, const lv_area_t*, uint8_t*) { lv_display_flush_ready(d); });

    auto* screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    stackchan::avatar::DefaultSpeechBubble bubble(screen, lv_color_white(), lv_color_black(), &lv_font_montserrat_20);
    auto* container = lv_obj_get_child(screen, -1);
    auto* panel = lv_obj_get_child(container, -1);
    auto* label = lv_obj_get_child(panel, 0);

    bubble.setSpeech("Thinking...");
    bubble.setSpeech("  Grüße!\r\n\r\nHier ist eine lange Antwort,\n\ndie\tweiterläuft.  ");
    if (std::strcmp(lv_label_get_text(label), "Grüße! Hier ist eine lange Antwort, die weiterläuft.")) return 1;
    if (lv_label_get_long_mode(label) != LV_LABEL_LONG_MODE_SCROLL_CIRCULAR) return 2;
    uint16_t first_row[256];
    bool moved = false;
    for (int i = 0; i < 80; ++i) {
        lv_tick_inc(50);
        lv_timer_handler();
        if (!text_is_centered()) return 3;
        const auto* row = pixels + 219 * 320 + 32;
        if (i == 0) {
            std::memcpy(first_row, row, sizeof(first_row));
        } else if (std::memcmp(first_row, row, sizeof(first_row))) {
            moved = true;
        }
    }
    if (!moved) return 4;
    bubble.setTextFont((void*)&lv_font_montserrat_16);
    if (!text_is_centered()) return 5;

    bubble.setSpeech(" \r\n\t ");
    if (bubble.getVisible() || !lv_obj_has_flag(container, LV_OBJ_FLAG_HIDDEN)) return 6;
    bubble.setSpeech(std::string_view("Ja! Rest", 3));
    if (!bubble.getVisible() || std::strcmp(lv_label_get_text(label), "Ja!")) return 7;
    if (lv_obj_has_flag(container, LV_OBJ_FLAG_HIDDEN)) return 8;
}
