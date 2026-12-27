#pragma once

#include <cstdint>
#include <optional>

#include "core/power.h"

namespace bn::hw {

// The power port of the Eegoread A4 and A4 Lite (hw/eegoreada4/power.cpp): it
// reads the battery's voltage and charge from the gauge, or the voltage from
// an analog pin on an older unit, and puts the device to sleep by switching it
// off. It returns useful values only after kEegoreadA4Board.Found()
// (eegoreada4/board.h) has detected the board.
core::Power& EegoreadA4PowerPort() noexcept;

// Each register in the startup report can fail to read independently.
struct EegoreadA4Gauge {
  std::optional<std::uint8_t> version;
  std::optional<std::uint8_t> percent;  // How much of the battery's charge is left.
};
EegoreadA4Gauge EegoreadA4ReadGauge() noexcept;

}  // namespace bn::hw
