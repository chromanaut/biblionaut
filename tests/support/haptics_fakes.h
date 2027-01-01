#pragma once

#include <vector>

#include "core/haptics.h"

namespace bn::test {

// A vibration setting that records each call to SetOn(). It starts on, as a
// device's does.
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
