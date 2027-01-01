#pragma once

#include <driver/i2c_master.h>

#include <cstddef>
#include <cstdint>

namespace bn::hw {

// Reads Cellwise's CW2015 battery gauge, which the Eegoread A4 and A4 Lite have
// on I2C. The registers are those of the datasheet for the CW2015CHBD (V1.2).
//
// The gauge measures the battery's voltage but no current. It estimates the
// charge from the voltage and from a profile of the battery, which the maker's
// firmware stored in it. This class writes no profile. The gauge keeps the
// profile while it has power from the battery.
//
// Used by one task. Other tasks can share the bus, because ESP-IDF's driver
// acquires the bus for each transfer.
class Cw2015 {
 public:
  static constexpr std::uint8_t kAddress = 0x62;

  // Adds the gauge to `bus`, and wakes it if it is in its sleep mode, in which
  // it measures nothing. Returns false if the gauge does not answer. The caller
  // may call this again after a failure.
  [[nodiscard]] bool Start(i2c_master_bus_handle_t bus) noexcept;

  // These read one value each. They return false, and leave the value
  // unchanged, if the gauge has not been started or does not answer.
  [[nodiscard]] bool Version(std::uint8_t& version) noexcept;
  [[nodiscard]] bool Millivolts(std::uint16_t& millivolts) noexcept;
  // The charge left in the battery, in whole percent. The value can be over 100
  // if the gauge has no usable estimate.
  [[nodiscard]] bool Percent(std::uint8_t& percent) noexcept;

 private:
  [[nodiscard]] bool Read(std::uint8_t reg, std::uint8_t* out, std::size_t count) noexcept;

  i2c_master_dev_handle_t device_ = nullptr;
};

}  // namespace bn::hw
