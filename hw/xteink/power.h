#pragma once

#include <cstdint>

#include "core/power.h"

// The power ports of the two Xteink devices, one for each. One firmware runs
// on both, and SystemPower() returns the port for the device it runs on
// (hw/xteink/platform.cpp, using xteink/board.h).

namespace bn::hw {

// The X4's port: the battery's voltage, whether USB power is present, the
// ways to spend idle time, and switching off (hw/x4/power.cpp). Never start
// it on an X3, where the pins it reads are the I2C wires.
core::Power& X4Power() noexcept;

// The X3's port reads its battery gauge only (hw/x3/power.cpp).
core::Power& X3Power() noexcept;

// Releases the pin that keeps an X4's battery connected. Switching off pulls
// that pin low and holds it there, and the hold outlasts the restart that
// follows if USB power keeps the chip running. The device would then lose its
// power as soon as the USB cable was unplugged. Released, the pin is as it is
// at any other start. Does nothing where no hold is left. Call it on an X4
// only, at every start (BringUpBoard()).
void X4ReleaseHoldPin() noexcept;

// An X4 that starts from power-off on its battery, which only its Power button
// does, switches off again unless the button stays down until the chip has run
// for core::kHoldUs, so that a bump of the button, in a bag or as the device is
// held, does not start it (hw/power_on_hold.h). The three functions below share
// that work, and the firmware prepares its first page meanwhile. After a
// restart, or with USB power present at the start, they do nothing.

// Begins to watch the press. Call it on an X4 only, before anything else uses
// its pins (BringUpBoard()).
void X4WatchPowerOn() noexcept;

// Notes whether the Power button is down in a reading taken at `nowUs`, the
// time on ESP-IDF's timer. The task that reads the buttons calls it for each
// reading that the one before it agrees with. Does nothing on an X3.
void X4SeePowerButton(bool down, std::uint64_t nowUs) noexcept;

// Waits until the press has lasted long enough, and then returns. If the button
// came up before that, it switches the device off and does not return. Once the
// press has lasted long enough, later calls return at once. The panel's driver
// calls it before each refresh, in the application's task, so nothing appears
// on the panel after a bump, and no write to the card is under way when the
// power goes. Call it on an X4 only.
void X4ConfirmPowerOn() noexcept;

}  // namespace bn::hw
