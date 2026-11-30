#pragma once

#include "core/power.h"

// The power of the two Xteink devices, each with a port of its own. One
// firmware runs on both: SystemPower() gives the one for the device it
// finds itself in (hw/xteink/platform.cpp, by esp32c3/board.h).

namespace bn::hw {

// The X4's: its battery's voltage, whether USB power is there, the ways of
// spending idle time, and switching off (hw/x4/power.cpp). Never to be
// started on an X3, where the pins it reads are the I2C wires.
core::Power& X4Power() noexcept;

// The X3's, which has none of that yet (hw/x3/power.cpp).
core::Power& X3Power() noexcept;

}  // namespace bn::hw
