#pragma once

#include <esp_timer.h>

#include <cstdint>

#include "hw/charge_end.h"
#include "parts/bq27220.h"

namespace bn::hw {

// Tells from a BQ27220's readings that its battery's charge has finished
// (hw/charge_end.h), for a board whose firmware does not ask the charger.
// The gauge reports a current within 5 mA of zero as zero, with TI's default
// settings, and a device that is awake draws more than that from its battery.
//
// Used by one task.
class GaugeCharge {
 public:
  // `fullMillivolts` as for ChargeEnd.
  explicit constexpr GaugeCharge(std::uint16_t fullMillivolts) noexcept : end_(fullMillivolts) {}

  // Whether the charge is done. A caller may ask at every turn of the loop:
  // this asks the gauge at most every kAskEveryUs, and a gauge that does not
  // answer leaves the last answer as it was.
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
