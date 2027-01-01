#include "hw/platform.h"

#include "core/display.h"
#include "core/power.h"
#include "device_config.h"
#include "devices.h"
#include "hw/level_controller.h"
#include "hw/level_panel.h"
#include "hw/plane_controller.h"
#include "papers3/board.h"
#include "papers3/panel.h"
#include "papers3/power.h"
#include "s3panel/absent_panel.h"

// The PaperS3's implementation of hw/platform.h. Levels() returns the
// controller that the display uses. -DBN_PAPERS3_PANEL=ON selects the real
// panel. In any other build, the controller fails to start
// (s3panel/absent_panel.h), and the panel's power pins stay low
// (papers3/board.h).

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
