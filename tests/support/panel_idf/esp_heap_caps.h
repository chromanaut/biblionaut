#pragma once

#include <cstddef>
#include <cstdint>

// A stand-in for ESP-IDF's header (idf_model.h). The model has one kind of
// memory.

inline constexpr std::uint32_t MALLOC_CAP_DMA = 1U << 3U;
inline constexpr std::uint32_t MALLOC_CAP_SPIRAM = 1U << 10U;
inline constexpr std::uint32_t MALLOC_CAP_INTERNAL = 1U << 11U;

void* heap_caps_malloc(std::size_t bytes, std::uint32_t caps);
void heap_caps_free(void* memory);
