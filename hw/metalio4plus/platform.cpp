#include "hw/platform.h"

#include "core/display.h"
#include "core/power.h"
#include "hw/level_controller.h"
#include "hw/level_panel.h"
#include "hw/plane_controller.h"
#include "metalio4plus/board.h"
#include "metalio4plus/panel.h"
#include "metalio4plus/power.h"

// The E-Ink 4 Plus's panel, and the parts of the board that the firmware
// does not drive yet, which this file reports as absent.
//
// Its panel, an E0470A14-AF of 1216 by 684 pixels, has no controller: the
// processor generates every frame of a refresh itself, as on the T5 and the
// PaperS3, with a TPS65185 making its voltages. metalio4plus/panel.h does
// this, in a firmware built with -DBN_METALIO4PLUS_PANEL=ON, under a
// LevelPanel (hw/level_panel.h). Without that option the panel is an absent
// controller: the drawing code finds that the panel cannot be set up, and
// the rest runs as on any device whose panel did not start. The board keeps
// the TPS65185 asleep (metalio4plus/board.h).
//
// The board also has no controller with two planes of one bit per pixel,
// which only the X4's and the X3's controller checks use, so that controller
// is absent too.
//
// Its power port is the one in metalio4plus/power.h.

namespace bn::hw {

namespace {

constexpr core::DisplaySize kPanelSize = {.width = 1216, .height = 684};

class AbsentPanel final : public PlaneController {
 public:
  core::DisplaySize Size() const noexcept override { return kPanelSize; }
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
  core::DisplaySize Size() const noexcept override { return kPanelSize; }
  [[nodiscard]] bool Start() noexcept override { return false; }
  std::span<std::uint8_t> NextImage() noexcept override { return {}; }
  [[nodiscard]] bool StartRefresh(core::RefreshMode /*mode*/) noexcept override { return false; }
  bool Busy() noexcept override { return false; }
  bool LastSent() const noexcept override { return false; }
  [[nodiscard]] bool Sleep() noexcept override { return true; }
};

LevelController& Levels() noexcept {
#if BN_METALIO4PLUS_PANEL
  return Metalio4PlusPanel();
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

core::Power& SystemPower() noexcept { return Metalio4PlusPower(); }

const char* PortName() noexcept { return IsMetalio4Plus() ? "metalio4plus" : "not a metalio4plus"; }

// The power port starts first, so that the report finds the charger set up
// and the USB socket following USB power (metalio4plus/power.cpp).
void BringUpBoard() noexcept {
  (void)Metalio4PlusPower().Start();
  SayMetalio4PlusBoard();
}

}  // namespace bn::hw
