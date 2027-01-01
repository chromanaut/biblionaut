#include "parts/bq27220.h"

#include <driver/i2c_master.h>
#include <esp_err.h>

#include <array>
#include <cstdint>

#include "core/power.h"
#include "esp32/bring_up.h"

namespace bn::hw {

namespace {

constexpr std::uint8_t kAddress = 0x55;

// The gauge's standard commands, each two bytes (SLUUBD4A, table 2-1).
constexpr std::uint8_t kVoltage = 0x08;     // Millivolts.
constexpr std::uint8_t kCurrent = 0x0C;     // Milliamps, signed: measured once a second.
constexpr std::uint8_t kRemaining = 0x10;   // Milliamp hours.
constexpr std::uint8_t kFull = 0x12;        // Milliamp hours that a full battery holds.
constexpr std::uint8_t kCountedOut = 0x22;  // Milliamp hours, signed.
constexpr std::uint8_t kCharge = 0x2C;      // Percent: kRemaining of kFull, rounded up.

}  // namespace

bool Bq27220::Start(i2c_master_bus_handle_t bus) noexcept {
  if (started_) {
    return true;
  }
  if (bus == nullptr) {
    return false;
  }
  // The first read can fail even if the driver has added the gauge to the bus.
  // Keep the gauge's handle for the second attempt, and for any later Start().
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (device_ == nullptr && !AddI2cPart(bus, kAddress, device_)) {
      continue;
    }
    std::uint16_t millivolts = 0;
    if (Millivolts(millivolts)) {
      started_ = true;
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

bool Bq27220::SignedWord(std::uint8_t command, std::int16_t& value) noexcept {
  std::uint16_t word = 0;
  if (!Word(command, word)) {
    return false;
  }
  value = static_cast<std::int16_t>(word);
  return true;
}

core::BatteryReading Bq27220::Battery() noexcept {
  std::uint16_t millivolts = 0;
  if (!started_ || !Millivolts(millivolts)) {
    return {};
  }
  return {.ok = true, .calibrated = true, .millivolts = millivolts, .least = millivolts, .most = millivolts};
}

core::BatteryCurrent Bq27220::Current() noexcept {
  core::BatteryCurrent current;
  if (!started_ || !Milliamps(current.milliamps) || !RemainingMah(current.remainingMah) ||
      !Word(kFull, current.fullMah) || !Word(kCharge, current.percent) ||
      !SignedWord(kCountedOut, current.countedOutMah)) {
    return {};
  }
  current.ok = true;
  return current;
}

bool Bq27220::Millivolts(std::uint16_t& millivolts) noexcept { return Word(kVoltage, millivolts); }

bool Bq27220::Milliamps(std::int16_t& milliamps) noexcept { return SignedWord(kCurrent, milliamps); }

bool Bq27220::RemainingMah(std::uint16_t& mah) noexcept { return Word(kRemaining, mah); }

}  // namespace bn::hw
