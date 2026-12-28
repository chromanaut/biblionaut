#pragma once

#include <cstddef>

#include "esp_err.h"

struct esp_efuse_desc_t {
  int bits;
};

// Reads Model::factoryMac if `field` is ESP_EFUSE_MAC and `bits` is its
// size, and fails otherwise.
esp_err_t esp_efuse_read_field_blob(const esp_efuse_desc_t* field[], void* to, std::size_t bits);
