#pragma once

#include <cstdint>

namespace bn::reader {

// The time budgets of a turn of the application's loop. Foreground() returns
// the deadline for work that the reader waits for, and Background() the
// deadline for all other work. Pass the time at which the turn began, so that
// earlier work in the turn counts. If the work is a part of other work, pass
// that work's deadline as `until`. The result is never later than `until`.
struct WorkPolicy {
  static constexpr std::uint64_t kForegroundUs = 20'000;
  static constexpr std::uint64_t kBackgroundUs = 5'000;
  static constexpr std::uint64_t kPauseUs = 10'000;
  static constexpr std::uint64_t kLongestRunUs = 250'000;

  static constexpr std::uint64_t Foreground(std::uint64_t start, std::uint64_t until = UINT64_MAX) noexcept {
    return start >= until || until - start <= kForegroundUs ? until : start + kForegroundUs;
  }

  static constexpr std::uint64_t Background(std::uint64_t start, std::uint64_t until = UINT64_MAX) noexcept {
    return start >= until || until - start <= kBackgroundUs ? until : start + kBackgroundUs;
  }

  // The loop's pause before its next turn. kWait waits for input, the panel, or
  // a worker. kYield is a short pause although there is work: it lets the
  // device's idle task run after kLongestRunUs without a pause.
  enum class Pause : std::uint8_t { kNone, kWait, kYield };
  static constexpr Pause NextPause(bool runnable, std::uint64_t sincePauseUs) noexcept {
    if (!runnable) {
      return Pause::kWait;
    }
    return sincePauseUs >= kLongestRunUs ? Pause::kYield : Pause::kNone;
  }
};

}  // namespace bn::reader
