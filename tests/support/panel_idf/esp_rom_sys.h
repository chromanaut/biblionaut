#pragma once

#include <cstdint>

// A stand-in for ESP-IDF's header (idf_model.h).

void esp_rom_delay_us(std::uint32_t us);

// Prints nothing.
template <typename... Arguments>
int esp_rom_printf(const char* /*format*/, Arguments... /*arguments*/) {
  return 0;
}
