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

// Pass the same deadline into a nested operation that has safe places
// to yield. The operation never needs to know the caller's time budget.
struct Deadline {
  Clock& clock;
  std::uint64_t until = 0;
  // Interactive slices may yield to this queue. Reached() remains a
  // time check, including inside steps that check it for each XML event.
  const Input* input = nullptr;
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
#if BN_TRACE_LEVEL >= 3
  const std::uint32_t start = TraceNow();
#endif
  // Check after the first step, then at most once a millisecond. Reuse
  // the deadline clock read. A FreeRTOS queue check takes a critical section.
  constexpr std::uint64_t kInputIntervalUs = 1'000;
  std::uint64_t nextCheck = 0;
  for (std::size_t i = 1;; ++i) {
    const Result result = step();
    // A step that stops on the last visit still stopped of its own accord.
    // Neither a stop nor the count limit needs another clock read.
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
