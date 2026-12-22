#include "hw/platform.h"

#include "core/power.h"
#include "hw/plane_controller.h"
#include "metalio4/board.h"
#include "metalio4/power.h"

// The parts of the Metalio E-Ink 4, as the rest of the firmware asks for
// them, and the parts that the firmware does not drive, which this file
// reports as absent.
//
// Its panel has a controller that keeps two images, an SSD1677, as the X4's
// panel does, so the panel goes under a PlanePanel
// (hw/panel/system_display.cpp, metalio4/display.cpp).
//
// The firmware does not drive the vibration motor: the main rail powers
// it, and the firmware keeps that rail off (metalio4/board.h).

namespace bn::hw {

PlaneController& SystemPlaneController() noexcept { return Metalio4Panel(); }

core::Power& SystemPower() noexcept { return Metalio4PowerPort(); }

core::Light* SystemLight() noexcept { return nullptr; }

core::Haptics* SystemHaptics() noexcept { return nullptr; }

bool HasButtonRow() noexcept { return false; }

const char* PortName() noexcept { return DeviceFound(); }

void BringUpBoard() noexcept { SayMetalio4Board(); }

}  // namespace bn::hw
