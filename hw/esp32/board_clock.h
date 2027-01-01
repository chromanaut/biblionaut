#pragma once

#include <driver/i2c_master.h>

// Starts the clock of the boards that have a PCF8563 or a BM8563
// (parts/pcf8563.h), and defines hw::SystemWallClock() for them. These are all
// the boards except the X4, which has no clock, and the X3 (x3/wall_clock.h).
// docs/wall-clock.md describes the clocks.

namespace bn::hw {

// Logs the registers of the clock on `bus`, starts the clock, and logs its
// time. Each line of the startup report begins with `board`. Call it once at
// start, from one task. SystemWallClock() returns null until then.
void StartBoardClock(const char* board, i2c_master_bus_handle_t bus) noexcept;

}  // namespace bn::hw
