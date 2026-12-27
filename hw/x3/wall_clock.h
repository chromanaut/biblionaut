#pragma once

#include "core/wall_clock.h"

// The X3's clock, on the I2C bus that its battery gauge is on. The firmware
// does not know which chip it is, and finds out at start (parts/ds1307.h).

namespace bn::hw {

// Starts the clock, and logs its first 32 registers, which chip it is, and
// the time it keeps. It writes nothing to the chip. Call once at start, from
// one task, on an X3.
void StartX3Clock() noexcept;

// The clock; null until StartX3Clock() has found a chip that the driver
// knows.
core::WallClock* X3WallClock() noexcept;

}  // namespace bn::hw
