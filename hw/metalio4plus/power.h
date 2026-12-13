#pragma once

#include <cstdint>

#include "core/power.h"

namespace bn::hw {

// The E-Ink 4 Plus's power port (hw/metalio4plus/power.cpp): the battery as
// its BQ27220 gauge measures it, and whether USB power is present as its
// charger reports. It returns useful values only after IsMetalio4Plus()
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

// The charger's input, from its status: "none", "USB (SDP)", "USB (CDP)",
// "USB (DCP)", "an unknown adapter", "a nonstandard adapter", "OTG", or "an
// adapter".
const char* ChargerInputName(std::uint8_t status) noexcept;

// Whether the charger is charging, from its status: "not charging",
// "charging at constant current", "charging at constant voltage" or
// "topping off".
const char* ChargerStateName(std::uint8_t status) noexcept;

}  // namespace bn::hw
