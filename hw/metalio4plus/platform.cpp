#include "hw/platform.h"

#include "core/display.h"
#include "core/power.h"
#include "device_config.h"
#include "devices.h"
#include "hw/level_controller.h"
#include "hw/level_panel.h"
#include "hw/plane_controller.h"
#include "metalio4plus/board.h"
#include "metalio4plus/light.h"
#include "metalio4plus/panel.h"
#include "metalio4plus/power.h"
#include "s3panel/absent_panel.h"

// What the E-Ink 4 Plus provides to the rest of the firmware (hw/platform.h).
// Its input and its vibration motor are in metalio4plus/input.cpp.
//
// Without -DBN_METALIO4PLUS_PANEL=ON, the panel is an absent controller
// (s3panel/absent_panel.h), which fails to start, and the board keeps the
// TPS65185 asleep (metalio4plus/board.h). SystemPlaneController() is always
// absent, because this panel has no controller that stores two image planes.
// Only the checks of such controllers use it.

namespace bn::hw {

namespace {

constexpr core::DisplaySize kPanelSize = {.width = 1216, .height = 684};

LevelController& Levels() noexcept {
#if BN_METALIO4PLUS_PANEL
  return Metalio4PlusPanel();
#else
  static AbsentLevels instance(kPanelSize);
  return instance;
#endif
}

}  // namespace

core::Display& SystemDisplay() noexcept {
  static LevelPanel instance(Levels(), SystemClock());
  return instance;
}

// A LevelPanel has no planes to read back.
void CheckPanelPlanes() noexcept {}

PlaneController& SystemPlaneController() noexcept {
  static AbsentPlanes instance(kPanelSize);
  return instance;
}

core::Power& SystemPower() noexcept { return Metalio4PlusPower(); }

core::Light* SystemLight() noexcept { return Metalio4PlusLight(); }

const DeviceConfig& SystemDevice() noexcept {
  return kMetalio4PlusBoard.Found() ? kMetalio4PlusConfig : kUnknownConfig;
}

// Starts the power port first, so that the startup report finds the charger set
// up and the USB socket following USB power (metalio4plus/power.cpp).
void BringUpBoard() noexcept {
  (void)Metalio4PlusPower().Start();
  (void)StartMetalio4PlusLight(/*fitted=*/BN_METALIO4PLUS_LIGHT != 0);
  SayMetalio4PlusBoard();
#if BN_METALIO4PLUS_MEASURE_VCOM
  MeasureMetalio4PlusVcom();
#endif
}

}  // namespace bn::hw
