// SPDX-License-Identifier: MIT
#include "local_wake_store.h"
#include "wake_leds.h"
#include "board/sd_card.h"

#include <esp_heap_caps.h>
#include <esp_log.h>
#ifdef ESP_PLATFORM
#include <esp_timer.h>
#include "wake_activation.h"
#endif
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <sdkconfig.h>

namespace local_wake {
namespace {
#ifdef STACKCHAN_HAS_FALLBACK_WAKE_MODEL
extern const uint8_t bundled_model[Detector::kFileSize] asm("_binary_stackchan_wake_bin_start");
#endif

struct FreeDetector {
    void operator()(Detector* ptr) const
    {
        ptr->~Detector();
        heap_caps_free(ptr);
    }
};
using Candidate = std::unique_ptr<Detector, FreeDetector>;

Candidate allocate()
{
    void* memory = heap_caps_malloc(sizeof(Detector), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return Candidate(memory ? new (memory) Detector : nullptr);
}

// Keep receiving, validating, SD I/O and freeing the previous detector off
// the audio path. Only the pointer swap is shared with the AFE task.
std::mutex model_mutex;
Candidate detector;
void publish_model()
{
#ifdef ESP_PLATFORM
    wake_activation::model_changed(detector->fingerprint(), detector->tunable());
#endif
}
#if CONFIG_WAKE_WORD_DISABLED
const char* fallback = "Disabled";
#elif CONFIG_USE_CUSTOM_WAKE_WORD
const char* fallback = CONFIG_CUSTOM_WAKE_WORD_DISPLAY " (MultiNet)";
#else
const char* fallback = "Hi StackChan (WakeNet)";
#endif
}  // namespace

bool supported()
{
#if CONFIG_USE_AFE_WAKE_WORD
    return true;
#else
    return false;
#endif
}

void load_from_card(const char* mount)
{
    if (!supported() || detector) return;
    auto candidate = allocate();
    if (!candidate) {
        ESP_LOGW("LocalWake", "Insufficient memory for personal wake detector");
        return;
    }
    const auto result = mount ? read_model(mount, *candidate) : CardModel::Missing;
    if (result == CardModel::Missing) {
#ifdef STACKCHAN_HAS_FALLBACK_WAKE_MODEL
        if (candidate->load_image(bundled_model, sizeof(bundled_model))) {
            detector.swap(candidate);
            publish_model();
            ESP_LOGI("LocalWake", "Loaded bundled wake model");
        } else {
            ESP_LOGW("LocalWake", "Invalid bundled wake model, keeping the built-in detector");
        }
#endif
        return;
    }
    if (result == CardModel::Error) {
        fallback = "Hi StackChan (could not load wake.bin)";
        ESP_LOGW("LocalWake", "Could not load wake.bin, keeping the built-in detector");
        return;
    }
    detector.swap(candidate);
    publish_model();
    ESP_LOGI("LocalWake", "Loaded personal wake word from microSD");
#ifdef STACKCHAN_HAS_FALLBACK_WAKE_MODEL
    if (std::memcmp(detector->image(), bundled_model, sizeof(bundled_model)) == 0) {
        ESP_LOGI("LocalWake", "Card model matches bundled wake model");
    }
#endif
}

Upload upload(void* source, Reader read)
{
    if (!supported()) return Upload::Unsupported;
    auto candidate = allocate();
    if (!candidate) return Upload::NoMemory;
    switch (candidate->receive(source, read)) {
        case ReadResult::Incomplete: return Upload::Incomplete;
        case ReadResult::Invalid: return Upload::Invalid;
        case ReadResult::Ready: break;
    }

    // The board serializes this mount with backups and holds the display
    // bus only for the local write, never while waiting for the network.
    bool saved = false;
    if (!hal_bridge::board_sd_card_session([&](const char* mount) {
            saved = save_model(mount, *candidate);
        })) return Upload::NoCard;
    if (!saved) return Upload::WriteError;
    {
        std::lock_guard<std::mutex> lock(model_mutex);
        detector.swap(candidate);
        publish_model();
        wake_leds::speech(false, 0);
    }
    return Upload::Activated;
}

bool active()
{
    std::lock_guard<std::mutex> lock(model_mutex);
    return detector != nullptr;
}

std::string status()
{
    std::lock_guard<std::mutex> lock(model_mutex);
    return detector ? detector->phrase() : fallback;
}

void reset()
{
    std::lock_guard<std::mutex> lock(model_mutex);
    if (detector) detector->reset();
    wake_leds::speech(false, 0);
}

bool feed(const int16_t* pcm, size_t count, std::string& phrase, wake_activation::LocalSettings tuning)
{
#ifdef ESP_PLATFORM
    if (esp_timer_get_time() < 1200LL * 1000000) {
        static unsigned samples = 0;
        static int peak = 0;
        static int64_t power = 0;
        for (size_t i = 0; i < count; ++i) {
            const int sample = pcm[i];
            if (sample > peak) peak = sample;
            if (-sample > peak) peak = -sample;
            power += sample * sample;
        }
        samples += count;
        if (samples >= 8000) {
            ESP_LOGI("WakeMeasure", "samples=%u peak=%d power=%d", samples, peak, int(power / samples));
            samples = 0;
            power = 0;
            peak = 0;
        }
    }
#endif
    std::lock_guard<std::mutex> lock(model_mutex);
    if (!detector) return false;
    if (detector->tunable()) detector->tune(tuning.gate_db, tuning.sensitivity);
    const bool hit = detector->feed(pcm, count);
#ifdef ESP_PLATFORM
    if (!hit) wake_leds::speech(detector->speech_active(), esp_timer_get_time() / 1000);
    wake_activation::observe(detector->levels(), detector->scores(), hit);
#endif
    if (!hit) return false;
    phrase = detector->phrase();
    return true;
}

}  // namespace local_wake
