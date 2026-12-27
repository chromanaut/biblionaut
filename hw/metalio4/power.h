#pragma once

#include "core/power.h"

namespace bn::hw {

// The power port of the Metalio E-Ink 4 (hw/metalio4/power.cpp): it reads the
// battery from the gauge, and puts the device to sleep by switching it off.
// It returns useful values only after kMetalio4Board.Found() (metalio4/board.h) has
// detected the board.
core::Power& Metalio4PowerPort() noexcept;

}  // namespace bn::hw
