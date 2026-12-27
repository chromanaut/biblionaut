#pragma once

#include <driver/i2c_master.h>

// The clock of every board that has a PCF8563 or a BM8563 (parts/pcf8563.h):
// all but the X4, which has no clock, and the X3 (x3/wall_clock.h). The
// board's hw::SystemWallClock() is here too.

namespace bn::hw {

// Logs the registers of the clock on `bus` as it finds them, starts the
// clock, and logs the time it keeps: two lines of the board's startup report,
// which begin with `board`. Call once at start, from one task.
// SystemWallClock() returns null until then.
void StartBoardClock(const char* board, i2c_master_bus_handle_t bus) noexcept;

}  // namespace bn::hw
