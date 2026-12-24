// SPDX-License-Identifier: MIT
#include "hal/wake_leds.h"

#include <stdexcept>

namespace {
void check(bool condition)
{
    if (!condition) throw std::runtime_error("Wake LED check failed");
}
}  // namespace

int main()
{
    using namespace wake_leds;
    check(stage(500, true, false) == Stage::Off);
    speech(true, 500);
    check(stage(520, true, false) == Stage::Speech);
    check(stage(520, false, false) == Stage::Off);
    check(stage(520, true, true) == Stage::Off);
    speech(false, 540);
    check(stage(540, true, false) == Stage::Off);

    // Keep the last speech indication across the clip tail. If the check
    // is skipped or audio stalls, the light must still go out.
    speech(true, 1000);
    check(stage(1320, true, false) == Stage::Speech);
    check(stage(1500, true, false) == Stage::Off);

    speech(true, 2000);
    {
        RemoteCheck ordinary_transcription(0);
        check(stage(2010, true, false) == Stage::Speech);
    }
    {
        RemoteCheck wake(6500000);
        check(stage(2020, true, false) == Stage::Checking);
        check(stage(2020, true, true) == Stage::Off);
        check(stage(2020, false, false) == Stage::Off);
    }
    check(stage(2040, true, false) == Stage::Off);
    {
        RemoteCheck wake(6500000);
        check(stage(6499, true, false) == Stage::Checking);
        check(stage(6500, true, false) == Stage::Off);
    }
    {
        RemoteCheck wake(12000000);
        check(stage(8000, true, false) == Stage::Checking);
        clear();  // A tap cancels a blocked request, followed by a return to standby.
        check(stage(8100, true, false) == Stage::Off);
    }
    speech(true, UINT32_MAX - 100);
    check(stage(100, true, false) == Stage::Speech);
    {
        RemoteCheck wake((int64_t{UINT32_MAX} + 500) * 1000);
        check(stage(UINT32_MAX - 20, true, false) == Stage::Checking);
        check(stage(500, true, false) == Stage::Off);
    }
}
