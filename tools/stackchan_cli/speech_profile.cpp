// SPDX-License-Identifier: MIT
// Host-only benchmark of the firmware's actual HTTP PCM frame pump.
#include "openai_speech.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <new>

namespace {
struct alignas(std::max_align_t) Header { size_t bytes; };
size_t live_bytes = 0, peak_bytes = 0, allocations = 0;
}

// Measure dynamic storage, including the frame that replaces a full queue entry.
void* operator new(size_t bytes) {
    if (bytes > SIZE_MAX - sizeof(Header)) throw std::bad_alloc();
    auto* h = static_cast<Header*>(std::malloc(sizeof(Header) + bytes));
    if (!h) throw std::bad_alloc();
    h->bytes = bytes;
    ++allocations;
    live_bytes += bytes;
    peak_bytes = std::max(peak_bytes, live_bytes);
    return h + 1;
}
void operator delete(void* p) noexcept {
    if (!p) return;
    auto* h = static_cast<Header*>(p) - 1;
    live_bytes -= h->bytes;
    std::free(h);
}
void operator delete(void* p, size_t) noexcept { ::operator delete(p); }

int main(int argc, char** argv) {
    const int seconds = argc == 2 ? std::atoi(argv[1]) : 0;
    if (seconds < 1 || seconds > 3600) return 1;
    constexpr size_t frame_samples = 1440;  // 60 ms of mono PCM16 at 24 kHz
    std::array<std::vector<int16_t>, 48> queue;
    const size_t total = size_t(seconds) * 48000;
    size_t remaining = total, frames = 0, delivered = 0;
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    const auto cpu = std::clock();
    const auto initial_bytes = live_bytes, initial_count = allocations;
    peak_bytes = initial_bytes;
    const bool success = openai_speech::pump_pcm(frame_samples, [&](char* out, size_t capacity) {
        const auto n = std::min({remaining, capacity, size_t(1023)});
        std::memset(out, 0, n);
        remaining -= n;
        return static_cast<int>(n);
    }, [&](std::vector<int16_t>&& pcm) {
        delivered += pcm.size() * sizeof(int16_t);
        queue[frames++ % queue.size()] = std::move(pcm);
        return true;
    });
    const auto ticks = std::clock() - cpu;
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start);
    if (!success || remaining || delivered != total) return 2;
    std::printf("%zu %zu %zu %zu %lld %lld\n", delivered, frames, allocations - initial_count,
                peak_bytes - initial_bytes, static_cast<long long>(elapsed.count()),
                static_cast<long long>(ticks * (1000000.0 / CLOCKS_PER_SEC)));
}
