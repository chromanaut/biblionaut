#pragma once

#include "core/light.h"

namespace bn::hw {

// Checks whether the board has a front light, as the A4 does, and leaves the
// LEDs off (docs/eegoreada4.md, The front light). Call it once at startup,
// before any other task uses the light.
void StartEegoreadLight() noexcept;
// Returns the front light, or null on a board without one.
core::Light* EegoreadLight() noexcept;

// Switches the light off until the next restart, for sleep and for switching
// off. Any task may call it.
void ParkEegoreadLight() noexcept;

}  // namespace bn::hw
