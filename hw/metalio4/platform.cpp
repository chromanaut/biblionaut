#include "hw/platform.h"

#include "core/power.h"
#include "device_config.h"
#include "devices.h"
#include "esp32/start_press.h"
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
// The vibration motor's switch for the application (SystemHaptics()) is in
// metalio4/input.cpp, beside the input that buzzes the motor.

namespace bn::hw {

PlaneController& SystemPlaneController() noexcept { return Metalio4Panel(); }

core::Power& SystemPower() noexcept { return Metalio4PowerPort(); }

core::Light* SystemLight() noexcept { return nullptr; }

const DeviceConfig& SystemDevice() noexcept { return kMetalio4Board.Found() ? kMetalio4Config : kUnknownConfig; }

void BringUpBoard() noexcept {
  Metalio4StartPress().Watch();
  SayMetalio4Board();
}

}  // namespace bn::hw
