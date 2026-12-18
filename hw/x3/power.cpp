#include "xteink/power.h"

// The Xteink X3's power port. Nothing about the X3's power has been worked
// out yet. A fuel gauge on I2C measures its battery, not an analog pin as on
// the X4. It is the T5's gauge, which parts/bq27220.h reads, but this
// port does not read it yet, because the firmware releases the X3's I2C bus
// once it has detected the board. Nobody has looked yet for the pin that
// reports whether USB power is present, or for the pins that can wake the
// X3. So this port reads nothing, keeps the X3 awake and at full speed, and
// never puts it to sleep or switches it off.

namespace bn::hw {

namespace {

class X3PowerPort final : public core::Power {
 public:
  [[nodiscard]] bool Start() noexcept override { return false; }
  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override { return mode == core::PowerMode::kAwake; }
  [[nodiscard]] core::BatteryReading Battery() noexcept override { return {}; }
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return {}; }
  [[nodiscard]] bool ExternalPower() noexcept override { return false; }
  [[nodiscard]] bool ChargeDone() noexcept override { return false; }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return nullptr; }
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return 0; }
  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return {}; }
  bool CanSleep() noexcept override { return false; }
  void Sleep() noexcept override {}
  void SwitchOff() noexcept override {}
};

}  // namespace

core::Power& X3Power() noexcept {
  static X3PowerPort instance;
  return instance;
}

}  // namespace bn::hw
