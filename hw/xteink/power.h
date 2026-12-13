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

// On an X4 that started from power-off on its battery, which only its Power
// button does: unless the button is still down core::kHoldUs after the
// firmware started, switches the device off again, so that a bump of the
// button, in a bag or as the device is held, does not start it. Reads the
// button at least once, even where the start took longer than that. Does
// nothing after a restart, or with USB power present. Call it on an X4 only,
// before anything else uses its pins (BringUpBoard()).
void X4ConfirmPowerOn() noexcept;

}  // namespace bn::hw
