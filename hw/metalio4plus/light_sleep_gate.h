#pragma once

#include <cstdint>

#include "hw/usb_supply.h"

// Decides when the E-Ink 4 Plus's Sleep() may put the chip into light sleep
// (metalio4plus/power.cpp). The chip stays awake on USB power, because a
// computer cannot reach a sleeping chip. If the charger does not answer, the
// port asks again. After kGiveUpUs without an answer, the chip may sleep, so
// that a faulty charger cannot drain the battery.

namespace bn::hw {

class LightSleepGate {
 public:
  static constexpr std::int64_t kGiveUpUs = 1'000'000;

  // Returns whether the chip may sleep, given the charger's answer at `nowUs`.
  [[nodiscard]] bool MaySleep(Supply supply, std::int64_t nowUs) noexcept {
    if (supply != Supply::kUnknown) {
      failing_ = false;
      return supply == Supply::kBattery;
    }
    if (!failing_) {
      failing_ = true;
      failingSinceUs_ = nowUs;
    }
    return nowUs - failingSinceUs_ >= kGiveUpUs;
  }

  // Call this after the chip has slept. The port did not ask the charger during
  // the sleep, so kGiveUpUs starts again at the next failure.
  void Slept() noexcept { failing_ = false; }

 private:
  bool failing_ = false;
  std::int64_t failingSinceUs_ = 0;
};

}  // namespace bn::hw
