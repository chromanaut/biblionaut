#pragma once

#include <cstdint>

#include "core/power.h"
#include "device_power.h"

// The desktop's replacement for a device's battery and its sleep.

namespace bn::hw {

// Simulates a device's sleep and battery. docs/power.md describes the devices'.
//
// Sleep() only records that the device is asleep. The desktop application then
// ends the run, and begins a new run after the wake gesture, as after a deep
// sleep (app/desktop/main.cpp).
//
// Start() reads three environment variables:
//
//   - BN_BATTERY_MV sets the battery's voltage, in millivolts (4,000 by
//     default).
//   - BN_ON_BATTERY removes the external power.
//   - BN_BATTERY_MA adds a gauge that measures this current, in milliamps,
//     negative while the battery discharges. The gauge reports a half-full
//     battery of 2,000 mAh.
//
// Model() returns an invented model, in which the voltage rises evenly from
// 3,400 mV empty to 4,100 mV full. So the application shows a battery level
// when the device runs on the battery. It calculates the first level from the
// voltage. With a gauge, it then adjusts that level by the charge that the
// gauge counts.
//
// With BN_ON_BATTERY and a voltage below SwitchOffUnderMv(), the application
// switches the device off after several low readings, as on a device.
class SimPower final : public DevicePower {
 public:
  [[nodiscard]] bool Start() noexcept override;
  // Accepts every mode, and none has an effect.
  [[nodiscard]] bool SetMode(core::PowerMode /*mode*/) noexcept override { return true; }
  [[nodiscard]] core::BatteryReading Battery() noexcept override;
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return current_; }
  [[nodiscard]] bool ExternalPower() noexcept override { return !onBattery_; }
  [[nodiscard]] bool ConfirmOnBattery() noexcept override { return onBattery_; }
  [[nodiscard]] bool ChargeDone() noexcept override { return false; }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override;
  // Returns the voltage at which the model's battery is empty.
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override;
  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return {}; }

  bool CanSleep() noexcept override { return true; }
  void Sleep() noexcept override { asleep_ = true; }

  // Ends the program, because nothing runs on a device that is switched off.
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

// Returns the object that SystemPower() returns, with its concrete type.
SimPower& SystemSimPower() noexcept;

}  // namespace bn::hw
