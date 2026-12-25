#pragma once

#include <driver/gpio.h>

#include "parts/bare_i2c.h"

namespace bn::hw {

// The two pins of a board's I2C bus, taken from the I2C unit and driven by
// hand through the chip's registers. Only for code that runs while the
// firmware crashes (esp32/crash_action.h): it takes the pins whatever the I2C
// driver was doing, and never gives them back. The restart that follows does.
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

// Lowers an output pin through the chip's registers, for the same code.
void LowerPinInCrash(gpio_num_t pin) noexcept;

}  // namespace bn::hw
