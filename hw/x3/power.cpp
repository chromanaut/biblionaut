#include "xteink/power.h"

#include <cstdint>

#include "parts/bq27220.h"
#include "xteink/board.h"

// The X3's BQ27220 reports what it measures. Its charge settings have
// not been checked against the battery, so the reader has no model for it.
// Current alone cannot tell whether USB power is present, especially
// when the battery is full. Keep sleep and automatic shutdown disabled.

namespace bn::hw {

namespace {

class X3PowerPort final : public core::Power {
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
  [[nodiscard]] bool ChargeDone() noexcept override { return false; }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return nullptr; }
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return 0; }
  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return {}; }
  bool CanSleep() noexcept override { return false; }
  void Sleep() noexcept override {}
  void SwitchOff() noexcept override {}

 private:
  Bq27220 gauge_;
  bool ready_ = false;
};

}  // namespace

core::Power& X3Power() noexcept {
  static X3PowerPort instance;
  return instance;
}

}  // namespace bn::hw
