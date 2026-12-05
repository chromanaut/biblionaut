#pragma once

#include <cstdint>

#include "core/power.h"

// The desktop's stand-in for a device that sleeps and has a battery.

namespace bn::hw {

// The desktop cannot be put to sleep, so this notes that the device is
// asleep, and whoever runs the application's loop does the rest: the
// desktop application ends the run, and begins a new one, as after a deep
// sleep, when Power is pressed (app/desktop/main.cpp).
//
// Nor has the desktop a battery, or anything to save by idling one way or
// another: this stands in for one, so that what asks about power can be run
// and tested here. The battery reads 4,000 mV, or what the environment
// variable BN_BATTERY_MV says, and the device is on outside power unless
// BN_ON_BATTERY is set. It has no gauge unless BN_BATTERY_MA says what
// current the gauge measures, in milliamps, negative for a battery drawn
// on; the gauge then counts 1,000 mAh left. All are read at Start().
class SimPower final : public core::Power {
 public:
  [[nodiscard]] bool Start() noexcept override;
  // Every mode is the same here.
  [[nodiscard]] bool SetMode(core::PowerMode /*mode*/) noexcept override { return true; }
  [[nodiscard]] core::BatteryReading Battery() noexcept override;
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return current_; }
  [[nodiscard]] bool ExternalPower() noexcept override { return !onBattery_; }
  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return {}; }

  bool CanSleep() noexcept override { return true; }
  void Sleep() noexcept override { asleep_ = true; }

  // Ends the program, as a device switched off runs nothing more.
  void SwitchOff() noexcept override;

  bool Asleep() const noexcept { return asleep_; }
  // Woken, for the new run that follows.
  void Wake() noexcept { asleep_ = false; }

 private:
  std::uint16_t millivolts_ = 4000;
  core::BatteryCurrent current_;
  bool onBattery_ = false;
  bool asleep_ = false;
};

// The desktop's, as what it is: the one SystemPower() hands out.
SimPower& SystemSimPower() noexcept;

}  // namespace bn::hw
