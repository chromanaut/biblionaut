#pragma once

#include <driver/i2c_master.h>

namespace bn::hw {

// These boards keep the I2C bus that identified them. Only a successful
// probe grants access to the bus and permits a driver to use the other
// pins. Call from one task at startup before starting the drivers.
class I2cBoard {
 public:
  using Probe = i2c_master_bus_handle_t (*)() noexcept;

  explicit constexpr I2cBoard(Probe probe) noexcept : probe_(probe) {}

  [[nodiscard]] i2c_master_bus_handle_t Bus() const noexcept { return probe_(); }
  [[nodiscard]] bool Found() const noexcept { return Bus() != nullptr; }

  // Cache failure too. Repeating a probe could reconfigure pins while a
  // driver uses them. Each board owns its probe and its startup sequence.
  template <Probe ProbeBoard>
  static i2c_master_bus_handle_t DetectOnce() noexcept {
    static const auto kBus = ProbeBoard();
    return kBus;
  }

 private:
  Probe probe_;
};

}  // namespace bn::hw
