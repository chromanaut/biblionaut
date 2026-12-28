#include "hw/platform.h"

#include "core/display.h"
#include "core/power.h"
#include "device_config.h"
#include "devices.h"
#include "hw/level_controller.h"
#include "hw/level_panel.h"
#include "hw/plane_controller.h"
#include "hw/refresh_trials.h"
#include "s3panel/absent_panel.h"
#include "t5/board.h"
#include "t5/first_light.h"
#include "t5/light.h"
#include "t5/panel_controller.h"
#include "t5/power.h"

#ifndef BN_T5_PANEL
#define BN_T5_PANEL 0
#endif
#ifndef BN_T5_LIGHT
#define BN_T5_LIGHT 0
#endif

// The parts of the T5 that the firmware does not drive yet, which this file
// reports as absent.
//
// Its panel has no controller: the processor generates every frame of a
// refresh itself. t5/panel_controller.h does this, in a firmware built with
// -DBN_T5_PANEL=ON, under a LevelPanel (hw/level_panel.h). Without that
// option the panel is an absent controller (s3panel/absent_panel.h), so the
// drawing code finds that the panel cannot be set up, and the rest (the
// card, the buttons, the checks) runs as on any device.
//
// The T5 also has no controller with two planes of one bit per pixel, which
// only the X4's and the X3's controller checks use, so that controller
// is absent too.
//
// Its power port is the one in t5/power.h.

namespace bn::hw {

namespace {

constexpr core::DisplaySize kPanelSize = {.width = 960, .height = 540};

LevelController& Levels() noexcept {
#if BN_T5_PANEL
  return T5Panel();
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

#ifdef BN_FRAME_TRIAL
bool FirstFrameSent() noexcept { return T5Panel().FirstFrameSent(); }
#endif

// A LevelPanel has no planes to read back.
void CheckPanelPlanes() noexcept {}

PlaneController& SystemPlaneController() noexcept {
  static AbsentPlanes instance(kPanelSize);
  return instance;
}

core::Power& SystemPower() noexcept { return T5Power(); }

core::Light* SystemLight() noexcept { return T5Light(); }

core::Haptics* SystemHaptics() noexcept { return nullptr; }

const DeviceConfig& SystemDevice() noexcept { return kT5Board.Found() ? kT5Config : kUnknownConfig; }

void BringUpBoard() noexcept {
  SayT5Board();
  if (kT5Board.Found()) {
    // The build's percent, converted to thousandths.
    (void)StartT5Light(static_cast<std::uint16_t>(BN_T5_LIGHT * 10));
  }
#if BN_T5_FIRST_LIGHT
  RunT5FirstLight();
#endif
}

}  // namespace bn::hw
