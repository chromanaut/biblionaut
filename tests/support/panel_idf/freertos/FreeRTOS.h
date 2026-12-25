#pragma once

#include <cstdint>

// A stand-in for ESP-IDF's header (idf_model.h), with the firmware's tick of
// 10 ms.

using BaseType_t = int;
using UBaseType_t = unsigned;
using TickType_t = std::uint32_t;

inline constexpr BaseType_t pdFALSE = 0;
inline constexpr BaseType_t pdTRUE = 1;
inline constexpr BaseType_t pdPASS = 1;
inline constexpr TickType_t portMAX_DELAY = 0xFFFFFFFFU;
inline constexpr TickType_t portTICK_PERIOD_MS = 10;

template <typename Number>
constexpr TickType_t pdMS_TO_TICKS(Number ms) {
  return static_cast<TickType_t>(static_cast<std::uint64_t>(ms) / portTICK_PERIOD_MS);
}
inline void portYIELD_FROM_ISR() {}

int xPortGetCoreID();
