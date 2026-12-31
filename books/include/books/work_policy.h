#pragma once

#include <cstdint>

namespace bn::reader {

// Screens choose the next operation. Give it the start of the turn so that
// preparatory work consumes part of its budget. A nested operation also
// respects the earlier deadline of the work that lent it time.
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

  // A pause while work is runnable gives the idle task a turn. Otherwise
  // the application waits for input, the panel, or a worker.
  enum class Pause : std::uint8_t { kNone, kWait, kYield };
  static constexpr Pause NextPause(bool runnable, std::uint64_t sincePauseUs) noexcept {
    if (!runnable) {
      return Pause::kWait;
    }
    return sincePauseUs >= kLongestRunUs ? Pause::kYield : Pause::kNone;
  }
};

}  // namespace bn::reader
