#pragma once

// The headers in this folder replace ESP-IDF's headers of the same names, so
// that a test can run the SSD1677's driver on the desktop. They declare only
// what hw/parts/ssd1677.cpp and hw/parts/spi_panel_link.cpp use.
// tests/unit/hw/ssd1677_test.cpp defines the functions.

using esp_err_t = int;

inline constexpr esp_err_t ESP_OK = 0;
inline constexpr esp_err_t ESP_ERR_INVALID_STATE = 0x103;
