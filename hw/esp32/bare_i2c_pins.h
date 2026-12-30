#pragma once

#include <driver/gpio.h>

#include "parts/bare_i2c.h"

namespace bn::hw {

// The two pins of a board's I2C bus, taken from the I2C unit and driven by
// hand through the chip's registers. Only for code that runs while the
// firmware crashes (esp32/crash_action.h), or while no bus is open
// (FreeI2cPins(), below): it takes the pins whatever the I2C driver was
// doing, and does not give them back. The restart that follows a crash does,
// or the bus that is opened next.
class BareI2cPins final : public BareI2c::Pins {
 public:
  BareI2cPins(gpio_num_t data, gpio_num_t clock) noexcept;

  void SetData(bool high) noexcept override;
  void SetClock(bool high) noexcept override;
  bool Data() noexcept override;
  bool Clock() noexcept override;
  void HalfBit() noexcept override;

 private:
  gpio_num_t data_;
  gpio_num_t clock_;
};

// Clocks a part that holds the data line low, because the last run ended in
// the middle of its byte, until it lets go (BareI2c::Free()). Only while no bus
// is open on the pins. A bus whose data line is high gets no clock. That is why
// this is not i2c_master_bus_reset(), which sends nine clocks whatever the line
// does: an expander whose output register was being written would take those
// after the line rose for a byte of ones, and could raise the lines that
// switch a panel's voltages on.
void FreeI2cPins(gpio_num_t data, gpio_num_t clock) noexcept;

// Lowers an output pin through the chip's registers, for code that runs while
// the firmware crashes.
void LowerPinInCrash(gpio_num_t pin) noexcept;

}  // namespace bn::hw
