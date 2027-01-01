#include "xteink/power.h"

#include <cstdint>

#include "device_power.h"
#include "parts/bq27220.h"
#include "parts/gauge_charge.h"
#include "xteink/board.h"

// The X3's power port (docs/power.md, The battery, and switching off).
//
// The settings of the X3's gauge, a BQ27220, have not been checked against the
// battery. So the application counts the charge itself from the measured
// current, with the model below (settings/battery_level.h).
//
// No known pin shows USB power, so the port reports none. Keep sleep and
// automatic shutdown disabled for this reason. The port detects the end of a
// charge from the current instead (parts/gauge_charge.h).

namespace bn::hw {

namespace {

// An estimate (docs/battery-calibration.md): the X4's table, because both
// devices have the same maker and a battery rated at 650 mAh, and 97% of that
// capacity.
constexpr core::BatteryModel kX3Battery = {
    .capacityMah = 630,
    .millivoltsAtTenths = {3400, 3645, 3720, 3755, 3775, 3805, 3855, 3920, 3985, 4025, 4110},
};
// The lowest voltage of a full battery while USB power runs the device. An X3
// read 4,173 mV while it charged.
constexpr std::uint16_t kFullMv = 4050;

class X3PowerPort final : public DevicePower {
 public:
  [[nodiscard]] bool Start() noexcept override { return gauge_.Start(X3Bus()); }

  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override { return mode == core::PowerMode::kAwake; }

  [[nodiscard]] core::BatteryReading Battery() noexcept override { return gauge_.Battery(); }
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return gauge_.Current(); }

  [[nodiscard]] bool ExternalPower() noexcept override { return false; }
  [[nodiscard]] bool ChargeDone() noexcept override { return gauge_.Started() && charge_.Done(gauge_); }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return &kX3Battery; }
  // The firmware cannot switch an X3 off.
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return 0; }
  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return {}; }
  bool CanSleep() noexcept override { return false; }
  void Sleep() noexcept override {}
  void SwitchOff() noexcept override {}

 private:
  Bq27220 gauge_;
  GaugeCharge charge_{kFullMv};
};

}  // namespace

core::Power& X3Power() noexcept {
  static X3PowerPort instance;
  return instance;
}

}  // namespace bn::hw
