#include "hw/platform.h"

#include "core/display.h"
#include "core/power.h"
#include "hw/plane_controller.h"
#include "metalio4/board.h"
#include "metalio4/power.h"
#include "s3panel/absent_panel.h"

// The parts of the Metalio E-Ink 4, as the rest of the firmware asks for
// them, and the parts that the firmware does not drive, which this file
// reports as absent.
//
// Its panel has a controller that keeps two images, an SSD1677, as the X4's
// panel does, so the panel goes under a PlanePanel
// (hw/panel/system_display.cpp). The firmware has no driver for this board's
// panel, so an absent controller (s3panel/absent_panel.h) takes its place:
// the drawing code finds that the panel cannot be set up, and the rest (the
// card, the keys, the checks) runs as on any device. Nothing touches the
// panel's pins.
//
// The firmware does not read the touch panel or drive the vibration motor.

namespace bn::hw {

namespace {

constexpr core::DisplaySize kPanelSize = {.width = 800, .height = 480};

}  // namespace

PlaneController& SystemPlaneController() noexcept {
  static AbsentPlanes instance(kPanelSize);
  return instance;
}

core::Power& SystemPower() noexcept { return Metalio4PowerPort(); }

core::Light* SystemLight() noexcept { return nullptr; }

core::Haptics* SystemHaptics() noexcept { return nullptr; }

bool HasButtonRow() noexcept { return false; }

const char* PortName() noexcept { return DeviceFound(); }

void BringUpBoard() noexcept { SayMetalio4Board(); }

}  // namespace bn::hw
