#pragma once

#include <cstdint>

// A stand-in for ESP-IDF's header (port_model.h).

std::uint64_t esp_gpio_revoke(std::uint64_t pins);
