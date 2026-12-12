#include "hw/platform.h"

#include "core/display.h"
#include "core/power.h"
#include "hw/level_controller.h"
#include "hw/level_panel.h"
#include "hw/plane_controller.h"
#include "papers3/board.h"
#include "papers3/panel.h"
#include "papers3/power.h"

// The parts of the PaperS3 that the firmware does not drive yet, which this
// file reports as absent.
//
// Its panel, the T5's ED047TC1, has no controller: the processor generates
// every frame of a refresh itself. papers3/panel.h does this, in a firmware
// built with -DBN_PAPERS3_PANEL=ON, under a LevelPanel (hw/level_panel.h).
// Without that option the panel is an absent controller, so the drawing
// code finds that the panel cannot be set up, and the rest (the card,
// touch, the checks) runs as on any device; the board keeps the panel's
// power pins low (papers3/board.h).
//
// The PaperS3 also has no controller with two planes of one bit per pixel,
// which only the X4's and the X3's controller checks use, so that controller
// is absent too.
//
// Its power port is the one in papers3/power.h.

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
#if BN_PAPERS3_PANEL
  return PaperS3Panel();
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

core::Power& SystemPower() noexcept { return PaperS3Power(); }

const char* PortName() noexcept { return IsPaperS3() ? "papers3" : "not a papers3"; }

void BringUpBoard() noexcept { SayPaperS3Board(); }

}  // namespace bn::hw
