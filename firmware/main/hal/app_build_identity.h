#pragma once

#include <array>
#include <esp_app_desc.h>

inline std::array<char, 65> app_build_identity()
{
    const auto& digest = esp_app_get_description()->app_elf_sha256;
    constexpr char hex[] = "0123456789abcdef";
    std::array<char, 65> identity{};
    for (size_t i = 0; i < sizeof(digest); ++i) {
        identity[2 * i]     = hex[digest[i] >> 4];
        identity[2 * i + 1] = hex[digest[i] & 15];
    }
    return identity;
}
