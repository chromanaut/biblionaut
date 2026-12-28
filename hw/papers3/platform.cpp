#include "hw/platform.h"

#include "core/display.h"
#include "core/power.h"
#include "device_config.h"
#include "devices.h"
#include "hw/level_controller.h"
#include "hw/level_panel.h"
#include "hw/plane_controller.h"
#include "hw/refresh_trials.h"
#include "papers3/board.h"
#include "papers3/panel.h"
#include "papers3/power.h"
#include "s3panel/absent_panel.h"

// The parts of the PaperS3 that the firmware does not drive yet, which this
// file reports as absent.
//
// Its panel, the T5's ED047TC1, has no controller: the processor generates
// every frame of a refresh itself. papers3/panel.h does this, in a firmware
// built with -DBN_PAPERS3_PANEL=ON, under a LevelPanel (hw/level_panel.h).
// Without that option the panel is an absent controller
// (s3panel/absent_panel.h), so the drawing code finds that the panel cannot
// be set up, and the rest (the card, touch, the checks) runs as on any
// device. The board keeps the panel's power pins low (papers3/board.h).
//
// The PaperS3 also has no controller with two planes of one bit per pixel,
// which only the X4's and the X3's controller checks use, so that controller
// is absent too.
//
// Its power port is the one in papers3/power.h.

namespace bn::hw {

namespace {

constexpr core::DisplaySize kPanelSize = {.width = 960, .height = 540};

LevelController& Levels() noexcept {
#if BN_PAPERS3_PANEL
  return PaperS3Panel();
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
bool FirstFrameSent() noexcept { return PaperS3Panel().FirstFrameSent(); }
#endif

// A LevelPanel has no planes to read back.
void CheckPanelPlanes() noexcept {}

PlaneController& SystemPlaneController() noexcept {
  static AbsentPlanes instance(kPanelSize);
  return instance;
}

core::Power& SystemPower() noexcept { return PaperS3Power(); }

core::Light* SystemLight() noexcept { return nullptr; }

core::Haptics* SystemHaptics() noexcept { return nullptr; }

const DeviceConfig& SystemDevice() noexcept { return kPaperS3Board.Found() ? kPaperS3Config : kUnknownConfig; }

void BringUpBoard() noexcept { SayPaperS3Board(); }

}  // namespace bn::hw
