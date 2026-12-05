#include "xteink/power.h"

// The Xteink X3's power, of which nothing has been found out yet. Its
// battery is read by a fuel gauge on I2C, not on an analogue pin as the
// X4's is: the T5's gauge, which esp32/battery_gauge.h reads, though not
// here yet, since the X3 lets its I2C bus go once it has found the board.
// Which pin says whether USB power is there, and which of its pins can
// wake it, have not been looked for. So it reads nothing, stays awake and
// at full speed, and is not put to sleep or switched off.

namespace bn::hw {

namespace {

class X3PowerPort final : public core::Power {
 public:
  [[nodiscard]] bool Start() noexcept override { return false; }
  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override { return mode == core::PowerMode::kAwake; }
  [[nodiscard]] core::BatteryReading Battery() noexcept override { return {}; }
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return {}; }
  [[nodiscard]] bool ExternalPower() noexcept override { return false; }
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
