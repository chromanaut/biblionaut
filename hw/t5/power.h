#pragma once

#include "core/power.h"

namespace bn::hw {

// Returns the T5's power port (docs/t5.md, Power). It reads the battery from
// the gauge and USB power from the charger, and it switches the device off
// through the charger's ship mode. On another board, the port reports no
// battery, and SwitchOff() does nothing.
core::Power& T5Power() noexcept;

}  // namespace bn::hw
