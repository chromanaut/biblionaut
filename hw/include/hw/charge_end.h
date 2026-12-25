#pragma once

#include <cstdint>

namespace bn::hw {

// Works out when a charge has finished, for a board whose firmware cannot
// ask the charger.
//
// A battery is full once external power runs the board, no charge goes into
// the battery, and the battery reads close to the voltage it is charged to.
// The port reports the first two as "resting". Where a gauge measures the
// battery's current, a current of zero shows both: a device that is awake
// draws more from its battery than the 5 mA under which the gauge reports
// zero, so its battery rests only while external power runs the board.
//
// The charge is done after the battery has rested for kRestUs, which passes
// over the moment between plugging in and the start of the charge. It stays
// done until the battery no longer rests: the charger has begun again, or
// the external power has gone.
//
// Used by one task.
class ChargeEnd {
 public:
  static constexpr std::uint64_t kRestUs = 10'000'000;

  // `fullMillivolts` is the least that a full battery reads at rest on
  // external power. A battery that rests under it has not been charged.
  explicit constexpr ChargeEnd(std::uint16_t fullMillivolts) noexcept : fullMillivolts_(fullMillivolts) {}

  // Takes what the port found at `nowUs`, and returns whether the charge is
  // done. Calls may be any time apart.
  bool Update(bool resting, std::uint16_t millivolts, std::uint64_t nowUs) noexcept {
    if (!resting || (!done_ && millivolts < fullMillivolts_)) {
      resting_ = false;
      done_ = false;
      return false;
    }
    if (!resting_) {
      resting_ = true;
      sinceUs_ = nowUs;
    }
    done_ = done_ || nowUs - sinceUs_ >= kRestUs;
    return done_;
  }

  bool Done() const noexcept { return done_; }

 private:
  std::uint16_t fullMillivolts_;
  bool resting_ = false;
  bool done_ = false;
  std::uint64_t sinceUs_ = 0;
};

}  // namespace bn::hw
