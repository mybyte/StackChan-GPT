// SPDX-License-Identifier: MIT
#pragma once
#include <cstdlib>
constexpr int MALLOC_CAP_SPIRAM = 1;
constexpr int MALLOC_CAP_8BIT = 2;
inline bool fail_allocation = false;
inline void* heap_caps_malloc(size_t size, int) { return fail_allocation ? nullptr : std::malloc(size); }
inline void heap_caps_free(void* memory) { std::free(memory); }
