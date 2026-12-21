#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>

#include "core/light.h"

// The T5 and Metalio use this to keep the front light's level and the
// last nonzero level to restore when the reader toggles it on.
//
// Each change holds a lock while it drives the light and records the new
// level, so the light ends at the level that the last change recorded, and
// a toggle reads the level that the change before it left. The level is an
// atomic as well, so that Level() reads it without the lock. `lock` provides
// Lock() and Unlock(), and every call must pass the same lock. `drive` sets
// the light to the thousandths it is given and returns false if it could
// not, in which case the level stays as it was.
//
// Its tests set and toggle one light from two threads at once, under
// ThreadSanitizer (docs/checks.md).

namespace bn::hw {

class LightLevel {
 public:
  // `firstOn` is the level that Toggle() turns the light on at, until the
  // light has been set above 0.
  explicit LightLevel(std::uint16_t firstOn) noexcept : lastOn_(std::min(firstOn, core::kLightWhole)) {}

  // The level the light was last set to, in thousandths of its full current.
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

  // Turns the light off if it is on. If it is off, turns it on again at the
  // last level above 0 that it was set to. Returns the level it leaves the
  // light at.
  template <typename Lock, typename Drive>
  std::uint16_t Toggle(Lock& lock, Drive drive) noexcept {
    lock.Lock();
    const std::uint16_t next = level_.load(std::memory_order_relaxed) > 0 ? 0 : lastOn_;
    static_cast<void>(DriveLocked(next, drive));
    const std::uint16_t level = level_.load(std::memory_order_relaxed);
    lock.Unlock();
    return level;
  }

  // Sets the level that Toggle() turns the light on at, at most
  // core::kLightWhole, and drives nothing. Ignores 0.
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
  std::uint16_t lastOn_;  // Under the lock.
};

}  // namespace bn::hw
