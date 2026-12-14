#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include "core/light.h"

namespace bn::test {

// A front light that records each level it is set to. A test may set
// `level` itself, as the T5's key changes the light from another task.
class FakeLight final : public core::Light {
 public:
  std::uint16_t Level() noexcept override { return level; }
  void Set(std::uint16_t thousandths) noexcept override {
    level = std::min(thousandths, core::kLightWhole);
    sets.push_back(level);
  }

  std::uint16_t level = 0;
  std::vector<std::uint16_t> sets;
};

}  // namespace bn::test
