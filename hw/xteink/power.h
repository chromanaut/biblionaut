#pragma once

#include "core/power.h"
#include "esp32/start_press.h"

// The power ports of the two Xteink devices. One firmware runs on both, and
// SystemPower() returns the port for the device (xteink/platform.cpp).

namespace bn::hw {

// Returns the X4's port (x4/power.cpp). Never start it on an X3, where the pins
// that it reads are the I2C bus.
core::Power& X4Power() noexcept;

// Returns the X3's port, which only reads the battery gauge (x3/power.cpp).
core::Power& X3Power() noexcept;

// Releases any hold on the pin that keeps an X4's battery connected. Call it at
// every start, and only on an X4. Switching off holds the pin low, and the hold
// outlasts a restart on USB power. Without this call, the device would then
// lose its power as soon as someone unplugs the cable.
void X4ReleaseHoldPin() noexcept;

// Returns the press of Power that started an X4 (esp32/start_press.h). On an
// X3, its functions do nothing, because nothing calls Watch().
StartPress& X4StartPress() noexcept;

// Begins to watch the press of Power that started an X4. Does nothing if USB
// power is present, because USB power can start the device without a press. Call
// it only on an X4, before other code uses the pins of Power and USB power.
void X4WatchPowerOn() noexcept;

}  // namespace bn::hw
