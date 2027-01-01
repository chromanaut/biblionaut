#pragma once

#include <driver/gpio.h>

#include "core/power.h"

// The wait of a board that sleeps by switching off, while USB power is present.
// A computer cannot reach a chip that is off or asleep, so Sleep() keeps the
// chip awake until the USB power ends, and then switches the board off. The X4,
// the Eegoread A4, and the Metalio E-Ink 4 use it (docs/power.md).

namespace bn::hw {

// Waits until `power.ExternalPower()` returns false. The caller must then
// switch the device off. This function sets the port's mode to kAwake, because
// a light sleep would disconnect the computer, and does not restore the mode.
//
// It first waits until the Power key is up, so that the press that put the
// device to sleep does not count. During the wait, the reader wakes the device
// by holding the key for core::kHoldUs, which restarts the chip. `key` is the
// key's pin, which must already be an input, and `downLevel` its level while
// the key is down.
//
// It removes the calling task from the watchdog, because the wait has no bound.
// Call it only from a Sleep() that does not return to the loop.
void StayAwakeOnUsbPower(core::Power& power, gpio_num_t key, int downLevel) noexcept;

}  // namespace bn::hw
