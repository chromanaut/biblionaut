#pragma once

#include <cstddef>
#include <cstdint>

#include "core/clock.h"

namespace bn::core {

// Pass the same deadline into a nested operation that has safe places
// to yield. The operation never needs to know the caller's time budget.
struct Deadline {
  Clock& clock;
  std::uint64_t until;
  bool Reached() const noexcept { return clock.NowUs() >= until; }
};

// Run at least one bounded step, then check the absolute deadline between
// steps. Return the last result. Only the caller's "more" result requests
// another step, so waiting for input, a worker or the panel ends the slice.
// A count limit also returns control if a clock stalls or a step does no work.
// The caller owns all state between slices. No callbacks are retained.
inline constexpr std::size_t kMostStepsPerSlice = 4096;

// Callers with a tighter bound on steps (such as directory reads) can lower it.
template <std::size_t MaxSteps = kMostStepsPerSlice, class Result, class Step>
[[nodiscard]] Result RunSlice(const Deadline& deadline, Result more, Step step) noexcept {
  static_assert(MaxSteps > 0 && MaxSteps <= kMostStepsPerSlice);
  for (std::size_t i = 1; i < MaxSteps; ++i) {
    const Result result = step();
    if (result != more || deadline.Reached()) {
      return result;
    }
  }
  return step();
}
}  // namespace bn::core
