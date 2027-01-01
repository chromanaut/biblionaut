#pragma once

#include <driver/gpio.h>

#include "parts/bare_i2c.h"

namespace bn::hw {

// Drives the two pins of a board's I2C bus through the chip's GPIO registers
// (parts/bare_i2c.h). The constructor disconnects the pins from the I2C unit,
// even during a transfer, and this class never reconnects them. The restart
// after a crash reconnects them, or the next bus that the firmware opens on
// them. So use this class only in code that runs while the firmware crashes
// (esp32/crash_action.h), or while no bus is open on the pins.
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

// Frees a bus whose data line a part holds low because the last run ended in
// the middle of a byte (BareI2c::Free()). Call it only while no bus is open on
// the pins. If the data line is high, this function sends no clock.
//
// Do not use i2c_master_bus_reset() instead, because it always sends nine
// clocks. An expander that was receiving a byte for its output register could
// read those clocks as ones, and raise the lines that switch on a panel's
// voltages.
void FreeI2cPins(gpio_num_t data, gpio_num_t clock) noexcept;

// Lowers an output pin through the chip's registers. Use it in code that runs
// while the firmware crashes.
void LowerPinInCrash(gpio_num_t pin) noexcept;

}  // namespace bn::hw
