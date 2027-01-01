#pragma once

#include <driver/i2c_master.h>

#include <cstdint>

#include "core/power.h"

// TI's BQ27220 battery gauge, on I2C at 0x55, which the T5, the X3, and both
// Metalio boards have.
//
// The gauge measures the battery through its own resistor in the battery's
// line. It reports the battery's voltage, its current in whole milliamps, and
// the remaining charge that it counts. It measures the current once a second.
// The current is positive while the battery charges, and negative while the
// device discharges it. This driver only reads the gauge, which keeps the
// settings that its maker gave it.
//
// Those settings limit what the gauge can measure. This driver does not read
// them, but the T5's startup report shows the battery capacity that they state
// (t5/board.h). With TI's defaults (SLUUBD4A, the gauge's technical reference),
// the gauge reports a current within 5 mA of zero as zero. Below 10 mA, it
// sleeps, and measures once every 20 s. So the gauge's current can distinguish
// an awake device from a device with its clock lowered, but cannot show what
// light sleep draws. For that, use the charge that the gauge counts over a long
// run.
//
// Used by one task. Other tasks can share the bus, because ESP-IDF's driver
// acquires the bus for each transfer.

namespace bn::hw {

class Bq27220 {
 public:
  // Adds the gauge to the bus, and checks that it answers by reading its
  // voltage. Tries at most twice. After a failure, the caller may call it
  // again. After a success, it returns true without reading the gauge.
  [[nodiscard]] bool Start(i2c_master_bus_handle_t bus) noexcept;

  // Returns whether a Start() has succeeded.
  [[nodiscard]] bool Started() const noexcept { return started_; }

  // The readings that a board's power port returns (core/power.h). A reading
  // has `ok` false and every value 0 until a Start() has succeeded, and if the
  // gauge does not return all of its values.
  //
  // Battery() reads the voltage once, because the gauge calibrates it and
  // measures it once a second. The mean, the least, and the most are therefore
  // equal.
  [[nodiscard]] core::BatteryReading Battery() noexcept;
  // When the gauge counts the battery as full, it clears the charge that it has
  // counted out of the battery (RawCoulombCount()). TI calls that count
  // unsigned, but this driver reads it as signed: on a T5 whose gauge never
  // counted the battery as full, the count fell below zero (a reading of
  // 63,812).
  [[nodiscard]] core::BatteryCurrent Current() noexcept;

  // Read single values. Each returns false, and leaves the value unchanged, if
  // the gauge is not on the bus yet or does not answer.
  [[nodiscard]] bool Millivolts(std::uint16_t& millivolts) noexcept;
  [[nodiscard]] bool Milliamps(std::int16_t& milliamps) noexcept;
  [[nodiscard]] bool RemainingMah(std::uint16_t& mah) noexcept;

 private:
  // Reads two bytes from `command`, least significant first.
  [[nodiscard]] bool Word(std::uint8_t command, std::uint16_t& value) noexcept;
  // Reads a signed value in the same way.
  [[nodiscard]] bool SignedWord(std::uint8_t command, std::int16_t& value) noexcept;

  i2c_master_dev_handle_t device_ = nullptr;
  bool started_ = false;
};

}  // namespace bn::hw
