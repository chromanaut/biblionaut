#include "xteink/power.h"

#include <cstdint>

#include "device_power.h"
#include "parts/bq27220.h"
#include "parts/gauge_charge.h"
#include "xteink/board.h"

// The X3's BQ27220 reports what it measures. Its charge settings have
// not been checked against the battery, so the application counts the
// charge itself, with the model below (reader/battery_level.h).
//
// No pin is known that shows whether USB power is present, and the port
// reports none. Keep sleep and automatic shutdown disabled. The battery's
// level does not need the pin: a current into the battery shows that it
// charges, and no current at all shows that the charge is done
// (parts/gauge_charge.h).

namespace bn::hw {

namespace {

// An estimate, not a measurement (docs/battery-calibration.md): the X4's
// table, because the two have the same maker and batteries of the same rated
// capacity, 650 mAh, and 97% of that capacity.
constexpr core::BatteryModel kX3Battery = {
    .capacityMah = 630,
    .millivoltsAtTenths = {3400, 3645, 3720, 3755, 3775, 3805, 3855, 3920, 3985, 4025, 4110},
};
// The least that the full battery reads while USB power runs the device. An
// X3 read 4,173 mV while it charged.
constexpr std::uint16_t kFullMv = 4050;

class X3PowerPort final : public DevicePower {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (!ready_) {
      ready_ = gauge_.Start(X3Bus());
    }
    return ready_;
  }

  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override { return mode == core::PowerMode::kAwake; }

  [[nodiscard]] core::BatteryReading Battery() noexcept override {
    std::uint16_t mv = 0;
    if (!ready_ || !gauge_.Millivolts(mv)) {
      return {};
    }
    return {.ok = true, .calibrated = true, .millivolts = mv, .least = mv, .most = mv};
  }

  [[nodiscard]] core::BatteryCurrent Current() noexcept override {
    core::BatteryCurrent current{};
    if (!ready_ || !gauge_.Milliamps(current.milliamps) || !gauge_.RemainingMah(current.remainingMah) ||
        !gauge_.FullMah(current.fullMah) || !gauge_.Percent(current.percent) ||
        !gauge_.CountedOutMah(current.countedOutMah)) {
      return {};
    }
    current.ok = true;
    return current;
  }

  [[nodiscard]] bool ExternalPower() noexcept override { return false; }
  [[nodiscard]] bool ChargeDone() noexcept override { return ready_ && charge_.Done(gauge_); }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return &kX3Battery; }
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return 0; }
  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return {}; }
  bool CanSleep() noexcept override { return false; }
  void Sleep() noexcept override {}
  void SwitchOff() noexcept override {}

 private:
  Bq27220 gauge_;
  GaugeCharge charge_{kFullMv};
  bool ready_ = false;
};

}  // namespace

core::Power& X3Power() noexcept {
  static X3PowerPort instance;
  return instance;
}

}  // namespace bn::hw
