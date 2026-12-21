#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include "core/light.h"

namespace bn::test {

// A front light that records each level it is set to, and, where it has two
// colors (`warm`), each warmth. A test can also set the initial level directly.
class FakeLight final : public core::Light {
 public:
  std::uint16_t Level() noexcept override { return level; }
  void Set(std::uint16_t thousandths) noexcept override {
    level = std::min(thousandths, core::kLightWhole);
    if (level != 0) {
      lastOn = level;
    }
    sets.push_back(level);
  }
  std::uint16_t Toggle() noexcept override {
    if (level != 0) {
      lastOn = level;
      Set(0);
    } else {
      Set(lastOn);
    }
    return level;
  }
  void SetToggleLevel(std::uint16_t thousandths) noexcept override {
    if (thousandths != 0) {
      lastOn = std::min(thousandths, core::kLightWhole);
    }
  }
  bool HasWarmth() noexcept override { return warm; }
  std::uint8_t Warmth() noexcept override { return warm ? warmth : std::uint8_t{0}; }
  void SetWarmth(std::uint8_t value) noexcept override {
    if (warm) {
      warmth = std::min(value, core::kWarmthMost);
      warmths.push_back(warmth);
    }
  }

  std::uint16_t level = 0;
  std::uint16_t lastOn = core::kFirstLightLevel;
  std::vector<std::uint16_t> sets;
  bool warm = false;
  std::uint8_t warmth = 50;
  std::vector<std::uint8_t> warmths;
};

}  // namespace bn::test
