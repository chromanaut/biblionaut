#pragma once

namespace bn::hw {

// Calls `attempt` until it returns true, at most `tries` times, and calls
// `wait` between two attempts. Returns whether an attempt succeeded. Use it for
// a bus transfer that must succeed even if one attempt is lost.
template <typename Attempt, typename Wait>
bool TryAgain(int tries, Attempt attempt, Wait wait) noexcept {
  for (int tried = 0; tried < tries; ++tried) {
    if (tried > 0) {
      wait();
    }
    if (attempt()) {
      return true;
    }
  }
  return false;
}

}  // namespace bn::hw
