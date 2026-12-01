#pragma once

#include "core/display.h"
#include "hw/plane_controller.h"

// The panels of the two Xteink devices, each driven by its own driver. One
// firmware runs on both: SystemPlaneController() gives the one for the device it
// finds itself in (hw/xteink/display.cpp, by esp32c3/board.h).
//
// Each driver also checks for itself, as its panel starts, that it is in
// its own device, and leaves the panel alone if not: a controller of the
// other kind takes the same command numbers to mean other things.

namespace bn::hw {

// The X4's panel, on an SSD1677 (hw/x4/display.cpp).
hw::PlaneController& X4Panel() noexcept;

// The X3's panel, on a UC8253 (hw/x3/display.cpp).
hw::PlaneController& X3Panel() noexcept;

}  // namespace bn::hw
