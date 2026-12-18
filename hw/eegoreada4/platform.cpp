#include "hw/platform.h"

#include "core/power.h"
#include "eegoreada4/board.h"
#include "eegoreada4/display.h"
#include "eegoreada4/power.h"
#include "hw/plane_controller.h"

// The parts of the Eegoread A4 and A4 Lite, as the rest of the firmware asks
// for them. Their panel has a controller that keeps two images, as the X4's and
// the X3's panels do, so it goes under a PlanePanel
// (hw/panel/system_display.cpp). The firmware does not drive the A4's front
// light yet, and reports none.

namespace bn::hw {

PlaneController& SystemPlaneController() noexcept { return EegoreadA4Panel(); }

core::Power& SystemPower() noexcept { return EegoreadA4PowerPort(); }

core::Light* SystemLight() noexcept { return nullptr; }

core::Haptics* SystemHaptics() noexcept { return nullptr; }

bool HasButtonRow() noexcept { return false; }

const char* PortName() noexcept { return DeviceFound(); }

void BringUpBoard() noexcept { SayEegoreadA4Board(); }

}  // namespace bn::hw
