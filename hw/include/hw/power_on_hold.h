#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>

#include "core/input.h"

// Decides whether the reader held Power long enough to start the device.
//
// On some boards, Power connects the battery, so even a bump of the button in a
// bag starts the chip. The press counts only if it lasts core::kHoldUs from the
// chip's start. The firmware prepares the first page in the meantime. If the
// reader releases the button too soon, the board switches the device off again,
// unless it has USB power.
//
// Two tasks call Look(): the task that reads the buttons, and the application's
// task before the panel's first refresh. The first result other than kWaiting
// is final for both. thread_tests calls Look() from two threads
// (docs/checks.md).

namespace bn::hw {

class PowerOnHold {
 public:
  enum class Press : std::uint8_t {
    kNone,      // No press started this run.
    kWaiting,   // The button is still down, but not yet for core::kHoldUs.
    kHeld,      // The button was down for long enough. This is final.
    kReleased,  // The button came up too soon. This is final.
  };

  // Records that a press started the device. At `nowUs`, on the clock that
  // Look() uses, the chip has run for `chipRanUs`. Call it once, before the
  // first Look().
  void Begin(std::uint64_t nowUs, std::uint64_t chipRanUs) noexcept {
    untilUs_ = nowUs + core::kHoldUs - std::min(chipRanUs, core::kHoldUs);
    press_.store(Press::kWaiting, std::memory_order_release);
  }

  // Returns the time until which the button must stay down. Only the task that
  // called Begin() may call this.
  [[nodiscard]] std::uint64_t UntilUs() const noexcept { return untilUs_; }

  // Records whether the button is down at `nowUs`, and returns the result so
  // far. If the button is up at the first call after the time has passed, it
  // counts as released, because no call saw it down for long enough. Any task
  // may call this.
  Press Look(bool down, std::uint64_t nowUs) noexcept {
    Press press = press_.load(std::memory_order_acquire);
    if (press != Press::kWaiting || (down && nowUs < untilUs_)) {
      return press;
    }
    const Press settled = down ? Press::kHeld : Press::kReleased;
    // If the other task has settled the press first, `press` receives its
    // result.
    return press_.compare_exchange_strong(press, settled, std::memory_order_relaxed) ? settled : press;
  }

 private:
  std::uint64_t untilUs_ = 0;  // Begin() writes this before it stores kWaiting.
  std::atomic<Press> press_{Press::kNone};
};

}  // namespace bn::hw
