#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>

#include "core/input.h"

// Whether the press of Power that switched a device on has lasted long enough
// to start it.
//
// Where the Power button connects the battery, any press starts the chip, and
// so does a bump of the button, in a bag or as the device is held. The press
// counts once the button has been down for core::kHoldUs since the chip
// started. The firmware prepares the first page meanwhile, and the board
// switches the device off again if the button comes up too soon.
//
// Two tasks look at the button: the one that reads the buttons every few
// milliseconds, and the application's, before the panel's first refresh. The
// first look that settles the press settles it for both. The tests look from
// two threads at once under ThreadSanitizer (docs/checks.md).

namespace bn::hw {

class PowerOnHold {
 public:
  enum class Press : std::uint8_t {
    kNone,      // No press started this run, so there is nothing to wait for.
    kWaiting,   // The button has been down since the start, for less than core::kHoldUs.
    kHeld,      // It was down for that long. What it does afterward changes nothing.
    kReleased,  // It came up before that.
  };

  // A press has started the device. The chip has run for `chipRanUs` at
  // `nowUs`, a time on the clock whose times Look() is given. Call it once,
  // before the first look that is to count.
  void Begin(std::uint64_t nowUs, std::uint64_t chipRanUs) noexcept {
    untilUs_ = nowUs + core::kHoldUs - std::min(chipRanUs, core::kHoldUs);
    press_.store(Press::kWaiting, std::memory_order_release);
  }

  // The time by which a press must have lasted long enough, on the same clock.
  // Only for the task that called Begin().
  [[nodiscard]] std::uint64_t UntilUs() const noexcept { return untilUs_; }

  // Takes one look at the button at `nowUs`, and returns what is known of the
  // press. A button that is up at the first look after the time has passed
  // counts as released, because nobody saw it down for long enough. Any task
  // may call this.
  Press Look(bool down, std::uint64_t nowUs) noexcept {
    Press press = press_.load(std::memory_order_acquire);
    if (press != Press::kWaiting || (down && nowUs < untilUs_)) {
      return press;
    }
    const Press settled = down ? Press::kHeld : Press::kReleased;
    // On failure `press` becomes what the other task has settled meanwhile.
    return press_.compare_exchange_strong(press, settled, std::memory_order_relaxed) ? settled : press;
  }

 private:
  std::uint64_t untilUs_ = 0;  // Begin() writes it before it stores kWaiting.
  std::atomic<Press> press_{Press::kNone};
};

}  // namespace bn::hw
