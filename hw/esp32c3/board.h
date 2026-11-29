#pragma once

#include <cstdint>

// Which of the Xteink devices this processor is in.
//
// The X4 and the X3 have the same chip and most of the same wiring, so a
// firmware can be flashed onto the one it was not built for, and it would
// then send its panel's commands to a controller of another kind. The X3
// has three chips on I2C that the X4 does not, so they say which it is.

namespace bn::hw {

enum class Board : std::uint8_t {
  kX4 = 0,
  kX3 = 1,
};

// "x4" or "x3".
const char* BoardName(Board board) noexcept;

// Found the first time it is asked, and the same every time after. It
// looks twice, 2 ms apart, for the X3's fuel gauge, clock and motion
// sensor, and each has to give a value that makes sense, not just answer.
// It is an X3 if two or more do both times, and an X4 otherwise: a look
// that cannot tell is taken for an X4, where nothing is on those wires.
// On an X4, where the pins it looks on are the line that says USB is
// attached and the battery's voltage and every read fails, it took 22 ms.
// Call it from one task first, before more can ask.
Board FindBoard() noexcept;

}  // namespace bn::hw
