#include "hw/platform.h"

#ifdef BN_MEMORY_PANEL
#include <algorithm>
#include <cstdint>
#include <memory>
#include <new>
#include <span>

#include "hw/level_frames.h"
#endif

#include "core/display.h"
#include "core/power.h"
#include "device_config.h"
#include "devices.h"
#include "hw/level_controller.h"
#include "hw/level_panel.h"
#include "hw/plane_controller.h"
#include "s3panel/absent_panel.h"
#include "t5/board.h"
#include "t5/first_light.h"
#include "t5/light.h"
#include "t5/panel_controller.h"
#include "t5/power.h"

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

#ifdef BN_MEMORY_PANEL
// The font workload still passes every strip through LevelPanel at the
// T5's reading orientation. Reserve both frame buffers but never touch
// the panel power supply or start a scan.
class MemoryLevels final : public LevelController {
 public:
  core::DisplaySize Size() const noexcept override { return kPanelSize; }
  core::PanelTurn ReadingTurn() const noexcept override { return core::PanelTurn::kClockwise; }
  bool Start() noexcept override {
    if (!frames_) {
      frames_.reset(new (std::nothrow) std::uint8_t[2 * kFrame]);
    }
    if (frames_) {
      std::fill_n(frames_.get(), 2 * kFrame, 0xFF);
    }
    return frames_ != nullptr;
  }
  std::span<std::uint8_t> NextImage() noexcept override {
    return frames_ ? std::span(frames_.get(), kFrame) : std::span<std::uint8_t>{};
  }
  bool StartRefresh(core::RefreshMode) noexcept override {
    if (!frames_) {
      return false;
    }
    std::copy_n(frames_.get(), kFrame, frames_.get() + kFrame);
    // The reader saves SD records only while the controller is busy.
    // Allow work on later turns without sleeping or starting a scan.
    until_ = SystemClock().NowUs() + 250'000;
    return true;
  }
  bool Busy() noexcept override { return SystemClock().NowUs() < until_; }
  bool LastSent() const noexcept override { return frames_ != nullptr; }
  bool Sleep() noexcept override {
    frames_.reset();
    return true;
  }

 private:
  std::uint64_t until_ = 0;
  static constexpr std::size_t kFrame = LevelRowBytes(kPanelSize.width) * kPanelSize.height;
  std::unique_ptr<std::uint8_t[]> frames_;
};
#endif

LevelController& Levels() noexcept {
#if BN_T5_PANEL
  return T5Panel();
#elif defined(BN_MEMORY_PANEL)
  static MemoryLevels instance;
  return instance;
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
