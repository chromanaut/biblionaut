#pragma once

#include <cstdint>

using TickType_t = std::uint32_t;
using BaseType_t = int;
using UBaseType_t = unsigned;

inline constexpr BaseType_t pdTRUE = 1;
inline constexpr TickType_t portMAX_DELAY = 0xFFFFFFFF;

// One tick is a millisecond here.
constexpr TickType_t pdMS_TO_TICKS(std::uint32_t milliseconds) { return milliseconds; }
