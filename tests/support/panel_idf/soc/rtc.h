#pragma once

#include <cstdint>

// A stand-in for ESP-IDF's header (idf_model.h).

// Returns the RTC's counter, which starts at 0 when the chip starts.
std::uint64_t rtc_time_get();
// Converts cycles of that counter to microseconds. esp_clk_slowclk_cal_get()
// returns the period.
std::uint64_t rtc_time_slowclk_to_us(std::uint64_t cycles, std::uint32_t period);
