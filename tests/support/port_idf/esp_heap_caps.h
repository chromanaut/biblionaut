#pragma once

#include <cstddef>
#include <cstdint>

// A stand-in for ESP-IDF's header (port_model.h). The model has no PSRAM.

inline constexpr std::uint32_t MALLOC_CAP_SPIRAM = 1U << 10U;

void* heap_caps_malloc(std::size_t bytes, std::uint32_t caps);
void heap_caps_free(void* memory);
std::size_t heap_caps_get_total_size(std::uint32_t caps);
std::size_t heap_caps_get_free_size(std::uint32_t caps);
