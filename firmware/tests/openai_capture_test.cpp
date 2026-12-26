// SPDX-License-Identifier: MIT
#include "hal/openai_capture.h"

#include <stdexcept>

namespace {
using openai_capture::Result;

void check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

constexpr int kFrameSamples = 960;

struct Mic {
    openai_capture::Utterance clip;
    int64_t now = 0;

    Result feed(bool voice, bool automatic = true)
    {
        const auto result = clip.Feed(std::vector<int16_t>(kFrameSamples, voice ? 1000 : 0), voice, automatic, now);
        now += 60000;
        return result;
    }
};
}  // namespace

int main()
{
    Mic mic;
    for (const int stride : {1, 14}) {
        // 780 ms gaps are just shorter than the end-of-speech hangover.
        mic.clip.Begin();
        for (int i = 0; i < 200; ++i) {
            const auto result = mic.feed(i % stride == 0);
            check(result == (i == 199 ? Result::Ready : Result::Listening), "Limit includes every pause");
        }
        check(mic.clip.Take().size() == 12 * 16000, "Exactly twelve seconds uploaded");
    }

    mic.clip.Begin();
    for (int i = 0; i < 20; ++i) mic.feed(false);
    for (int i = 0; i < 191; ++i) check(mic.feed(true) == Result::Listening, "Early cutoff");
    check(mic.clip.Feed(std::vector<int16_t>(2000, 1000), true, true, mic.now) == Result::Ready,
          "Trim a partial last frame");
    const auto pcm = mic.clip.Take();
    check(pcm.size() == 12 * 16000 && pcm[8 * kFrameSamples - 1] == 0 && pcm[8 * kFrameSamples] == 1000,
          "The 480 ms pre-roll counts toward the limit");

    mic.clip.Begin();
    for (int i = 0; i < 167; ++i) {
        check(mic.feed(i % 50 == 0) == Result::Listening, "Ignore a single noise frame every three seconds");
    }
    check(mic.feed(false) == Result::Timeout, "Rejected noises cannot restart the ten-second window");
    check(mic.clip.Take().empty(), "Noise does not produce an upload");

    mic.clip.Begin();
    mic.feed(false);
    mic.now += 9900000;
    for (int i = 0; i < 3; ++i) check(mic.feed(true) == Result::Listening, "Speech begins just before timeout");
    for (int i = 0; i < 13; ++i) check(mic.feed(false) == Result::Listening, "Hold for the end of speech");
    check(mic.feed(false) == Result::Ready, "Accept a valid utterance crossing the start deadline");
    check(mic.clip.Take().size() == 18 * kFrameSamples, "Pre-roll, speech and trailing silence");

    mic.clip.Begin();
    for (int i = 0; i < 200; ++i) check(mic.feed(false, false) == Result::Listening, "Manual listening stays open");
    mic.feed(true, false);
    check(mic.clip.Take().empty(), "Manual stop rejects short speech");
    mic.clip.Begin();
    for (int i = 0; i < 3; ++i) mic.feed(true, false);
    check(mic.clip.Take().size() == 3 * kFrameSamples, "Manual stop accepts enough speech");
    for (int i = 0; i < 3; ++i) mic.feed(true);
    mic.clip.Reset();
    check(!mic.clip.Started() && mic.clip.Take().empty(), "Interrupt clears pending speech");
}
