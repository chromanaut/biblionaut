#pragma once

#include <esp_err.h>

#include <cstddef>
#include <cstdint>

// A stand-in for ESP-IDF's header (idf_model.h).

struct i2c_master_bus_t;
struct i2c_master_dev_t;
using i2c_master_bus_handle_t = i2c_master_bus_t*;
using i2c_master_dev_handle_t = i2c_master_dev_t*;

esp_err_t i2c_del_master_bus(i2c_master_bus_handle_t bus);

struct i2c_device_config_t {
  std::uint16_t device_address;
  std::uint32_t scl_speed_hz;
};
esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t bus, const i2c_device_config_t* config,
                                    i2c_master_dev_handle_t* device);
esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t device);

esp_err_t i2c_master_transmit(i2c_master_dev_handle_t device, const std::uint8_t* bytes, std::size_t count,
                              int timeoutMs);
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t device, const std::uint8_t* bytes, std::size_t count,
                                      std::uint8_t* out, std::size_t outCount, int timeoutMs);
