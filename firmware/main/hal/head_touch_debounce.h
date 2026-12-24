// SPDX-License-Identifier: MIT
#pragma once

class HeadTouchDebounce {
public:
    // Sample at 25 ms intervals. Require a stable press and release.
    bool update(bool touched)
    {
        if (touched == pressed_) {
            consecutive_samples_ = 0;
            return false;
        }
        if (++consecutive_samples_ < kStableSamples) {
            return false;
        }
        consecutive_samples_ = 0;
        pressed_ = touched;
        return pressed_;
    }

    void read_failed() { consecutive_samples_ = 0; }

private:
    static constexpr int kStableSamples = 3;
    int consecutive_samples_ = 0;
    bool pressed_ = false;
};
