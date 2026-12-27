#pragma once

#include <array>
#include <cstdint>

#include "core/power.h"
#include "metalio4plus/board.h"

namespace bn::hw {

// The E-Ink 4 Plus's power port (hw/metalio4plus/power.cpp): the battery as
// its BQ27220 gauge measures it, and whether USB power is present as its
// charger reports. It returns useful values only after kMetalio4PlusBoard.Found()
// (metalio4plus/board.h) has detected the board.
core::Power& Metalio4PlusPower() noexcept;

// What the charger, a CX25601N, reports: its part register (0x38) and its
// status register (0x1E). `ok` is false if it did not answer.
struct ChargerReport {
  bool ok = false;
  bool setUp = false;  // The port applied the maker's setup without a failure.
  std::uint8_t part = 0;
  std::uint8_t status = 0;
};
ChargerReport Metalio4PlusCharger() noexcept;

// What the device's last sleep cost, which the power port records in memory
// that a restart keeps until the next sleep: how long it slept, its
// battery's remaining charge before and after as the gauge counts it, and
// how many times the chip woke in between. `slept` is false where there is
// no record, as after the battery or USB power was cut. Each call counts a
// start, so that a start after the one the device woke in reports how many
// starts ago the sleep ended (`startsAgo`, 0 for the start it woke in): call
// it once a start.
struct SleepReport {
  bool slept = false;
  // USB power was present for part of the sleep: the port saw it while it
  // waited awake, or found it as the chip woke. A cable plugged in and
  // pulled out again within one light sleep goes unseen.
  bool onUsb = false;
  std::uint32_t startsAgo = 0;
  std::uint32_t ms = 0;
  // Both readings succeeded, so the difference can measure the sleep.
  bool chargeKnown = false;
  std::uint16_t mahBefore = 0;
  std::uint16_t mahAfter = 0;
  std::uint32_t wakes = 0;
  // The light sleeps tried, how many of them did not sleep, what the last
  // returned (an esp_err_t, or -1 where it was not called), and what woke it
  // (esp_sleep_get_wakeup_causes(): a bit for each esp_sleep_wakeup_cause_t).
  std::uint32_t tries = 0;
  std::uint32_t failed = 0;
  std::int32_t lastError = -1;
  std::uint32_t lastCauses = 0;
  // For each of the expander's inputs (as LightSleepTry::changed numbers
  // them, metalio4plus/board.h), how many wakes found it changed; and how
  // many wakes found none changed.
  std::array<std::uint16_t, 16> changes{};
  std::uint32_t unchanged = 0;
  // Whether the port parked the board, as it does before its first light
  // sleep, and what the park did.
  bool parked = false;
  ParkedBoard park;
};
SleepReport Metalio4PlusLastSleep() noexcept;

// The charger's input, from its status: "none", "USB (SDP)", "USB (CDP)",
// "USB (DCP)", "an unknown adapter", "a nonstandard adapter", "OTG", or "an
// adapter".
const char* ChargerInputName(std::uint8_t status) noexcept;

// Whether the charger is charging, from its status: "not charging",
// "charging at constant current", "charging at constant voltage" or
// "topping off".
const char* ChargerStateName(std::uint8_t status) noexcept;

}  // namespace bn::hw
