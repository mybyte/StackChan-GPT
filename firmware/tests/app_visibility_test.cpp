// SPDX-License-Identifier: MIT
#include <hal/hal_toggles.h>

using namespace hal_toggles;

int main()
{
    static_assert(TOGGLE_COUNT == 1);
    static_assert(VALID_MASK == 0x3f);
    static_assert(encode_mask(default_states()) == 0x01);

    // Installation order and Mooncake IDs need not match saved positions.
    register_app_id(App::Setup, 42);
    register_app_id(App::AiAgent, 31);
    if (warm_boot_app_id(0) != 31 || warm_boot_app_id(6) != 42) return 1;
    for (int index : {-1, 1, 2, 3, 4, 5, 7}) {
        if (warm_boot_app_id(index) != -1) return 2;
    }

    // All previous combinations must preserve exactly the surviving choices.
    for (uint8_t mask = 0; mask <= VALID_MASK; ++mask) {
        const auto states = decode_mask(mask);
        if (is_app_enabled(31, states) != bool(mask & 0x01)) return 3;
        if (!is_app_enabled(42, states)) return 4;
        if (encode_mask(states) != (mask & 0x01)) return 5;
    }
}
