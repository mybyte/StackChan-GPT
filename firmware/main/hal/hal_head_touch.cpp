/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "hal.h"
#include "drivers/Si12T/Si12T.h"
#include "board/hal_bridge.h"
#include <mooncake_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

static const std::string_view _tag = "HAL-HeadTouch";
static constexpr int kPollIntervalMs = 25;
static constexpr int kReleaseSamples = 3;

static void head_touch_update_task(void* param)
{
    auto sensor = static_cast<si12t_handle_t>(param);
    bool pressed = false;
    int released_samples = 0;
    vTaskDelay(pdMS_TO_TICKS(200));

    while (true) {
        uint8_t reading = 0;
        if (si12t_read_touch_result(sensor, &reading) == ESP_OK) {
            uint8_t intensity[3];
            si12t_parse_touch_result_to(reading, intensity);
            const bool touched = intensity[0] || intensity[1] || intensity[2];

            if (touched) {
                released_samples = 0;
                if (!pressed) {
                    pressed = true;
                    hal_bridge::interrupt_xiaozhi_and_listen();
                }
            } else if (pressed && ++released_samples >= kReleaseSamples) {
                pressed = false;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(kPollIntervalMs));
    }
}

void Hal::head_touch_init()
{
    mclog::tagInfo(_tag, "init");

    auto i2c_bus = hal_bridge::board_get_i2c_bus();

    si12t_config_t si12t_cfg = {
        .i2c_bus  = i2c_bus,
        .dev_addr = SI12T_GND_ADDRESS,
    };
    static si12t_handle_t si12t;
    si12t_init(&si12t_cfg, &si12t);
    si12t_setup(si12t, SI12T_TYPE_LOW, SI12T_SENSITIVITY_LEVEL_3);

    xTaskCreatePinnedToCoreWithCaps(head_touch_update_task, "headtouch", 1024 * 6, si12t, 2, NULL, 1,
                                    MALLOC_CAP_SPIRAM);
}
