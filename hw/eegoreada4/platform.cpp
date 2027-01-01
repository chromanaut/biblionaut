#include "hw/platform.h"

#include "core/power.h"
#include "device_config.h"
#include "devices.h"
#include "eegoreada4/board.h"
#include "eegoreada4/display.h"
#include "eegoreada4/light.h"
#include "eegoreada4/power.h"
#include "esp32/start_press.h"
#include "hw/plane_controller.h"

// The functions of hw/platform.h for the Eegoread A4 and A4 Lite. The panel's
// controller keeps two images, so hw/panel/system_display.cpp drives it through
// a PlanePanel, as on the X4 and the X3. Only the A4 has the light.

namespace bn::hw {

PlaneController& SystemPlaneController() noexcept { return EegoreadA4Panel(); }

core::Power& SystemPower() noexcept { return EegoreadA4PowerPort(); }

core::Light* SystemLight() noexcept { return EegoreadLight(); }

core::Haptics* SystemHaptics() noexcept { return nullptr; }

const DeviceConfig& SystemDevice() noexcept {
  if (!kEegoreadA4Board.Found()) {
    return kUnknownConfig;
  }
  return EegoreadLight() != nullptr ? kA4Config : kA4LiteConfig;
}

void BringUpBoard() noexcept {
  EegoreadA4StartPress().Watch();
  StartEegoreadLight();
  SayEegoreadA4Board();
}

}  // namespace bn::hw
