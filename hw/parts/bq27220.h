#pragma once

#include <driver/i2c_master.h>

#include <cstdint>

#include "core/power.h"

// TI's BQ27220 battery gauge, on I2C at 0x55, which the T5, the X3 and both
// Metalio boards have.
//
// The gauge measures the battery itself, through its own resistor in the
// battery's line. It measures the voltage; the current, once a second, in
// whole milliamps, positive while the battery charges and negative while the
// device draws on it; and the remaining charge that it counts. This code only
// reads the gauge: it writes nothing to it, and the gauge keeps its maker's
// settings.
//
// Those settings, which this code does not read (the T5's startup report
// shows the capacity they give the battery, t5/board.h), determine what the
// gauge can measure. With TI's defaults (SLUUBD4A, the gauge's technical
// reference), the gauge reports a current within 5 mA of zero as zero, and
// below 10 mA it puts itself to sleep and measures once every 20 s. So it can
// distinguish an awake device from one with its clock lowered, but it cannot
// measure what light sleep draws. For that, use the charge it counts over a
// long run.
//
// One task uses it. Other tasks can share the bus, because ESP-IDF's driver
// acquires the bus for each transfer.

namespace bn::hw {

class Bq27220 {
 public:
  // Adds the gauge once and checks that it answers by reading its voltage.
  // Tries twice at most. The caller may try again after a failure. Once the
  // gauge has answered, returns true without asking it again.
  [[nodiscard]] bool Start(i2c_master_bus_handle_t bus) noexcept;

  // Whether a Start() has succeeded.
  [[nodiscard]] bool Started() const noexcept { return started_; }

  // The readings that a board's power port returns (core/power.h). Each is
  // "not ok", with every value 0, until a Start() has succeeded, and when the
  // gauge does not answer for any one of its values.
  //
  // The gauge applies its own calibration to the voltage and measures it once
  // a second, so one reading is enough: the mean, the least and the most are
  // the same.
  [[nodiscard]] core::BatteryReading Battery() noexcept;
  // The gauge clears the charge it has counted out of the battery when it
  // counts the battery as full (RawCoulombCount()). TI calls that count
  // unsigned, but on a T5 that the gauge never counted as full it ran below
  // zero (a reading of 63,812), so this reads it as signed.
  [[nodiscard]] core::BatteryCurrent Current() noexcept;

  // Single values. Each returns false, and leaves the value unchanged, if the
  // gauge has not been added to the bus or does not answer.
  [[nodiscard]] bool Millivolts(std::uint16_t& millivolts) noexcept;
  [[nodiscard]] bool Milliamps(std::int16_t& milliamps) noexcept;
  [[nodiscard]] bool RemainingMah(std::uint16_t& mah) noexcept;

 private:
  // Reads two bytes from `command`, least significant first.
  [[nodiscard]] bool Word(std::uint8_t command, std::uint16_t& value) noexcept;
  // The same for a value that the gauge gives as signed.
  [[nodiscard]] bool SignedWord(std::uint8_t command, std::int16_t& value) noexcept;

  i2c_master_dev_handle_t device_ = nullptr;
  bool started_ = false;
};

}  // namespace bn::hw
