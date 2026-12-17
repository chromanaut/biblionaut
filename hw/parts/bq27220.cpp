#include "parts/bq27220.h"

#include <driver/i2c_master.h>
#include <esp_err.h>

#include <array>
#include <cstdint>

#include "esp32/bring_up.h"

namespace bn::hw {

namespace {

constexpr std::uint8_t kAddress = 0x55;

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

bool Bq27220::Start(i2c_master_bus_handle_t bus) noexcept {
  if (bus == nullptr) {
    return false;
  }
  // The first read can fail even when the gauge was added to the bus.
  // Keep its handle for the second attempt and for any later Start.
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (device_ == nullptr && !AddI2cPart(bus, kAddress, device_)) {
      continue;
    }
    std::uint16_t millivolts = 0;
    if (Millivolts(millivolts)) {
      return true;
    }
  }
  return false;
}

bool Bq27220::Word(std::uint8_t command, std::uint16_t& value) noexcept {
  if (device_ == nullptr) {
    return false;
  }
  std::array<std::uint8_t, 2> bytes{};
  if (i2c_master_transmit_receive(device_, &command, 1, bytes.data(), bytes.size(), kBoardI2cTimeoutMs) != ESP_OK) {
    return false;
  }
  value = static_cast<std::uint16_t>(unsigned{bytes[0]} | (unsigned{bytes[1]} << 8U));
  return true;
}

bool Bq27220::Millivolts(std::uint16_t& millivolts) noexcept { return Word(kVoltage, millivolts); }

bool Bq27220::Milliamps(std::int16_t& milliamps) noexcept {
  std::uint16_t word = 0;
  if (!Word(kCurrent, word)) {
    return false;
  }
  milliamps = static_cast<std::int16_t>(word);
  return true;
}

bool Bq27220::RemainingMah(std::uint16_t& mah) noexcept { return Word(kRemaining, mah); }

bool Bq27220::FullMah(std::uint16_t& mah) noexcept { return Word(kFull, mah); }

bool Bq27220::CountedOutMah(std::int16_t& mah) noexcept {
  std::uint16_t word = 0;
  if (!Word(kCountedOut, word)) {
    return false;
  }
  mah = static_cast<std::int16_t>(word);
  return true;
}

bool Bq27220::Percent(std::uint16_t& percent) noexcept { return Word(kCharge, percent); }

bool Bq27220::TenthsCelsius(std::int32_t& tenths) noexcept {
  std::uint16_t tenthsKelvin = 0;
  if (!Word(kTemperature, tenthsKelvin)) {
    return false;
  }
  tenths = std::int32_t{tenthsKelvin} - kZeroCelsiusInTenthsOfKelvin;
  return true;
}

}  // namespace bn::hw
