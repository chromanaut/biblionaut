#pragma once

#include <cstdint>

int esp_rom_printf(const char* format, ...) __attribute__((format(printf, 1, 2)));
void esp_rom_delay_us(std::uint32_t us);
