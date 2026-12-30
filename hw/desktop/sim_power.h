#pragma once

#include <cstdint>

#include "core/power.h"
#include "device_power.h"

// The desktop's stand-in for a device that sleeps and has a battery.

namespace bn::hw {

// The desktop cannot sleep, so this class records that the device is
// asleep, and the code that runs the application's loop does the rest. The
// desktop application ends the run and begins a new one after the wake
// gesture, as after a deep sleep (app/desktop/main.cpp).
//
// The desktop also has no battery, and saves nothing by idling in one way
// rather than another. This class stands in for a battery, so that code that
// queries the power can run and be tested here. The battery reads 4,000 mV,
// or the value of the environment variable BN_BATTERY_MV, and the device is
// on external power unless BN_ON_BATTERY is set. It has no gauge unless
// BN_BATTERY_MA sets the current the gauge measures, in milliamps, negative
// for a battery that is discharging. The gauge then counts 1,000 mAh
// remaining of the 2,000 mAh it counts a full battery as holding, 50
// percent. Start() reads all of these variables.
//
// Its battery has a made-up model (Model()): 2,000 mAh, and a voltage that
// rises evenly from 3,400 mV empty to 4,100 mV full. So the application
// works out a level on the desktop when the stand-in runs on the battery: 84%
// at 3,987 mV, and 86% at the default 4,000 mV. With a gauge it counts from
// that level, and without one it follows the voltage.
//
// The application switches it off as it does a device with a low battery
// (SwitchOffUnderMv()): on the battery, with BN_BATTERY_MV below 3,400, a
// little more than two minutes after the start.
class SimPower final : public DevicePower {
 public:
  [[nodiscard]] bool Start() noexcept override;
  // Every mode is the same here.
  [[nodiscard]] bool SetMode(core::PowerMode /*mode*/) noexcept override { return true; }
  [[nodiscard]] core::BatteryReading Battery() noexcept override;
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return current_; }
  [[nodiscard]] bool ExternalPower() noexcept override { return !onBattery_; }
  [[nodiscard]] bool ConfirmOnBattery() noexcept override { return onBattery_; }
  [[nodiscard]] bool ChargeDone() noexcept override { return false; }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override;
  // The voltage at which its model's battery is empty.
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override;
  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return {}; }

  bool CanSleep() noexcept override { return true; }
  void Sleep() noexcept override { asleep_ = true; }

  // Ends the program, because a device that is switched off runs nothing.
  void SwitchOff() noexcept override;

  bool Asleep() const noexcept { return asleep_; }
  // Wakes the device for the new run that follows.
  void Wake() noexcept { asleep_ = false; }

 private:
  std::uint16_t millivolts_ = 4000;
  core::BatteryCurrent current_;
  bool onBattery_ = false;
  bool asleep_ = false;
};

// The desktop's power, as its concrete type: the object SystemPower() returns.
SimPower& SystemSimPower() noexcept;

}  // namespace bn::hw
