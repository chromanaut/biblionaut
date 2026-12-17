#include "eegoreada4/cw2015.h"

#include <driver/i2c_master.h>
#include <esp_err.h>

#include <array>
#include <cstddef>
#include <cstdint>

#include "esp32/bring_up.h"

namespace bn::hw {

namespace {

constexpr std::uint8_t kVersion = 0x00;
constexpr std::uint8_t kVoltage = 0x02;  // 14 bits in two bytes, the high byte first.
constexpr std::uint8_t kCharge = 0x04;   // Whole percent; the byte after it holds 256ths of a percent.
constexpr std::uint8_t kMode = 0x0A;

// The mode register's top two bits, both set while the gauge sleeps.
constexpr std::uint8_t kAsleep = 0xC0;
constexpr std::uint8_t kAwake = 0x00;

constexpr std::uint32_t kMicrovoltsPerStep = 305;

}  // namespace

bool Cw2015::Read(std::uint8_t reg, std::uint8_t* out, std::size_t count) noexcept {
  return device_ != nullptr && i2c_master_transmit_receive(device_, &reg, 1, out, count, kBoardI2cTimeoutMs) == ESP_OK;
}

bool Cw2015::Start(i2c_master_bus_handle_t bus) noexcept {
  if (device_ == nullptr && (bus == nullptr || !AddI2cPart(bus, kAddress, device_))) {
    return false;
  }
  std::uint8_t mode = 0;
  if (!Read(kMode, &mode, 1)) {
    return false;
  }
  if ((mode & kAsleep) != kAsleep) {
    return true;
  }
  const std::array<std::uint8_t, 2> wake = {kMode, kAwake};
  return i2c_master_transmit(device_, wake.data(), wake.size(), kBoardI2cTimeoutMs) == ESP_OK;
}

bool Cw2015::Version(std::uint8_t& version) noexcept { return Read(kVersion, &version, 1); }

bool Cw2015::Millivolts(std::uint16_t& millivolts) noexcept {
  std::array<std::uint8_t, 2> bytes{};
  if (!Read(kVoltage, bytes.data(), bytes.size())) {
    return false;
  }
  const std::uint32_t steps = ((std::uint32_t{bytes[0]} & 0x3FU) << 8U) | bytes[1];
  millivolts = static_cast<std::uint16_t>(((steps * kMicrovoltsPerStep) + 500U) / 1000U);
  return true;
}

bool Cw2015::Percent(std::uint8_t& percent) noexcept { return Read(kCharge, &percent, 1); }

}  // namespace bn::hw
