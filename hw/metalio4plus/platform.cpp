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

// The E-Ink 4 Plus's panel, and the parts of the board that the firmware
// does not drive yet, which this file reports as absent.
//
// Its panel, an E0470A14-AF of 1216 by 684 pixels, has no controller: the
// processor generates every frame of a refresh itself, as on the T5 and the
// PaperS3, with a TPS65185 making its voltages. metalio4plus/panel.h does
// this, in a firmware built with -DBN_METALIO4PLUS_PANEL=ON, under a
// LevelPanel (hw/level_panel.h). Without that option the panel is an absent
// controller (s3panel/absent_panel.h): the drawing code finds that the panel
// cannot be set up, and the rest runs as on any device whose panel did not
// start. The board keeps the TPS65185 asleep (metalio4plus/board.h).
//
// The board also has no controller with two planes of one bit per pixel,
// which only the X4's and the X3's controller checks use, so that controller
// is absent too.
//
// Its power port is the one in metalio4plus/power.h, its front light the one
// in metalio4plus/light.h, and the switch for its vibration motor
// (SystemHaptics()) is in metalio4plus/input.cpp, beside the input that
// buzzes the motor.

#ifndef BN_METALIO4PLUS_MEASURE_VCOM
#define BN_METALIO4PLUS_MEASURE_VCOM 0
#endif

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

// The power port starts first, so that the report finds the charger set up
// and the USB socket following USB power (metalio4plus/power.cpp). The front
// light starts off (metalio4plus/light.h).
void BringUpBoard() noexcept {
  (void)Metalio4PlusPower().Start();
  (void)StartMetalio4PlusLight();
  SayMetalio4PlusBoard();
#if BN_METALIO4PLUS_MEASURE_VCOM
  MeasureMetalio4PlusVcom();
#endif
}

}  // namespace bn::hw
