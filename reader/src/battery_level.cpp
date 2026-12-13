#include "reader/battery_level.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>

namespace bn::reader {

namespace {

constexpr std::int32_t kTenths = 10;

// A move of the gauge's count between two readings of more than this share
// of the capacity, a quarter, is the gauge clearing its count, not current:
// on the T5 it would take 22 A for a minute, the time between the
// application's readings (calculated).
constexpr std::int32_t kClearedShare = 4;

// How far a 16-bit count moved from `before` to `now`, the shorter way
// around.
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
      return static_cast<std::uint8_t>(base);  // A table that does not rise: the lower point.
    }
    // The share of the step, rounded to the nearest percent.
    const std::int32_t span = high - low;
    const std::int32_t into = std::int32_t{millivolts} - low;
    return static_cast<std::uint8_t>(base + (((into * kTenths) + (span / 2)) / span));
  }
  return 100;
}

void BatteryLevel::Update(const Reading& reading) noexcept {
  if (model_ == nullptr || model_->capacityMah == 0) {
    return;
  }
  const std::int32_t capacity = model_->capacityMah;
  const std::int32_t moved = counting_ ? CountMoved(lastCountMah_, reading.countedOutMah) : 0;
  countedMah_ = counting_ ? countedMah_ + moved : reading.countedOutMah;
  counting_ = true;
  lastCountMah_ = reading.countedOutMah;
  const std::int32_t counted = countedMah_;
  if (reading.chargeDone) {
    basis_ = Basis::kFull;
    fullAtMah_ = counted;
  } else if (basis_ == Basis::kNone) {
    if (reading.external) {
      return;  // A battery that is charging reads higher than its charge gives.
    }
    const std::int32_t percent = PercentAtVoltage(*model_, reading.millivolts);
    const std::int32_t used = (((100 - percent) * capacity) + 50) / 100;
    basis_ = Basis::kVoltage;
    fullAtMah_ = counted - used;
  } else if (std::abs(moved) > capacity / kClearedShare) {
    // The gauge has counted the battery full and cleared its count, which
    // moves a count below zero up, not down.
    fullAtMah_ = counted;
  }
  usedMah_ = counted - fullAtMah_;
  if (usedMah_ < 0) {
    // Less is counted out than when the battery was full: it is full again.
    fullAtMah_ = counted;
    usedMah_ = 0;
  }
}

std::optional<std::uint8_t> BatteryLevel::Percent() const noexcept {
  if (basis_ == Basis::kNone || model_ == nullptr || model_->capacityMah == 0) {
    return std::nullopt;
  }
  const std::int32_t capacity = model_->capacityMah;
  const std::int32_t left = std::max<std::int32_t>(capacity - usedMah_, 0);
  return static_cast<std::uint8_t>(std::min<std::int32_t>(((left * 100) + (capacity / 2)) / capacity, 100));
}

}  // namespace bn::reader
