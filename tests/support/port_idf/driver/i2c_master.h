#pragma once

#include <cstddef>
#include <cstdint>

#include "esp_err.h"

using i2c_master_bus_handle_t = struct i2c_master_bus*;
using i2c_master_dev_handle_t = struct i2c_master_dev*;

enum i2c_addr_bit_len_t { I2C_ADDR_BIT_LEN_7 };

struct i2c_device_config_t {
  i2c_addr_bit_len_t dev_addr_length;
  std::uint16_t device_address;
  std::uint32_t scl_speed_hz;
};

esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t bus, const i2c_device_config_t* config,
                                    i2c_master_dev_handle_t* device);
esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t device);
esp_err_t i2c_master_transmit(i2c_master_dev_handle_t device, const std::uint8_t* bytes, std::size_t count,
                              int timeoutMs);
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t device, const std::uint8_t* out, std::size_t outCount,
                                      std::uint8_t* in, std::size_t inCount, int timeoutMs);
