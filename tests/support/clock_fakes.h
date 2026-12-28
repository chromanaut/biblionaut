#pragma once

#include <cstdint>

#include "core/clock.h"

namespace bn::test {

// A clock that advances by `step` microseconds each time code reads it, so
// that everything timed takes some time.
class SteppingClock final : public core::Clock {
 public:
  explicit SteppingClock(std::uint64_t stepUs = 10) noexcept : step(stepUs) {}

  std::uint64_t NowUs() noexcept override {
    now += step;
    return now;
  }

  std::uint64_t now = 0;
  std::uint64_t step;
};

}  // namespace bn::test
