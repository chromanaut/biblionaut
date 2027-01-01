#include "settings/battery_level.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>

namespace bn::reader {

namespace {

constexpr std::int32_t kTenths = 10;

// If the gauge's count moves by more than this part of the capacity between two
// readings, the gauge has cleared its count. A current cannot move it that far:
// on the T5, that would take 22 A for the minute between two readings
// (calculated).
constexpr std::int32_t kClearedShare = 4;

// Returns the change of a 16-bit count that can wrap, in the direction that is
// shorter.
std::int32_t CountMoved(std::int16_t before, std::int16_t now) noexcept {
  const auto moved = static_cast<std::uint16_t>(static_cast<std::uint16_t>(now) - static_cast<std::uint16_t>(before));
  return static_cast<std::int16_t>(moved);
}

}  // namespace

std::uint8_t BatteryLevel::PercentAtVoltage(const core::BatteryModel& model, std::uint16_t millivolts) noexcept {
  const auto& table = model.millivoltsAtTenths;
  if (millivolts <= table.front()) {
    return 0;
  }
  if (millivolts >= table.back()) {
    return 100;
  }
  for (std::size_t i = 0; i + 1 < table.size(); ++i) {
    const std::int32_t low = table[i];
    const std::int32_t high = table[i + 1];
    if (millivolts >= high) {
      continue;
    }
    const auto base = static_cast<std::int32_t>(i) * kTenths;
    if (high <= low) {
      return static_cast<std::uint8_t>(base);  // The table does not rise here, so use the lower point.
    }
    // Interpolates, and rounds to the nearest percent.
    const std::int32_t span = high - low;
    const std::int32_t into = std::int32_t{millivolts} - low;
    return static_cast<std::uint8_t>(base + (((into * kTenths) + (span / 2)) / span));
  }
  return 100;
}

BatteryLevel::Reading BatteryLevel::ReadingOf(const core::BatteryReading& voltage, const core::BatteryCurrent& current,
                                              std::optional<std::uint8_t> gaugePercent, bool externalPower,
                                              bool chargeDone) noexcept {
  Reading reading{.gaugePercent = gaugePercent,
                  .millivolts = voltage.millivolts,
                  .charging = externalPower || (current.ok && current.milliamps > 0),
                  .chargeDone = chargeDone};
  if (current.ok) {
    reading.countedOutMah = current.countedOutMah;
  }
  return reading;
}

void BatteryLevel::Update(const Reading& reading) noexcept {
  if (model_ == nullptr || model_->capacityMah == 0) {
    return;
  }
  if (reading.countedOutMah) {
    Count(*reading.countedOutMah, reading);
    return;
  }
  if (counting_) {
    return;  // The gauge did not answer.
  }
  if (reading.gaugePercent) {
    basis_ = Basis::kGauge;
    percent_ = std::min<std::uint8_t>(*reading.gaugePercent, 100);
    return;
  }
  if (basis_ != Basis::kGauge) {
    FollowVoltage(reading);
  }
}

void BatteryLevel::Count(std::int16_t countedOutMah, const Reading& reading) noexcept {
  const std::int32_t capacity = model_->capacityMah;
  if (!counting_) {
    // Discard a level that came from the voltage before the gauge answered.
    basis_ = Basis::kNone;
  }
  const std::int32_t moved = counting_ ? CountMoved(lastCountMah_, countedOutMah) : 0;
  countedMah_ = counting_ ? countedMah_ + moved : countedOutMah;
  counting_ = true;
  lastCountMah_ = countedOutMah;
  const std::int32_t counted = countedMah_;
  // The gauge clears its count when it considers the battery full. A count
  // below zero then moves up, so the test for usedMah_ < 0 below cannot detect
  // it.
  const bool cleared = std::abs(moved) > capacity / kClearedShare;
  if (reading.chargeDone || cleared) {
    basis_ = Basis::kFull;
    fullAtMah_ = counted;
  } else if (basis_ == Basis::kNone) {
    if (reading.charging) {
      return;  // Charging raises the voltage, so the level would be too high.
    }
    const std::int32_t percent = PercentAtVoltage(*model_, reading.millivolts);
    const std::int32_t used = (((100 - percent) * capacity) + 50) / 100;
    basis_ = Basis::kVoltage;
    fullAtMah_ = counted - used;
  }
  usedMah_ = counted - fullAtMah_;
  if (usedMah_ < 0) {
    // The battery has more charge than at fullAtMah_, so it is full now.
    fullAtMah_ = counted;
    usedMah_ = 0;
  }
}

void BatteryLevel::FollowVoltage(const Reading& reading) noexcept {
  if (reading.chargeDone || reading.charging) {
    basis_ = reading.chargeDone ? Basis::kFull : Basis::kNone;
    percent_ = 100;
    voltages_.fill(0);
    voltageCount_ = 0;
    nextVoltage_ = 0;
    return;
  }
  voltages_[nextVoltage_] = reading.millivolts;
  nextVoltage_ = (nextVoltage_ + 1) % voltages_.size();
  voltageCount_ = std::min<std::size_t>(voltageCount_ + 1, voltages_.size());
  // Use the median, or the higher of the two middle values, because a load
  // lowers the voltage. The unused places are 0, so they sort before every
  // voltage.
  std::array<std::uint16_t, kVoltages> sorted = voltages_;
  std::ranges::sort(sorted);
  const std::size_t unfilled = sorted.size() - voltageCount_;
  const std::uint8_t percent = PercentAtVoltage(*model_, sorted[unfilled + (voltageCount_ / 2)]);
  if (basis_ == Basis::kNone || percent < percent_ || percent >= percent_ + kLeastRise) {
    percent_ = percent;
  }
  basis_ = Basis::kVoltageAlone;
}

std::optional<std::uint8_t> BatteryLevel::Percent() const noexcept {
  if (basis_ == Basis::kNone || model_ == nullptr || model_->capacityMah == 0) {
    return std::nullopt;
  }
  if (!counting_) {
    return percent_;
  }
  const std::int32_t capacity = model_->capacityMah;
  const std::int32_t left = std::max<std::int32_t>(capacity - usedMah_, 0);
  return static_cast<std::uint8_t>(std::min<std::int32_t>(((left * 100) + (capacity / 2)) / capacity, 100));
}

}  // namespace bn::reader
