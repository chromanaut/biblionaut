#include "esp32/battery_gauge.h"

#include <driver/i2c_master.h>
#include <esp_err.h>

#include <array>
#include <cstdint>

namespace bn::hw {

namespace {

constexpr std::uint8_t kAddress = 0x55;
constexpr std::uint32_t kClockHz = 400000;
// A timeout shorter than FreeRTOS's tick counts as none (as in t5/board.cpp).
constexpr int kTimeoutMs = 20;

// The gauge's standard commands, each two bytes (SLUUBD4A, table 2-1).
constexpr std::uint8_t kTemperature = 0x06;  // Tenths of a kelvin.
constexpr std::uint8_t kVoltage = 0x08;      // Millivolts.
constexpr std::uint8_t kCurrent = 0x0C;      // Milliamps, signed: measured once a second.
constexpr std::uint8_t kRemaining = 0x10;    // Milliamp hours.
constexpr std::uint8_t kFull = 0x12;         // Milliamp hours.
constexpr std::uint8_t kCountedOut = 0x22;   // Milliamp hours.
constexpr std::uint8_t kCharge = 0x2C;       // Percent.

constexpr std::int32_t kZeroCelsiusInTenthsOfKelvin = 2732;

}  // namespace

bool BatteryGauge::Start(i2c_master_bus_handle_t bus) noexcept {
  if (device_ != nullptr) {
    return true;
  }
  if (bus == nullptr) {
    return false;
  }
  i2c_device_config_t config = {};
  config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  config.device_address = kAddress;
  config.scl_speed_hz = kClockHz;
  if (i2c_master_bus_add_device(bus, &config, &device_) != ESP_OK) {
    device_ = nullptr;
    return false;
  }
  return true;
}

bool BatteryGauge::Word(std::uint8_t command, std::uint16_t& value) noexcept {
  if (device_ == nullptr) {
    return false;
  }
  std::array<std::uint8_t, 2> bytes{};
  if (i2c_master_transmit_receive(device_, &command, 1, bytes.data(), bytes.size(), kTimeoutMs) != ESP_OK) {
    return false;
  }
  value = static_cast<std::uint16_t>(unsigned{bytes[0]} | (unsigned{bytes[1]} << 8U));
  return true;
}

bool BatteryGauge::Millivolts(std::uint16_t& millivolts) noexcept { return Word(kVoltage, millivolts); }

bool BatteryGauge::Milliamps(std::int16_t& milliamps) noexcept {
  std::uint16_t word = 0;
  if (!Word(kCurrent, word)) {
    return false;
  }
  milliamps = static_cast<std::int16_t>(word);
  return true;
}

bool BatteryGauge::RemainingMah(std::uint16_t& mah) noexcept { return Word(kRemaining, mah); }

bool BatteryGauge::FullMah(std::uint16_t& mah) noexcept { return Word(kFull, mah); }

bool BatteryGauge::CountedOutMah(std::int16_t& mah) noexcept {
  std::uint16_t word = 0;
  if (!Word(kCountedOut, word)) {
    return false;
  }
  mah = static_cast<std::int16_t>(word);
  return true;
}

bool BatteryGauge::Percent(std::uint16_t& percent) noexcept { return Word(kCharge, percent); }

bool BatteryGauge::TenthsCelsius(std::int32_t& tenths) noexcept {
  std::uint16_t tenthsKelvin = 0;
  if (!Word(kTemperature, tenthsKelvin)) {
    return false;
  }
  tenths = std::int32_t{tenthsKelvin} - kZeroCelsiusInTenthsOfKelvin;
  return true;
}

}  // namespace bn::hw
