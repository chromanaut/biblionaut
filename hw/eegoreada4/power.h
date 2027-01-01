#pragma once

#include <cstdint>
#include <optional>

#include "core/power.h"
#include "esp32/start_press.h"

namespace bn::hw {

// Returns the power port of the Eegoread A4 and A4 Lite (docs/eegoreada4.md,
// Power). On another board, its Start() fails, and it drives no pin.
core::Power& EegoreadA4PowerPort() noexcept;

// Returns the press of Power that started the device (esp32/start_press.h).
StartPress& EegoreadA4StartPress() noexcept;

// The gauge's values in the startup report. Each is empty if the gauge did not
// return it.
struct EegoreadA4Gauge {
  std::optional<std::uint8_t> version;
  std::optional<std::uint8_t> percent;  // The charge left in the battery.
};
// Reads the values from the gauge. Both are empty before the port has started,
// and on an older unit.
EegoreadA4Gauge EegoreadA4ReadGauge() noexcept;

}  // namespace bn::hw
