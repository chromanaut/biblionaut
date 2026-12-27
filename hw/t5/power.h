#pragma once

#include "core/power.h"

namespace bn::hw {

// The T5's power port (hw/t5/power.cpp): it reads the battery's voltage and
// current from the gauge and whether USB power is present from the charger,
// and it switches off through the charger's ship mode. It returns useful
// values only after kT5Board.Found() (t5/board.h) has detected a T5.
core::Power& T5Power() noexcept;

}  // namespace bn::hw
