// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

namespace openai_capture {

constexpr int kSampleRate = 16000;
constexpr int kNoSpeechTimeoutMs = 10000;
constexpr size_t kMaxSamples = 12 * kSampleRate;

enum class Result { Listening, Ready, Timeout };

// Only microphone frames accepted after playback and the settling period count.
// The start deadline is independent of short noises rejected by the speech gate.
class Utterance {
public:
    void Reset()
    {
        preroll_.clear();
        deadline_us_ = 0;
        ClearCandidate();
    }

    void Begin()
    {
        Reset();
        pcm_.reserve(kMaxSamples / 2);
    }

    int SpeechMs() const { return static_cast<int>(voiced_ * 1000 / kSampleRate); }
    bool Started() const { return voiced_ != 0; }

    Result Feed(std::vector<int16_t>&& samples, bool voice, bool auto_stop, int64_t now_us)
    {
        if (samples.empty()) return Result::Listening;
        if (!deadline_us_) deadline_us_ = now_us + kNoSpeechTimeoutMs * 1000;
        const bool expired = auto_stop && now_us >= deadline_us_;
        if (!Started()) {
            if (expired) return Result::Timeout;
            if (!voice) {
                if (preroll_.size() == kPrerollFrames) preroll_.pop_front();
                preroll_.push_back(std::move(samples));
                return Result::Listening;
            }
            for (const auto& frame : preroll_) {
                Append(frame, kPrerollSamples);
            }
            preroll_.clear();
        }

        // Include all pauses and pre-roll in the upload budget, even for
        // nonstandard packet sizes or speech that resumes before the hangover.
        const auto count = Append(samples, kMaxSamples);
        if (voice) {
            voiced_ += count;
            trailing_silence_ = 0;
        } else {
            trailing_silence_ += count;
        }
        if (pcm_.size() == kMaxSamples || (auto_stop && trailing_silence_ >= kHangoverSamples)) {
            if (voiced_ >= kMinSpeechSamples) return Result::Ready;
            ClearCandidate();
            if (expired) return Result::Timeout;
        }
        return Result::Listening;
    }

    // Also used for manual end-of-speech.
    std::vector<int16_t> Take()
    {
        std::vector<int16_t> result;
        if (voiced_ >= kMinSpeechSamples) result.swap(pcm_);
        Reset();
        return result;
    }

private:
    static constexpr size_t kMinSpeechSamples = kSampleRate * 180 / 1000;
    static constexpr size_t kHangoverSamples = kSampleRate * 840 / 1000;
    static constexpr size_t kPrerollSamples = kSampleRate * 480 / 1000;
    static constexpr size_t kPrerollFrames = 8;

    size_t Append(const std::vector<int16_t>& frame, size_t limit)
    {
        const size_t count = std::min(frame.size(), limit - pcm_.size());
        pcm_.insert(pcm_.end(), frame.begin(), frame.begin() + count);
        return count;
    }

    void ClearCandidate()
    {
        pcm_.clear();
        voiced_ = 0;
        trailing_silence_ = 0;
    }

    std::deque<std::vector<int16_t>> preroll_;
    std::vector<int16_t> pcm_;
    size_t voiced_ = 0;
    size_t trailing_silence_ = 0;
    int64_t deadline_us_ = 0;
};

}  // namespace openai_capture
