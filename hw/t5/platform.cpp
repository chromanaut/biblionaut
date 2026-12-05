#include "hw/platform.h"

#include "core/power.h"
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

// What of the T5 is not yet driven, given as absent.
//
// Its panel has no controller: the processor makes every frame of a
// refresh itself, which t5/panel_controller.h does, in a firmware built
// with -DBN_T5_PANEL=ON. Without it the panel is a controller that is not
// there, so that whatever draws finds the panel cannot be set up, and the
// rest (the card, the buttons, the checks) runs as on any device.
//
// Its power is t5/power.h's.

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
};

}  // namespace

PlaneController& SystemPlaneController() noexcept {
#if BN_T5_PANEL
  return T5Panel();
#else
  static AbsentPanel instance;
  return instance;
#endif
}

core::Power& SystemPower() noexcept { return T5Power(); }

const char* PortName() noexcept { return IsT5() ? "t5" : "not a t5"; }

void BringUpBoard() noexcept {
  SayT5Board();
  if (IsT5()) {
    // The build's percent, in thousandths.
    (void)StartT5Light(static_cast<std::uint16_t>(BN_T5_LIGHT * 10));
  }
#if BN_T5_FIRST_LIGHT
  RunT5FirstLight();
#endif
}

}  // namespace bn::hw
