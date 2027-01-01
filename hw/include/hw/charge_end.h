#pragma once

#include <cstdint>

namespace bn::hw {

// Decides when a charge has finished, for a board whose firmware cannot read
// the charger (docs/power.md).
//
// A battery is full if external power runs the board, no charge goes into the
// battery, and its voltage is close to the charging voltage. The port reports
// the first two as "resting". If the board has a gauge that measures the
// battery's current, a current of zero shows both. The gauge reports zero below
// 5 mA, and an awake device draws more than that, so its battery rests only on
// external power.
//
// The charge is done after the battery has rested for kRestUs. That is longer
// than the time between plugging in and the start of the charge. If the battery
// stops resting, the charge is not done. One task uses this.
class ChargeEnd {
 public:
  static constexpr std::uint64_t kRestUs = 10'000'000;

  // `fullMillivolts` is the lowest voltage of a full battery that rests on
  // external power.
  explicit constexpr ChargeEnd(std::uint16_t fullMillivolts) noexcept : fullMillivolts_(fullMillivolts) {}

  // Records a measurement at `nowUs`, and returns whether the charge is done.
  // The calls may be any time apart.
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
