#pragma once

#include <cstddef>
#include <cstdint>

#include "core/clock.h"
#include "core/input.h"
#include "core/trace.h"  // IWYU pragma: keep (default BN_TRACE_LEVEL)
#if BN_TRACE_LEVEL >= 3
#include "core/trace_ids.h"
#endif

namespace bn::core {

// When a slice of work must end. Pass the same deadline to a nested operation
// that can yield safely.
struct Deadline {
  Clock& clock;
  std::uint64_t until = 0;
  // If this is not null, RunSlice() also ends a slice when the queue has input.
  // Reached() checks only the time.
  const Input* input = nullptr;
  bool Reached() const noexcept { return clock.NowUs() >= until; }
};

// The default and the largest limit on the steps of one slice.
inline constexpr std::size_t kMostStepsPerSlice = 4096;

// Calls `step` repeatedly, at least once, until `step` returns a result other
// than `more`, the deadline passes, input is waiting, or `step` has run
// MaxSteps times. Returns the last result. Each step must be short, because
// RunSlice() checks only between steps. Set a smaller MaxSteps for longer
// steps, such as reads of directory entries. This limit ends the slice even if
// the clock stops. The caller keeps all state between slices.
// docs/architecture.md (The job executor) explains how to use this function.
template <std::size_t MaxSteps = kMostStepsPerSlice, class Result, class Step>
[[nodiscard]] Result RunSlice(const Deadline& deadline, Result more, Step step) noexcept {
  static_assert(MaxSteps > 0 && MaxSteps <= kMostStepsPerSlice);
#if BN_TRACE_LEVEL >= 3
  const std::uint32_t start = TraceNow();
#endif
  // Check for input after the first step, and then at most once per
  // millisecond, because the check of a FreeRTOS queue enters a critical
  // section.
  constexpr std::uint64_t kInputIntervalUs = 1'000;
  std::uint64_t nextCheck = 0;
  for (std::size_t i = 1;; ++i) {
    const Result result = step();
    // The slice ends after the last step, and after a result other than `more`,
    // so RunSlice() does not read the clock then.
    const bool stopped = result != more;
    bool expired = false;
    if (!stopped && i < MaxSteps) {
      const auto now = deadline.clock.NowUs();
      expired = now >= deadline.until;
      if (!expired) {
        if (deadline.input == nullptr || now < nextCheck) {
          continue;
        }
        if (!deadline.input->Pending()) {
          nextCheck = now + kInputIntervalUs;
          continue;
        }
      }
    }
#if BN_TRACE_LEVEL >= 3
    const SpanId reason = stopped         ? kSpanSliceStop
                          : i == MaxSteps ? kSpanSliceLimit
                          : expired       ? kSpanSliceDeadline
                                          : kSpanSliceInput;
    TraceSpanSince(reason, start, static_cast<std::uint32_t>(i));
#endif
    return result;
  }
}
}  // namespace bn::core
