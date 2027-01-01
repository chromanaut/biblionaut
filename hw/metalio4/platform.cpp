#include "hw/platform.h"

#include "core/power.h"
#include "device_config.h"
#include "devices.h"
#include "esp32/start_press.h"
#include "hw/plane_controller.h"
#include "metalio4/board.h"
#include "metalio4/power.h"

// The functions of hw/platform.h for the Metalio E-Ink 4, except
// SystemHaptics(), which is in metalio4/input.cpp with the code that drives the
// motor. The panel's controller keeps two images, so
// hw/panel/system_display.cpp drives it through a PlanePanel, as on the X4.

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
