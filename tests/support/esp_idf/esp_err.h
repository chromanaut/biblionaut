#pragma once

// A stand-in for ESP-IDF's header of the same name, for tests that run a
// device's driver on the desktop. The headers in this folder declare only
// what hw/parts/ssd1677.cpp and the link that it sends through use, and the
// test that runs the driver defines the functions
// (tests/unit/hw/ssd1677_test.cpp).

using esp_err_t = int;

inline constexpr esp_err_t ESP_OK = 0;
inline constexpr esp_err_t ESP_ERR_INVALID_STATE = 0x103;
