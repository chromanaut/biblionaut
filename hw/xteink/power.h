#pragma once

#include "core/power.h"

// The power ports of the two Xteink devices, one for each. One firmware runs
// on both, and SystemPower() returns the port for the device it runs on
// (hw/xteink/platform.cpp, using xteink/board.h).

namespace bn::hw {

// The X4's port: the battery's voltage, whether USB power is present, the
// ways to spend idle time, and switching off (hw/x4/power.cpp). Never start
// it on an X3, where the pins it reads are the I2C wires.
core::Power& X4Power() noexcept;

// The X3's port, which does none of that yet (hw/x3/power.cpp).
core::Power& X3Power() noexcept;

}  // namespace bn::hw
