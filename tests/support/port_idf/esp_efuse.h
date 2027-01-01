#pragma once

#include <cstddef>

#include "esp_err.h"

struct esp_efuse_desc_t {
  int bits;
};

// Reads Model::factoryMac. Fails if `field` is not ESP_EFUSE_MAC or `bits` is
// not its size.
esp_err_t esp_efuse_read_field_blob(const esp_efuse_desc_t* field[], void* to, std::size_t bits);
