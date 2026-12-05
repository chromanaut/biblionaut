#pragma once

#include <driver/i2c_master.h>

#include <cstdint>

// TI's BQ27220 battery gauge, on I2C at 0x55: the T5's, and the X3's.
//
// It measures the battery itself, with a resistor of its own in the
// battery's line: the voltage; the current, once a second, in whole
// milliamps, positive while the battery is charged and negative while it is
// drawn on; and the charge it counts as left. It is only read here: nothing
// is written to it, and its settings are its maker's.
//
// What it can tell is set by those settings, which are not read here. With
// TI's defaults (SLUUBD4A, the gauge's technical reference) a current within
// 5 mA of none is said to be none, and below 10 mA the gauge sleeps itself
// and measures once every 20 s. So it can tell a device awake from one with
// its clock lowered, but not what light sleep draws: for that, the charge it
// counts, over a long run.
//
// Used by one task. The bus can be shared with other tasks: ESP-IDF's
// driver takes the bus for each transfer.

namespace bn::hw {

class BatteryGauge {
 public:
  // The gauge on `bus`. False if it cannot be added to the bus; whether it
  // answers is found when it is read.
  [[nodiscard]] bool Start(i2c_master_bus_handle_t bus) noexcept;

  // Each false if the gauge has not been started or did not answer, with
  // the value left as it was.
  [[nodiscard]] bool Millivolts(std::uint16_t& millivolts) noexcept;
  [[nodiscard]] bool Milliamps(std::int16_t& milliamps) noexcept;
  [[nodiscard]] bool RemainingMah(std::uint16_t& mah) noexcept;
  [[nodiscard]] bool Percent(std::uint16_t& percent) noexcept;
  // Tenths of a degree Celsius, as its sensor measures them.
  [[nodiscard]] bool TenthsCelsius(std::int32_t& tenths) noexcept;

 private:
  // Two bytes from `command`, the least significant first.
  [[nodiscard]] bool Word(std::uint8_t command, std::uint16_t& value) noexcept;

  i2c_master_dev_handle_t device_ = nullptr;
};

}  // namespace bn::hw
