#pragma once

#include <cstdint>
#include <optional>

#include "core/power.h"

namespace bn::reader {

// How much of the battery's charge is left, as a percentage, worked out from
// the charge that the battery's gauge counts (core::BatteryCurrent's
// countedOutMah) and from what the port knows of the battery
// (core::BatteryModel). It does not use the gauge's own percentage, which
// depends on settings that a board's maker may never have given the gauge
// (docs/power.md, How much charge is left).
//
// The level counts from the last time the battery was full. When the charger
// reports the charge done, the level is 100%. From then on it falls by the
// charge that the gauge counts out of the battery, as a share of the model's
// capacity, and rises by the charge that the gauge counts back in.
//
// Until the first such report, the level starts from the battery's voltage,
// by the model's table, and counts from there. It does not start that way
// while external power is present, because a battery that is charging reads
// a higher voltage than its charge gives; it then has no level until the
// charger reports the charge done, or the external power goes.
//
// If the gauge counts less out of the battery than it had when the battery
// was full, the gauge has counted the battery as full by itself and cleared
// its count, or the battery has taken more charge than a start from the
// voltage assumed. The level is then 100%, and counts from there. A clear
// moves a count below zero up instead, so the level is also 100% after the
// count moves by more than a quarter of the capacity between two readings,
// far more than the battery's current moves it in that time.
//
// The gauge's count is 16 bits and wraps (core::BatteryCurrent). The level
// follows the change from one reading to the next, the shorter way around,
// so it counts correctly across a wrap as long as the count moves less than
// 32,768 mAh between two readings.
//
// Used by one task.
class BatteryLevel {
 public:
  // Where the level counts from.
  enum class Basis : std::uint8_t {
    kNone,     // There is no level yet.
    kVoltage,  // A start that the battery's voltage gave.
    kFull,     // The last time the charger reported the charge done.
  };

  // What the device reported at one moment.
  struct Reading {
    std::int16_t countedOutMah = 0;  // The gauge's count (core::BatteryCurrent).
    std::uint16_t millivolts = 0;    // The battery's voltage.
    bool external = false;           // Whether external power is present.
    bool chargeDone = false;         // Whether the charger reports the charge done.
  };

  // `model` must outlive this object. With no model, or one with no
  // capacity, there is never a level.
  explicit BatteryLevel(const core::BatteryModel* model) noexcept : model_(model) {}

  // Takes a reading. Call it as often as the level should follow the
  // battery; nothing changes between calls.
  void Update(const Reading& reading) noexcept;

  // The level, from 0 to 100; none before there is one.
  std::optional<std::uint8_t> Percent() const noexcept;
  Basis From() const noexcept { return basis_; }
  // The charge counted out of the battery since it was full, by the level's
  // reckoning; 0 while there is no level.
  std::uint32_t UsedMah() const noexcept { return static_cast<std::uint32_t>(usedMah_); }

  // The percentage that the model's table gives for `millivolts`: between
  // two of its points, in proportion to the distance between them; 0 at or
  // below its first point and 100 at or above its last.
  static std::uint8_t PercentAtVoltage(const core::BatteryModel& model, std::uint16_t millivolts) noexcept;

 private:
  const core::BatteryModel* model_;
  Basis basis_ = Basis::kNone;
  // The gauge's count, followed across its wraps; and its last reading.
  bool counting_ = false;
  std::int32_t countedMah_ = 0;
  std::int16_t lastCountMah_ = 0;
  // The gauge's count when the battery was full, or when it would have been
  // by the voltage's reckoning, which can make it negative.
  std::int32_t fullAtMah_ = 0;
  std::int32_t usedMah_ = 0;  // Never negative.
};

}  // namespace bn::reader
