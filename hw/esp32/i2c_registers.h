#pragma once

#include <driver/i2c_master.h>

#include <cstddef>
#include <cstdint>
#include <span>

#include "parts/register_clock.h"

// The registers of a clock chip on a board's I2C bus, through ESP-IDF's
// driver.
//
// One task uses it. Other tasks can share the bus, because ESP-IDF's driver
// acquires the bus for each transfer.

namespace bn::hw {

class I2cRegisters final : public RegisterPort {
 public:
  // The most bytes that one Write() takes.
  static constexpr std::size_t kMostWritten = 15;

  // Adds the chip at `address`, which takes at most `hz`, to `bus`. Returns
  // false if the driver rejects it or `bus` is null. Whether the chip answers
  // is known only when it is read.
  [[nodiscard]] bool Start(i2c_master_bus_handle_t bus, std::uint8_t address, std::uint32_t hz) noexcept;

  // Each tries twice at most, and returns false if both tries fail or the
  // chip has not been added.
  [[nodiscard]] bool Read(std::uint8_t reg, std::span<std::uint8_t> out) noexcept override;
  [[nodiscard]] bool Write(std::uint8_t reg, std::span<const std::uint8_t> bytes) noexcept override;

 private:
  i2c_master_dev_handle_t device_ = nullptr;
};

}  // namespace bn::hw
