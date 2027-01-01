#pragma once

#include "core/wall_clock.h"

// The X3's clock, on the same I2C bus as its battery gauge (docs/wall-clock.md,
// The X3's clock).

namespace bn::hw {

// Detects which chip the clock is (parts/ds1307.h), and starts it. Logs its
// first 32 registers, the chip's name, and the time that it keeps. It writes
// nothing to the chip. Call it once at startup, from one task, on an X3.
void StartX3Clock() noexcept;

// Returns the clock, or null if StartX3Clock() has not found a chip that the
// driver knows.
core::WallClock* X3WallClock() noexcept;

}  // namespace bn::hw
