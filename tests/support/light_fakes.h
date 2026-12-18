#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include "core/light.h"

namespace bn::test {

// A front light that records each level it is set to, and, where it has two
// colors (`warm`), each warmth. A test may set `level` itself, as the T5's
// key changes the light from another task.
class FakeLight final : public core::Light {
 public:
  std::uint16_t Level() noexcept override { return level; }
  void Set(std::uint16_t thousandths) noexcept override {
    level = std::min(thousandths, core::kLightWhole);
    sets.push_back(level);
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
  std::vector<std::uint16_t> sets;
  bool warm = false;
  std::uint8_t warmth = 50;
  std::vector<std::uint8_t> warmths;
};

}  // namespace bn::test
