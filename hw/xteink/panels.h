#pragma once

#include "hw/plane_controller.h"

// The panels of the two Xteink devices. One firmware runs on both, and
// SystemPlaneController() returns the driver for the device
// (xteink/display.cpp).
//
// The Start() of each driver also fails on the other device, without sending
// anything to the panel, because the two kinds of controller assign different
// meanings to the same command numbers.

namespace bn::hw {

// Returns the X4's panel, on an SSD1677 (x4/display.cpp).
hw::PlaneController& X4Panel() noexcept;

// Returns the X3's panel, on a UC8253 (x3/display.cpp).
hw::PlaneController& X3Panel() noexcept;

}  // namespace bn::hw
