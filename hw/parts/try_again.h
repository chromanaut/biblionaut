#pragma once

namespace bn::hw {

// Calls `attempt` until it returns true, `tries` times at most, with a call of
// `wait` before each time but the first. Returns whether it did. For a
// transfer on a bus that must not be given up after one glitch.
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
