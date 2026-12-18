#include "hw/platform.h"

#include "core/display.h"
#include "core/power.h"
#include "eegoreada4/board.h"
#include "eegoreada4/power.h"
#include "hw/plane_controller.h"
#include "s3panel/absent_panel.h"

// The parts of the Eegoread A4 and A4 Lite that the firmware does not drive
// yet, which this file reports as absent.
//
// Their panel has a controller that keeps two images, a UC8279C, as the X4's
// and the X3's panels do, so the panel goes under a PlanePanel
// (hw/panel/system_display.cpp). Until the firmware has a driver for it, an
// absent controller (s3panel/absent_panel.h) takes its place, so the drawing
// code finds that the panel cannot be set up, and the rest (the card, the
// keys, the checks) runs as on any device. Nothing touches the panel's pins.
//
// The A4's front light is absent too.

namespace bn::hw {

namespace {

constexpr core::DisplaySize kPanelSize = {.width = 768, .height = 552};

}  // namespace

PlaneController& SystemPlaneController() noexcept {
  static AbsentPlanes instance(kPanelSize);
  return instance;
}

core::Power& SystemPower() noexcept { return EegoreadA4PowerPort(); }

core::Light* SystemLight() noexcept { return nullptr; }

core::Haptics* SystemHaptics() noexcept { return nullptr; }

bool HasButtonRow() noexcept { return false; }

const char* PortName() noexcept { return DeviceFound(); }

void BringUpBoard() noexcept { SayEegoreadA4Board(); }

}  // namespace bn::hw
