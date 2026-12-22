/* SPDX-License-Identifier: MIT */
#pragma once

#include <cstddef>
#include <cstdint>

constexpr int ESP_OK = 0;
enum esp_partition_type_t { ESP_PARTITION_TYPE_DATA = 1 };
enum esp_partition_subtype_t { ESP_PARTITION_SUBTYPE_ANY = 0xff };

struct esp_partition_t {
    uint32_t address;
    uint32_t size;
    bool encrypted;
};

const esp_partition_t* esp_partition_find_first(esp_partition_type_t type, esp_partition_subtype_t subtype,
                                                 const char* label);
int esp_partition_read(const esp_partition_t* partition, size_t offset, void* dst, size_t size);
int esp_partition_write(const esp_partition_t* partition, size_t offset, const void* src, size_t size);
