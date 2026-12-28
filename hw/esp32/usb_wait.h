#pragma once

#include <driver/gpio.h>

#include "core/power.h"

// How a board that sleeps by switching off waits while USB power is present.
//
// A computer cannot reach a chip that is off or asleep, so a port whose
// Sleep() switches the board off keeps the chip awake instead for as long as
// its ExternalPower() reports USB power, and switches off when that goes.
// The X4, the Eegoread A4 and the Metalio E-Ink 4 sleep this way.

namespace bn::hw {

// Waits, awake, until `power.ExternalPower()` returns false, and then
// returns, for the caller to switch the device off. On its battery it returns
// at once. It sets the port's mode to kAwake first, and leaves it so: a light
// sleep during the wait would cut the computer off.
//
// Meanwhile it looks at the Power key every 20 ms: `key` is the key's pin,
// already an input, and `downLevel` the level it reads while the key is down.
// It first waits for the press that asked for sleep to end. The key then held
// for core::kHoldUs restarts the chip, which is how the device wakes on USB
// power.
//
// The calling task leaves the watchdog, because the wait has no bound: call
// it only from a Sleep() that does not return to the loop.
void StayAwakeOnUsbPower(core::Power& power, gpio_num_t key, int downLevel) noexcept;

}  // namespace bn::hw
