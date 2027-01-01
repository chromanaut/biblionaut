#pragma once

#include "core/power.h"
#include "esp32/start_press.h"

namespace bn::hw {

// Returns the power port of the Metalio E-Ink 4 (docs/metalio4.md, Power). On
// another board, its Start() fails, and it drives no pin.
core::Power& Metalio4PowerPort() noexcept;

// Returns the press of the power key that started the device
// (esp32/start_press.h).
StartPress& Metalio4StartPress() noexcept;

}  // namespace bn::hw
