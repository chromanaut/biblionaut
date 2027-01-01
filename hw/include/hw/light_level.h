#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>

#include "core/light.h"

// Keeps the level of a front light, and the level to restore when the reader
// toggles it on. The T5 and the Metalio E-Ink 4 Plus use it.
//
// Each change holds a lock while it drives the light and records the level, so
// the light ends at the level that the last change recorded. Level() reads an
// atomic, without the lock. `lock` provides Lock() and Unlock(), and every call
// must pass the same lock. `drive` sets the light to a number of thousandths.
// If `drive` returns false, the recorded level does not change. thread_tests
// changes one light from two threads (docs/checks.md).

namespace bn::hw {

class LightLevel {
 public:
  // Toggle() turns the light on at `firstOn` until Set() or SetToggleLevel()
  // gives another level above 0.
  explicit LightLevel(std::uint16_t firstOn) noexcept : lastOn_(std::min(firstOn, core::kLightWhole)) {}

  // Returns the light's level, in thousandths of its full current.
  [[nodiscard]] std::uint16_t Level() const noexcept { return level_.load(std::memory_order_relaxed); }

  // Sets the light to `thousandths`, at most core::kLightWhole. Returns false
  // if `drive` failed.
  template <typename Lock, typename Drive>
  bool Set(std::uint16_t thousandths, Lock& lock, Drive drive) noexcept {
    thousandths = std::min(thousandths, core::kLightWhole);
    lock.Lock();
    const bool driven = DriveLocked(thousandths, drive);
    lock.Unlock();
    return driven;
  }

  // Turns the light off if it is on, and otherwise on at its last level above
  // 0. Returns the resulting level.
  template <typename Lock, typename Drive>
  std::uint16_t Toggle(Lock& lock, Drive drive) noexcept {
    lock.Lock();
    const std::uint16_t next = level_.load(std::memory_order_relaxed) > 0 ? 0 : lastOn_;
    static_cast<void>(DriveLocked(next, drive));
    const std::uint16_t level = level_.load(std::memory_order_relaxed);
    lock.Unlock();
    return level;
  }

  // Sets the level at which Toggle() turns the light on, without changing the
  // light. Ignores 0.
  template <typename Lock>
  void SetToggleLevel(std::uint16_t thousandths, Lock& lock) noexcept {
    if (thousandths == 0) {
      return;
    }
    lock.Lock();
    lastOn_ = std::min(thousandths, core::kLightWhole);
    lock.Unlock();
  }

 private:
  template <typename Drive>
  bool DriveLocked(std::uint16_t thousandths, Drive& drive) noexcept {
    if (!drive(thousandths)) {
      return false;
    }
    level_.store(thousandths, std::memory_order_relaxed);
    if (thousandths > 0) {
      lastOn_ = thousandths;
    }
    return true;
  }

  std::atomic<std::uint16_t> level_{0};
  std::uint16_t lastOn_;  // The lock guards this.
};

}  // namespace bn::hw
