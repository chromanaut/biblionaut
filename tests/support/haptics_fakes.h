#pragma once

#include <vector>

#include "core/haptics.h"

namespace bn::test {

// A vibration motor's buzz that records each time it is turned on or off.
// It starts on, as a device's does.
class FakeHaptics final : public core::Haptics {
 public:
  bool On() noexcept override { return on; }
  void SetOn(bool turnOn) noexcept override {
    on = turnOn;
    sets.push_back(turnOn);
  }

  bool on = true;
  std::vector<bool> sets;
};

}  // namespace bn::test
