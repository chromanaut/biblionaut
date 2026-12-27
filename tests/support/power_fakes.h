#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "core/power.h"

namespace bn::test {

// A battery and a power mode that report whatever the test sets, and record the
// calls made to them. It also stands for a device's power, which the test
// allows to sleep or not, and it counts the times the caller put it to sleep.
// It cannot sleep unless the test allows it.
class FakePower final : public core::Power {
 public:
  [[nodiscard]] bool Start() noexcept override {
    ++starts;
    return present;
  }

  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override {
    modesAsked.push_back(mode);
    return modesWork;
  }

  [[nodiscard]] core::BatteryReading Battery() noexcept override {
    ++batteryReads;
    return battery;
  }

  [[nodiscard]] core::BatteryCurrent Current() noexcept override {
    ++currentReads;
    return current;
  }

  [[nodiscard]] bool ExternalPower() noexcept override { return external; }

  [[nodiscard]] bool ConfirmOnBattery() noexcept override {
    ++confirmations;
    return batteryConfirmed && !external;
  }

  [[nodiscard]] bool ChargeDone() noexcept override { return chargeDone; }

  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return model; }

  [[nodiscard]] std::optional<std::uint8_t> GaugePercent() noexcept override { return gaugePercent; }

  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return switchOffUnderMv; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return sleeping; }

  bool CanSleep() noexcept override { return canSleep; }
  [[nodiscard]] core::PowerControls Controls() const noexcept override { return controls; }
  [[nodiscard]] bool CanSleepAfterFailedShutdown() noexcept override {
    return CanSleep() && (!requireBatteryForFallback || ConfirmOnBattery());
  }
  void Sleep() noexcept override {
    if (canSleep) {
      ++sleeps;
    }
  }

  void SwitchOff() noexcept override { ++switchedOff; }

  bool present = true;
  bool modesWork = true;
  bool external = true;
  bool batteryConfirmed = true;
  int confirmations = 0;
  core::BatteryReading battery{.ok = true, .calibrated = true, .millivolts = 4000, .least = 3990, .most = 4010};
  core::BatteryCurrent current;  // No gauge, unless a test provides one.
  bool chargeDone = false;
  const core::BatteryModel* model = nullptr;  // None, unless a test provides one.
  std::optional<std::uint8_t> gaugePercent;   // None, unless a test provides one.
  std::uint16_t switchOffUnderMv = 0;         // Never, unless a test sets one.
  core::SleepStats sleeping;
  bool canSleep = false;
  core::PowerControls controls;
  bool requireBatteryForFallback = false;
  int sleeps = 0;
  int starts = 0;
  int batteryReads = 0;
  int currentReads = 0;
  int switchedOff = 0;
  std::vector<core::PowerMode> modesAsked;
};

}  // namespace bn::test
