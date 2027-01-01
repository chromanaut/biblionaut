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

// The T5's implementation of hw/platform.h. Levels() returns the controller that
// the display uses. -DBN_T5_PANEL=ON selects the real panel, and the scripted
// font check selects one that exists only in memory. In any other build, the
// controller fails to start (s3panel/absent_panel.h).

namespace bn::hw {

namespace {

constexpr core::DisplaySize kPanelSize = {.width = 960, .height = 540};

#ifdef BN_MEMORY_PANEL
// A controller for the scripted font check, which draws without the panel
// (docs/render-check.md, T5 font checks in memory). It keeps the two images in
// memory, as the panel's controller does, and never switches on the panel's
// power.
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
    // The viewer writes its font records to the card only while the panel is
    // busy, so the simulated refresh takes some time.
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
    // Thousandths, from the build's percentage.
    (void)StartT5Light(static_cast<std::uint16_t>(BN_T5_LIGHT * 10));
  }
#if BN_T5_FIRST_LIGHT
  RunT5FirstLight();
#endif
}

}  // namespace bn::hw
