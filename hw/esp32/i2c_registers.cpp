#include "esp32/i2c_registers.h"

#include <driver/i2c_master.h>
#include <esp_err.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "esp32/bring_up.h"

namespace bn::hw {

namespace {

constexpr int kTries = 2;

}  // namespace

bool I2cRegisters::Start(i2c_master_bus_handle_t bus, std::uint8_t address, std::uint32_t hz) noexcept {
  if (bus == nullptr) {
    return false;
  }
  if (device_ != nullptr) {
    return true;
  }
  i2c_device_config_t config = {};
  config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  config.device_address = address;
  config.scl_speed_hz = hz;
  return i2c_master_bus_add_device(bus, &config, &device_) == ESP_OK;
}

bool I2cRegisters::Read(std::uint8_t reg, std::span<std::uint8_t> out) noexcept {
  for (int tries = 0; device_ != nullptr && tries < kTries; ++tries) {
    if (i2c_master_transmit_receive(device_, &reg, 1, out.data(), out.size(), kBoardI2cTimeoutMs) == ESP_OK) {
      return true;
    }
  }
  return false;
}

bool I2cRegisters::Write(std::uint8_t reg, std::span<const std::uint8_t> bytes) noexcept {
  if (bytes.size() > kMostWritten) {
    return false;
  }
  std::array<std::uint8_t, kMostWritten + 1> message{};
  message[0] = reg;
  std::ranges::copy(bytes, message.begin() + 1);
  for (int tries = 0; device_ != nullptr && tries < kTries; ++tries) {
    if (i2c_master_transmit(device_, message.data(), bytes.size() + 1, kBoardI2cTimeoutMs) == ESP_OK) {
      return true;
    }
  }
  return false;
}

}  // namespace bn::hw
