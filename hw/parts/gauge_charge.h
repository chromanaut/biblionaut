#pragma once

#include <esp_timer.h>

#include <cstdint>

#include "hw/charge_end.h"
#include "parts/bq27220.h"

namespace bn::hw {

// Determines from a BQ27220's readings whether the battery has finished
// charging (hw/charge_end.h), for a board whose firmware does not read the
// charger's status. With TI's default settings, the gauge reports a current
// within 5 mA of zero as zero. An awake device draws more than that from its
// battery, so a current of zero means that external power runs the device.
//
// Used by one task.
class GaugeCharge {
 public:
  // `fullMillivolts` is the same as for ChargeEnd.
  explicit constexpr GaugeCharge(std::uint16_t fullMillivolts) noexcept : end_(fullMillivolts) {}

  // Returns whether the charge has finished. The caller may call this in every
  // turn of the loop, because it reads the gauge at most once per kAskEveryUs.
  // If the gauge does not answer, Done() returns its last result.
  bool Done(Bq27220& gauge) noexcept {
    const auto now = static_cast<std::uint64_t>(esp_timer_get_time());
    if (asked_ && now - askedUs_ < kAskEveryUs) {
      return end_.Done();
    }
    asked_ = true;
    askedUs_ = now;
    std::int16_t milliamps = 0;
    std::uint16_t millivolts = 0;
    if (!gauge.Milliamps(milliamps) || !gauge.Millivolts(millivolts)) {
      return end_.Done();
    }
    return end_.Update(milliamps == 0, millivolts, now);
  }

 private:
  // The gauge measures once a second.
  static constexpr std::uint64_t kAskEveryUs = 1'000'000;

  ChargeEnd end_;
  bool asked_ = false;
  std::uint64_t askedUs_ = 0;
};

}  // namespace bn::hw
