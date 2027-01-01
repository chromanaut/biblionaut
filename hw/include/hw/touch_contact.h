#pragma once

#include <cstdint>

#include "hw/touch_gate.h"

namespace bn::hw {

// The result of one reading of a touch controller.
enum class TouchReading : std::uint8_t {
  kNoAnswer = 0,  // The controller did not answer, or has no new report.
  kUp = 1,        // No finger.
  kDown = 2,      // A finger.
};

// Decides whether a finger is on a touch panel, from readings that can miss it.
// A light contact can disappear from a reading or two and return, which must
// not count as a second landing (docs/panel-and-buttons.md, Touches as the
// device starts).
//
// It reports a landing at the first reading, and a lift only after the readings
// have shown no finger for kLiftUs, or nothing new for kLostUs. It reports no
// finger while the gate rejects the finger. One task uses it at a time.
class TouchContact {
 public:
  // The shortest time without a finger that counts as a lift. The controllers
  // scan the glass about every 10 ms, so this outlasts two missed scans, but
  // not the pause between two quick taps.
  static constexpr std::uint64_t kLiftUs = 30'000;
  // How long a finger counts as down after the last reading that showed it, if
  // the controller reports nothing new.
  static constexpr std::uint64_t kLostUs = 100'000;

  enum class Finger : std::uint8_t {
    kUp,
    kDown,
    kUnsure,  // The finger may have lifted. Change nothing until a later reading.
  };

  // `gate` must outlive this object.
  explicit constexpr TouchContact(TouchGate& gate) noexcept : gate_(gate) {}

  // Returns whether a finger is down after a reading at `now`.
  [[nodiscard]] Finger Read(TouchReading reading, std::uint64_t now) noexcept {
    const Finger finger = Settle(reading, now);
    return finger == Finger::kUnsure || gate_.Takes(finger == Finger::kDown) ? finger : Finger::kUp;
  }

  // Returns whether a finger is down or may have lifted, even if the gate does
  // not accept it. While this is true, the readings must continue, because they
  // decide when the finger has lifted.
  bool Following() const noexcept { return down_; }
  // Returns whether the last readings showed no finger, but not yet for
  // kLiftUs.
  bool Lifting() const noexcept { return lifting_; }
  // Returns when the last finger lifted: the time of the first reading that
  // showed no finger, or of the reading that ended the wait of kLostUs.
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
