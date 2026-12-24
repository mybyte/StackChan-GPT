// SPDX-License-Identifier: MIT
#pragma once

#include <atomic>
#include <cstdint>

namespace wake_leds {

enum class Stage { Off, Speech, Checking };

// Only the display task touches the LEDs. Audio and HTTP tasks publish
// timestamps in the same monotonic clock as Hal::millis().
inline std::atomic<uint32_t> last_speech_ms{0};
inline std::atomic<uint32_t> check_deadline_ms{0};

inline void speech(bool active, uint32_t now_ms)
{
    last_speech_ms.store(active ? now_ms : 0);
}

inline void clear()
{
    last_speech_ms.store(0);
    check_deadline_ms.store(0);
}

// There is one transcription worker and at most one wake request. Ordinary
// conversation transcriptions pass zero and leave the indicators alone.
class RemoteCheck {
public:
    explicit RemoteCheck(int64_t deadline_us) : enabled_(deadline_us != 0)
    {
        if (enabled_) {
            last_speech_ms.store(0);
            check_deadline_ms.store(static_cast<uint32_t>(deadline_us / 1000));
        }
    }
    ~RemoteCheck()
    {
        if (enabled_) check_deadline_ms.store(0);
    }
    RemoteCheck(const RemoteCheck&) = delete;
    RemoteCheck& operator=(const RemoteCheck&) = delete;

private:
    bool enabled_;
};

inline Stage stage(uint32_t now_ms, bool standby, bool reserved)
{
    if (!standby || reserved) return Stage::Off;
    const uint32_t deadline = check_deadline_ms.load();
    if (deadline && static_cast<int32_t>(deadline - now_ms) > 0) return Stage::Checking;
    // Silence clears the signal on the next audio update. On a local hit
    // the detector pauses for the 320 ms clip tail. Bridge that gap, with
    // a timeout in case audio stops without a reset.
    const uint32_t speech = last_speech_ms.load();
    return speech && now_ms - speech < 450 ? Stage::Speech : Stage::Off;
}

}  // namespace wake_leds
