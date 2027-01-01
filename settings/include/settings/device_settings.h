#pragma once

#include <cstdint>
#include <optional>
#include <utility>

#include "core/date_time.h"
#include "core/haptics.h"
#include "core/light.h"
#include "core/trace_stream.h"
#include "core/wall_clock.h"
#include "settings/reader_settings.h"

namespace bn::reader {

// Controls the front light and the vibration motor, and keeps the reader's
// choices for them and for the sleep screen (docs/settings.md). It keeps the
// choices even for hardware that this device does not have, so that a save does
// not remove them from the card.
//
// Pass the hardware before Restore(). A pointer may be null, and the hardware
// must outlast this object. The Preview functions change the light while a
// finger moves a slider, and the Choose functions keep the final value.
class DeviceSettings {
 public:
  // Receives the new time when the reader sets the clock in any menu.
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

  // Applies the settings of a card.
  void Restore(const ReaderSettings& settings) noexcept;
  // Discards the choices. Does not change the light or the motor.
  void ForgetCard() noexcept;
  // Writes the choices into `settings`.
  void Collect(ReaderSettings& settings) const noexcept;
  // Returns whether the reader made a choice since Restore() or ForgetCard().
  // Switching the light does not count.
  bool Chosen() const noexcept { return chosen_; }

  SleepScreen SleepScreenChosen() const noexcept { return sleepScreen_; }
  void ChooseSleepScreen(SleepScreen screen) noexcept;
  // Sets whether the menus offer Sleep, for a device whose firmware cannot read
  // the power key. A menu calls RequestSleep() when the reader chooses Sleep.
  // TakeSleepRequest() returns whether a menu has done so since the last call.
  void OfferSleep(bool offer) noexcept { offersSleep_ = offer; }
  bool OffersSleep() const noexcept { return offersSleep_; }
  void RequestSleep() noexcept { sleepRequested_ = true; }
  bool SleepRequested() const noexcept { return sleepRequested_; }
  bool TakeSleepRequest() noexcept { return std::exchange(sleepRequested_, false); }
  bool HasVibration() const noexcept { return haptics_ != nullptr; }
  bool Vibration() const noexcept { return haptics_ != nullptr && haptics_->On(); }
  void ChooseVibration(bool on) noexcept;

  bool HasLight() const noexcept { return frontLight_ != nullptr; }
  bool HasWarmth() const noexcept { return HasLight() && frontLight_->HasWarmth(); }
  std::uint16_t Level() const noexcept { return HasLight() ? frontLight_->Level() : 0; }
  std::uint8_t Warmth() const noexcept { return HasWarmth() ? frontLight_->Warmth() : 0; }
  // Returns the slider's position for `level`. Several positions can give the
  // same level, and this prefers the one that the reader chose.
  std::uint8_t LightPosition(std::uint16_t level) const noexcept;
  void ToggleLight() noexcept;
  // Records that the light was switched to `level`. ToggleLight() calls this,
  // and the application calls it after the light's key.
  void LightSwitched(std::uint16_t level) noexcept;
  // Returns the new level.
  std::uint16_t PreviewLight(std::uint8_t position) noexcept;
  void PreviewWarmth(std::uint8_t warmth) noexcept;
  // If the choices include whether the light is on, this also records it as off
  // at position 0, and as on above it.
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
  bool offersSleep_ = false;
  bool sleepRequested_ = false;
};

}  // namespace bn::reader
