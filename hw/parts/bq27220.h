#pragma once

#include <driver/i2c_master.h>

#include <cstdint>

// TI's BQ27220 battery gauge, on I2C at 0x55, which the T5, the X3 and the
// Metalio E-Ink 4 Plus have. The firmware reads it on the T5 and the Metalio
// E-Ink 4 Plus; the X3's power port does not read its gauge yet.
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
  // Tries twice at most. The caller may try again after a failure.
  [[nodiscard]] bool Start(i2c_master_bus_handle_t bus) noexcept;

  // Each returns false, and leaves the value unchanged, if the gauge has not
  // been started or did not answer.
  [[nodiscard]] bool Millivolts(std::uint16_t& millivolts) noexcept;
  [[nodiscard]] bool Milliamps(std::int16_t& milliamps) noexcept;
  [[nodiscard]] bool RemainingMah(std::uint16_t& mah) noexcept;
  // The charge that the gauge counts a full battery as holding.
  [[nodiscard]] bool FullMah(std::uint16_t& mah) noexcept;
  // RemainingMah() as a percentage of FullMah(), rounded up.
  [[nodiscard]] bool Percent(std::uint16_t& percent) noexcept;
  // The charge that the gauge has counted out of the battery: it rises
  // while the battery discharges and falls while it charges, and the gauge
  // clears it when it counts the battery as full (RawCoulombCount()). TI
  // calls it unsigned, but on a T5 that the gauge never counted as full it
  // ran below zero (a reading of 63,812), so this reads it as signed
  // (core::BatteryCurrent::countedOutMah).
  [[nodiscard]] bool CountedOutMah(std::int16_t& mah) noexcept;
  // Tenths of a degree Celsius, as its sensor measures them.
  [[nodiscard]] bool TenthsCelsius(std::int32_t& tenths) noexcept;

 private:
  // Reads two bytes from `command`, least significant first.
  [[nodiscard]] bool Word(std::uint8_t command, std::uint16_t& value) noexcept;

  i2c_master_dev_handle_t device_ = nullptr;
};

}  // namespace bn::hw
