// SPDX-License-Identifier: MIT
#include "hal/head_touch_debounce.h"

#include <cstdlib>
#include <iostream>

namespace {

void check(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

}  // namespace

int main()
{
    HeadTouchDebounce touch;
    check(!touch.update(true), "One positive reading must not trigger a tap");
    check(!touch.update(false), "A short spike must be discarded");
    check(!touch.update(true) && !touch.update(true), "Two positive readings must not trigger a tap");
    touch.read_failed();
    check(!touch.update(true) && !touch.update(true), "A failed read must break press confirmation");
    check(touch.update(true), "Three consecutive positive readings must trigger a tap");

    check(!touch.update(true), "Holding must not trigger another tap");
    check(!touch.update(false) && !touch.update(false), "A brief release must not rearm the sensor");
    check(!touch.update(true), "A brief release followed by contact must not retrigger");
    check(!touch.update(false) && !touch.update(false), "Release requires three consecutive readings");
    touch.read_failed();
    check(!touch.update(false) && !touch.update(false), "A failed read must break release confirmation");
    check(!touch.update(true), "A failed release must leave the press latched");

    check(!touch.update(false) && !touch.update(false) && !touch.update(false), "Releasing must not trigger a tap");
    check(!touch.update(true) && !touch.update(true) && touch.update(true), "A deliberate second tap must work");
}
