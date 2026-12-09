#include "hw/platform.h"

#include "core/display.h"
#include "core/power.h"
#include "hw/level_controller.h"
#include "hw/level_panel.h"
#include "hw/plane_controller.h"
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
// option the panel is an absent controller, so the drawing code finds that
// the panel cannot be set up, and the rest (the card, the buttons, the
// checks) runs as on any device.
//
// The T5 also has no controller with two planes of one bit per pixel, which
// only the X4's and the X3's controller checks ask for, so that controller
// is absent too.
//
// Its power port is the one in t5/power.h.

namespace bn::hw {

namespace {

class AbsentPanel final : public PlaneController {
 public:
  core::DisplaySize Size() const noexcept override { return {.width = 960, .height = 540}; }
  PlaneKeeping PlanesKept() const noexcept override { return PlaneKeeping::kCopying; }
  [[nodiscard]] bool Start() noexcept override { return false; }
  [[nodiscard]] bool WriteRows(DisplayPlane /*plane*/, std::uint16_t /*firstRow*/,
                               std::span<const std::uint8_t> /*rows*/) noexcept override {
    return false;
  }
  [[nodiscard]] bool WriteWindow(DisplayPlane /*plane*/, DisplayWindow /*window*/,
                                 std::span<const std::uint8_t> /*bytes*/) noexcept override {
    return false;
  }
  [[nodiscard]] bool ReadRows(DisplayPlane /*plane*/, std::uint16_t /*firstRow*/,
                              std::span<std::uint8_t> /*rows*/) noexcept override {
    return false;
  }
  [[nodiscard]] bool StartRefresh(core::RefreshMode /*mode*/, AfterRefresh /*after*/) noexcept override {
    return false;
  }
  bool Busy() noexcept override { return false; }
  [[nodiscard]] bool PowerOff() noexcept override { return true; }
  [[nodiscard]] bool Sleep() noexcept override { return true; }
  void Stop() noexcept override {}
};

class AbsentLevels final : public LevelController {
 public:
  core::DisplaySize Size() const noexcept override { return {.width = 960, .height = 540}; }
  [[nodiscard]] bool Start() noexcept override { return false; }
  std::span<std::uint8_t> NextImage() noexcept override { return {}; }
  [[nodiscard]] bool StartRefresh(core::RefreshMode /*mode*/) noexcept override { return false; }
  bool Busy() noexcept override { return false; }
  bool LastSent() const noexcept override { return false; }
  [[nodiscard]] bool Sleep() noexcept override { return true; }
};

LevelController& Levels() noexcept {
#if BN_T5_PANEL
  return T5Panel();
#else
  static AbsentLevels instance;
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
  static AbsentPanel instance;
  return instance;
}

core::Power& SystemPower() noexcept { return T5Power(); }

const char* PortName() noexcept { return IsT5() ? "t5" : "not a t5"; }

void BringUpBoard() noexcept {
  SayT5Board();
  if (IsT5()) {
    // The build's percent, converted to thousandths.
    (void)StartT5Light(static_cast<std::uint16_t>(BN_T5_LIGHT * 10));
  }
#if BN_T5_FIRST_LIGHT
  RunT5FirstLight();
#endif
}

}  // namespace bn::hw
