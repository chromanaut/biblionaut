#pragma once

#include <cstdint>

#include "hw/touch_gate.h"

// Whether a finger is on a touch panel, from readings that can miss it.

namespace bn::hw {

// What one reading of a touch controller found.
enum class TouchReading : std::uint8_t {
  kNoAnswer = 0,  // Nothing new: the controller did not answer, or has no fresh report.
  kUp = 1,        // No finger, or a finger that has just lifted.
  kDown = 2,      // A finger.
};

// A finger that rests lightly, or on the edge of the glass, can disappear from
// a reading or two. If that counted as a lift, the next reading would be
// another landing, which turns another page. So a finger has lifted only once
// the readings have shown none for kLiftUs, or once none has shown anything
// for kLostUs. A landing counts at once, so a page turns as soon as before.
//
// A finger that the gate does not take reads as no finger at all.
//
// Not for use from two tasks at once, apart from the gate.
class TouchContact {
 public:
  // How long the readings show no finger before it has lifted. The
  // controllers scan the glass about every 10 ms, so this outlasts two missed
  // scans. Two quick taps leave the glass clear for longer.
  static constexpr std::uint64_t kLiftUs = 30'000;
  // How long after the last reading of a finger, with nothing new since, it
  // counts as lifted.
  static constexpr std::uint64_t kLostUs = 100'000;

  enum class Finger : std::uint8_t {
    kUp,
    kDown,
    kUnsure,  // It may have lifted: change nothing until a later reading.
  };

  // `gate` must outlive the object.
  explicit constexpr TouchContact(TouchGate& gate) noexcept : gate_(gate) {}

  // Takes a reading made at `now`.
  [[nodiscard]] Finger Read(TouchReading reading, std::uint64_t now) noexcept {
    const Finger finger = Settle(reading, now);
    return finger == Finger::kUnsure || gate_.Takes(finger == Finger::kDown) ? finger : Finger::kUp;
  }

  // Whether a finger is down, or may have lifted (kUnsure), also one that the
  // gate does not take. While one is, the readings after it decide when it
  // lifted, so they must keep coming.
  bool Following() const noexcept { return down_; }
  // Whether the latest readings showed no finger where one was, for less than
  // kLiftUs so far.
  bool Lifting() const noexcept { return lifting_; }
  // When the last finger lifted: the first of the readings that showed none.
  std::uint64_t LiftedUs() const noexcept { return liftedUs_; }

 private:
  Finger Settle(TouchReading reading, std::uint64_t now) noexcept {
    if (reading == TouchReading::kDown) {
      down_ = true;
      lifting_ = false;
      seenUs_ = now;
      return Finger::kDown;
    }
    if (!down_) {
      return Finger::kUp;
    }
    if (reading == TouchReading::kUp && !lifting_) {
      lifting_ = true;
      liftedUs_ = now;
    }
    if (lifting_ ? now - liftedUs_ < kLiftUs : now - seenUs_ <= kLostUs) {
      return Finger::kUnsure;
    }
    if (!lifting_) {
      liftedUs_ = now;
    }
    down_ = false;
    lifting_ = false;
    return Finger::kUp;
  }

  TouchGate& gate_;
  bool down_ = false;
  bool lifting_ = false;
  std::uint64_t seenUs_ = 0;
  std::uint64_t liftedUs_ = 0;
};

}  // namespace bn::hw
