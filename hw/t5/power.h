#pragma once

#include "core/power.h"

namespace bn::hw {

// The T5's power (hw/t5/power.cpp): the battery's voltage and current from
// its gauge, whether USB power is there from its charger, and switching off
// by the charger's ship mode. It has something to offer only once IsT5()
// (t5/board.h) has found a T5.
core::Power& T5Power() noexcept;

}  // namespace bn::hw
