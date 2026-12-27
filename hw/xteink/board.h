#pragma once

#include <driver/i2c_master.h>

#include <cstdint>

// Which of the Xteink devices this processor is in.
//
// The X4 and the X3 have the same chip and most of the same wiring, so a
// firmware can be flashed onto the device it was not built for, and it would
// then send its panel's commands to a controller of another kind. The X3
// has three chips on I2C that the X4 lacks, and they identify the device.

namespace bn::hw {

enum class Board : std::uint8_t {
  kX4 = 0,
  kX3 = 1,
};

// "x4" or "x3".
const char* BoardName(Board board) noexcept;

// Detects the board on the first call, and returns the same result on every
// later call. It looks twice, 2 ms apart, for the X3's fuel gauge, clock and
// motion sensor, and each chip must return a plausible value, not just
// answer. The board is an X3 if two or more chips do so both times, and an
// X4 otherwise: a look that cannot decide counts as an X4, which has nothing
// on those wires. On an X4, the pins it probes carry the line that reports
// USB attached and the battery's voltage, every read fails, and detection
// took 22 ms. Call it first from one task, before other tasks can call it.
Board FindBoard() noexcept;

// The bus for the X3's gauge and clock. The first call opens it, after board
// detection has released the pins, so make it at start, from one task.
// Returns null on an X4 or on failure.
i2c_master_bus_handle_t X3Bus() noexcept;

}  // namespace bn::hw
