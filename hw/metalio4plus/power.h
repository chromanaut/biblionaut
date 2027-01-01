#pragma once

#include <array>
#include <cstdint>

#include "core/power.h"
#include "metalio4plus/board.h"

namespace bn::hw {

// Returns the E-Ink 4 Plus's power port (docs/metalio4plus.md, Power). The port
// reads the battery from its BQ27220 gauge and USB power from its charger, and
// puts the device to sleep. It works only once kMetalio4PlusBoard.Found()
// (metalio4plus/board.h) has detected the board.
core::Power& Metalio4PlusPower() noexcept;

// The part register (0x38) and the status register (0x1E) of the charger, a
// CX25601N. `ok` is false if it did not answer.
struct ChargerReport {
  bool ok = false;
  bool setUp = false;  // Whether the port set up the charger without a failure.
  std::uint8_t part = 0;
  std::uint8_t status = 0;
};
ChargerReport Metalio4PlusCharger() noexcept;

// The last sleep of the device, which the power port records in memory that a
// restart keeps until the next sleep.
struct SleepReport {
  bool slept = false;  // False if there is no record, as after the board lost all power.
  // Whether the port found USB power while it waited awake, or when the chip
  // woke. It does not notice a cable that someone plugs in and removes within
  // one light sleep.
  bool onUsb = false;
  std::uint32_t startsAgo = 0;  // 0 at the start with which the device woke.
  std::uint32_t ms = 0;         // How long the device slept.
  // Whether the gauge answered both before and after the sleep.
  bool chargeKnown = false;
  std::uint16_t mahBefore = 0;  // The battery's remaining charge, as the gauge counts it.
  std::uint16_t mahAfter = 0;
  std::uint32_t wakes = 0;  // How many times the chip woke from a light sleep.
  // The light sleeps that the port tried, and how many of them failed. Then the
  // result of the last (LightSleepTry::error, metalio4plus/board.h), and what
  // woke the chip from it, with a bit for each esp_sleep_wakeup_cause_t.
  std::uint32_t tries = 0;
  std::uint32_t failed = 0;
  std::int32_t lastError = -1;
  std::uint32_t lastCauses = 0;
  // The number of wakes at which each input of the expander had changed, in the
  // order of LightSleepTry::changed, and the number at which none had.
  std::array<std::uint16_t, 16> changes{};
  std::uint32_t unchanged = 0;
  // Whether the port parked the board, and what the park did.
  bool parked = false;
  ParkedBoard park;
};
// Returns the record. Call it once at each start, because each call counts a
// start (`startsAgo`).
SleepReport Metalio4PlusLastSleep() noexcept;

// Names the charger's input, from its status register, such as "none" or
// "USB (SDP)".
const char* ChargerInputName(std::uint8_t status) noexcept;

// Describes the charge, from the charger's status register, such as "not
// charging" or "charging at constant current".
const char* ChargerStateName(std::uint8_t status) noexcept;

}  // namespace bn::hw
