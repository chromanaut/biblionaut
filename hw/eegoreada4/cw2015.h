#pragma once

#include <driver/i2c_master.h>

#include <cstddef>
#include <cstdint>

// Cellwise's CW2015 battery gauge, on I2C at 0x62, which the Eegoread A4 and
// A4 Lite have.
//
// The gauge measures the battery's voltage, and works out how much of its
// charge is left from that voltage and from a profile of the battery that it
// holds. It has no resistor in the battery's line, so it measures no current.
// The profile is the one that the maker's firmware gave it: this code writes
// no profile. The gauge keeps it for as long as it has power, which it gets
// from the battery.
//
// The registers are those of Cellwise's datasheet for the CW2015CHBD (V1.2).
//
// One task uses it. Other tasks can share the bus, because ESP-IDF's driver
// acquires the bus for each transfer.

namespace bn::hw {

class Cw2015 {
 public:
  static constexpr std::uint8_t kAddress = 0x62;

  // Adds the gauge on `bus`, and wakes it if it is in its sleep mode, in which
  // it measures nothing. Returns false if it does not answer.
  [[nodiscard]] bool Start(i2c_master_bus_handle_t bus) noexcept;

  // Each returns false, and leaves the value unchanged, if the gauge has not
  // been started or did not answer.
  [[nodiscard]] bool Version(std::uint8_t& version) noexcept;
  [[nodiscard]] bool Millivolts(std::uint16_t& millivolts) noexcept;
  // How much of the battery's charge is left, in whole percent.
  [[nodiscard]] bool Percent(std::uint8_t& percent) noexcept;

 private:
  [[nodiscard]] bool Read(std::uint8_t reg, std::uint8_t* out, std::size_t count) noexcept;

  i2c_master_dev_handle_t device_ = nullptr;
};

}  // namespace bn::hw
