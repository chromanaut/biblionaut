#pragma once

#include <cstdint>

// A stand-in for ESP-IDF's header (idf_model.h).

// The RTC's counter, which starts with the chip, and the microseconds that
// `cycles` of it take at a rate that esp_clk_slowclk_cal_get() gives.
std::uint64_t rtc_time_get();
std::uint64_t rtc_time_slowclk_to_us(std::uint64_t cycles, std::uint32_t period);
