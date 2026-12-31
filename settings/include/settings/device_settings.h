#pragma once

#include <cstdint>
#include <optional>

#include "core/date_time.h"
#include "core/haptics.h"
#include "core/light.h"
#include "core/trace_stream.h"
#include "core/wall_clock.h"
#include "settings/reader_settings.h"

namespace bn::reader {

// The device choices shared by the library and the book. Preview a drag
// immediately, but remember its value only when the finger lifts. The
// controls also keep choices for hardware this device lacks.
class DeviceSettings {
 public:
  // Both menus report the time the clock accepted, without reading it again.
  class ClockListener {
   public:
    virtual void ClockSet(const core::DateTime& local) noexcept = 0;

   protected:
    ~ClockListener() = default;
  };

  explicit DeviceSettings(core::TraceStream& stream) noexcept : stream_(stream) {}
  void UseWallClock(core::WallClock* clock) noexcept { wallClock_ = clock; }
  core::WallClock* Clock() const noexcept { return wallClock_; }
  void ListenForClockChanges(ClockListener* listener) noexcept { clockListener_ = listener; }
  void ClockSet(const core::DateTime& local) noexcept {
    if (clockListener_ != nullptr) {
      clockListener_->ClockSet(local);
    }
  }
  void UseLight(core::Light* light) noexcept { frontLight_ = light; }
  void UseHaptics(core::Haptics* haptics) noexcept { haptics_ = haptics; }

  void Restore(const ReaderSettings& settings) noexcept;
  void ForgetCard() noexcept;
  void Collect(ReaderSettings& settings) const noexcept;
  bool Chosen() const noexcept { return chosen_; }

  SleepScreen SleepScreenChosen() const noexcept { return sleepScreen_; }
  void ChooseSleepScreen(SleepScreen screen) noexcept;
  bool HasVibration() const noexcept { return haptics_ != nullptr; }
  bool Vibration() const noexcept { return haptics_ != nullptr && haptics_->On(); }
  void ChooseVibration(bool on) noexcept;

  bool HasLight() const noexcept { return frontLight_ != nullptr; }
  bool HasWarmth() const noexcept { return HasLight() && frontLight_->HasWarmth(); }
  std::uint16_t Level() const noexcept { return HasLight() ? frontLight_->Level() : 0; }
  std::uint8_t Warmth() const noexcept { return HasWarmth() ? frontLight_->Warmth() : 0; }
  std::uint8_t LightPosition(std::uint16_t level) const noexcept;
  void ToggleLight() noexcept;
  // The application also reports successful changes from the physical key.
  void LightSwitched(std::uint16_t level) noexcept;
  std::uint16_t PreviewLight(std::uint8_t position) noexcept;
  void PreviewWarmth(std::uint8_t warmth) noexcept;
  void ChooseLight(std::uint8_t position) noexcept;
  void ChooseWarmth(std::uint8_t warmth) noexcept;

 private:
  void SetLightAsKept() noexcept;

  core::TraceStream& stream_;
  core::WallClock* wallClock_ = nullptr;
  ClockListener* clockListener_ = nullptr;
  core::Light* frontLight_ = nullptr;
  core::Haptics* haptics_ = nullptr;
  SleepScreen sleepScreen_ = SleepScreen::kCover;
  std::optional<std::uint8_t> light_;
  std::optional<bool> lightOn_;
  std::optional<std::uint8_t> warmth_;
  std::optional<bool> vibration_;
  bool chosen_ = false;
};

}  // namespace bn::reader
