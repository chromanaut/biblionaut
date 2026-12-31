#pragma once

#include <cstdint>

// A stand-in for ESP-IDF's header (esp_err.h, in this folder), with the
// firmware's tick of 10 ms.

using BaseType_t = int;
using TickType_t = std::uint32_t;

inline constexpr BaseType_t pdFALSE = 0;
inline constexpr BaseType_t pdTRUE = 1;
inline constexpr TickType_t portMAX_DELAY = 0xFFFFFFFF;
inline constexpr TickType_t portTICK_PERIOD_MS = 10;

constexpr TickType_t pdMS_TO_TICKS(std::uint32_t milliseconds) { return milliseconds / portTICK_PERIOD_MS; }
inline void portYIELD_FROM_ISR() {}
