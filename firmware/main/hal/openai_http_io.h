/* SPDX-License-Identifier: MIT */
#pragma once

#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#include <mbedtls/ssl.h>

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace openai_http {

// Even in async mode IDF 6.1 resolves DNS synchronously and may wait in
// select() for the entire TCP connect timeout. Run open on a separate stack.
// The task owns only the self-contained IDF client (including copied headers).
// It never sees the body, the protocol, or the caller's cancellation callback.
struct Connector {
    enum State { Idle, Reserved, Opening, Abandoned, Ready };
    std::atomic<State> state{Idle};
    TaskHandle_t task = nullptr;
    esp_http_client_handle_t client = nullptr;
    int body_size = 0;
    int64_t deadline = 0;
    esp_err_t result = ESP_FAIL;

    static void run(void* arg)
    {
        auto& self = *static_cast<Connector*>(arg);
        for (;;) {
            if (!ulTaskNotifyTake(pdTRUE, portMAX_DELAY)) continue;
            while (self.state.load() == Opening) {
                if (esp_timer_get_time() >= self.deadline) {
                    self.result = ESP_ERR_TIMEOUT;
                    break;
                }
                self.result = esp_http_client_open(self.client, self.body_size);
                if (self.result != ESP_ERR_HTTP_EAGAIN) break;
                vTaskDelay(1);
            }
            State expected = Opening;
            if (!self.state.compare_exchange_strong(expected, Ready) && expected == Abandoned) {
                // Cancellation won the handoff. No other task can touch the
                // client or reuse this slot until cleanup has completed.
                esp_http_client_cleanup(self.client);
                self.state = Idle;
            }
        }
    }

    static Connector* acquire()
    {
        // A foreground request, a recap, and a replacement for an interrupted
        // connect. Lazily reuse PSRAM stacks and bound outstanding DNS calls.
        static Connector slots[3];
        for (auto& slot : slots) {
            State expected = Idle;
            if (!slot.state.compare_exchange_strong(expected, Reserved)) continue;
            if (!slot.task &&
                xTaskCreatePinnedToCoreWithCaps(run, "openai_connect", 10240, &slot, 4, &slot.task,
                                               tskNO_AFFINITY, MALLOC_CAP_SPIRAM) != pdPASS) {
                slot.state = Idle;
                return nullptr;
            }
            return &slot;
        }
        return nullptr;
    }
};

template <typename Cancelled>
esp_err_t open(esp_http_client_handle_t& client, int body_size, int timeout_ms, Cancelled cancelled)
{
    if (cancelled()) return ESP_FAIL;
    auto* slot = Connector::acquire();
    if (!slot) return ESP_ERR_NO_MEM;
    slot->client = client;
    slot->body_size = body_size;
    slot->deadline = esp_timer_get_time() + static_cast<int64_t>(timeout_ms) * 1000;
    slot->state = Connector::Opening;
    xTaskNotifyGive(slot->task);
    while (slot->state.load() != Connector::Ready) {
        if (cancelled() || esp_timer_get_time() >= slot->deadline) {
            auto expected = Connector::Opening;
            if (slot->state.compare_exchange_strong(expected, Connector::Abandoned)) {
                client = nullptr;  // The connector will clean it up.
                return ESP_ERR_TIMEOUT;
            }
            break;
        }
        vTaskDelay(1);
    }
    const auto result = slot->result;
    slot->state = Connector::Idle;
    return result;
}

// In async mode IDF reports short writes, zero on a poll timeout, or the
// mbedTLS WANT_* result. Retry the identical unsent bytes on backpressure.
template <typename Cancelled>
bool write_all(esp_http_client_handle_t client, const char* data, size_t len, Cancelled cancelled,
               int timeout_ms, int64_t deadline_us = INT64_MAX)
{
    auto last_progress = esp_timer_get_time();
    while (len) {
        const auto now = esp_timer_get_time();
        if (cancelled() || now >= deadline_us ||
            now - last_progress >= static_cast<int64_t>(timeout_ms) * 1000) return false;
        // Keep each retry within one TLS record, even on smaller IDF builds.
        constexpr size_t chunk_size = std::min<size_t>(4096, MBEDTLS_SSL_OUT_CONTENT_LEN);
        const int n = esp_http_client_write(client, data, std::min(chunk_size, len));
        if (n == 0 || n == MBEDTLS_ERR_SSL_WANT_WRITE || n == MBEDTLS_ERR_SSL_WANT_READ) {
            vTaskDelay(1);
            continue;
        }
        if (n < 0) return false;
        data += n;
        len -= n;
        last_progress = esp_timer_get_time();
    }
    return !cancelled();
}

}  // namespace openai_http
