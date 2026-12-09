#pragma once

#include "core/display.h"
#include "hw/plane_controller.h"

// The panels of the two Xteink devices, each with its own driver. One
// firmware runs on both, and SystemPlaneController() returns the driver for
// the device it runs on (hw/xteink/display.cpp, using xteink/board.h).
//
// As its panel starts, each driver also checks that it is running in its own
// device, and leaves the panel alone if not: a controller of the other kind
// assigns the same command numbers different meanings.

namespace bn::hw {

// The X4's panel, on an SSD1677 (hw/x4/display.cpp).
hw::PlaneController& X4Panel() noexcept;

// The X3's panel, on a UC8253 (hw/x3/display.cpp).
hw::PlaneController& X3Panel() noexcept;

}  // namespace bn::hw
