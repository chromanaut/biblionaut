#pragma once

#include <cstdint>

#include "hw/usb_supply.h"

// When the E-Ink 4 Plus's Sleep() may put the chip into light sleep
// (metalio4plus/power.cpp). A computer cannot reach a sleeping chip, so the
// chip stays awake on USB power. If the charger does not answer, the port asks
// again, and the chip sleeps only once every answer has failed for
// kGiveUpUs: a charger that has stopped answering must not keep the device
// awake until its battery is empty.

namespace bn::hw {

class LightSleepGate {
 public:
  static constexpr std::int64_t kGiveUpUs = 1'000'000;

  // Whether the chip may sleep, given the charger's answer at `nowUs`.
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

  // The chip has slept. Nothing asked the charger meanwhile, so failures are
  // counted from the beginning again.
  void Slept() noexcept { failing_ = false; }

 private:
  bool failing_ = false;
  std::int64_t failingSinceUs_ = 0;
};

}  // namespace bn::hw
