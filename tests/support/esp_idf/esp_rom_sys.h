#pragma once

#include <cstdint>

// A stand-in for ESP-IDF's header (esp_err.h, in this folder).

void esp_rom_delay_us(std::uint32_t us);
