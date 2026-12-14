#include "parts/gt911.h"

#include <driver/i2c_master.h>
#include <esp_err.h>

#include <array>
#include <cstdint>
#include <span>

#include "esp32/bring_up.h"
#include "hw/touch_turns.h"

namespace bn::hw {

namespace {

constexpr std::uint16_t kProduct = 0x8140;
constexpr std::uint16_t kResolution = 0x8048;

}  // namespace

bool Gt911::ReadRegister(std::uint16_t reg, std::span<std::uint8_t> bytes) noexcept {
  const std::array<std::uint8_t, 2> address = {static_cast<std::uint8_t>(reg >> 8U),
                                               static_cast<std::uint8_t>(reg & 0xFFU)};
  return i2c_master_transmit_receive(device_, address.data(), address.size(), bytes.data(), bytes.size(),
                                     kBoardI2cTimeoutMs) == ESP_OK;
}

bool Gt911::Find(i2c_master_bus_handle_t bus, std::span<const std::uint8_t> addresses) noexcept {
  for (const std::uint8_t address : addresses) {
    i2c_device_config_t config = {};
    config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    config.device_address = address;
    config.scl_speed_hz = kBoardI2cHz;
    if (i2c_master_bus_add_device(bus, &config, &device_) != ESP_OK) {
      device_ = nullptr;
      continue;
    }
    std::array<std::uint8_t, 4> name{};
    std::array<std::uint8_t, 4> most{};
    if (ReadRegister(kProduct, name) && name[0] == '9' && name[1] == '1' && name[2] == '1' &&
        ReadRegister(kResolution, most)) {
      address_ = address;
      xMax_ = static_cast<std::uint16_t>(unsigned{most[0]} | (unsigned{most[1]} << 8U));
      yMax_ = static_cast<std::uint16_t>(unsigned{most[2]} | (unsigned{most[3]} << 8U));
      return true;
    }
    i2c_master_bus_rm_device(device_);
    device_ = nullptr;
  }
  return false;
}

TouchReport Gt911::Read() noexcept {
  if (device_ == nullptr) {
    return {};
  }
  std::array<std::uint8_t, kTouchReportBytes> bytes{};
  const TouchReport report = ReadRegister(kTouchReportRegister, bytes) ? ParseTouchReport(bytes) : TouchReport{};
  if (report.fresh) {
    const std::array<std::uint8_t, 3> clear = {static_cast<std::uint8_t>(kTouchReportRegister >> 8U),
                                               static_cast<std::uint8_t>(kTouchReportRegister & 0xFFU), 0};
    (void)i2c_master_transmit(device_, clear.data(), clear.size(), kBoardI2cTimeoutMs);
  }
  return report;
}

}  // namespace bn::hw
