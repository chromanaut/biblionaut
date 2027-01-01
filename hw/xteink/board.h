#pragma once

#include <driver/i2c_master.h>

#include <cstdint>

// Detects which of the Xteink devices this processor is in. One firmware runs
// on the X4 and on the X3, which have the same chip and most of the same
// wiring, but panels with different kinds of controller (docs/building.md,
// Selecting a device).

namespace bn::hw {

enum class Board : std::uint8_t {
  kX4 = 0,
  kX3 = 1,
};

// Returns "x4" or "x3".
const char* BoardName(Board board) noexcept;

// Detects the board on the first call, and returns the same result on every
// later call. It looks twice, 2 ms apart, for the X3's battery gauge, clock,
// and motion sensor. The board is an X3 if at least two of these chips return
// plausible values both times, and otherwise an X4, which has nothing on I2C.
// Make the first call from one task, before other tasks can call it.
Board FindBoard() noexcept;

// Returns the I2C bus for the X3's gauge and clock, or null on an X4 or after a
// failure. The first call opens the bus. Make it at startup, from one task.
i2c_master_bus_handle_t X3Bus() noexcept;

}  // namespace bn::hw
