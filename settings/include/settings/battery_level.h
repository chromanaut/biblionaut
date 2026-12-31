#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "core/power.h"

namespace bn::reader {

// How much of the battery's charge is left, as a percentage. It works in one
// of three ways, by what the device reports (docs/power.md, How much charge
// is left).
//
// Where a gauge counts the battery's charge (core::BatteryCurrent's
// countedOutMah), the level counts from the last time the battery was full,
// using what the port knows of the battery (core::BatteryModel). It does not
// use the gauge's own percentage, which depends on settings that a board's
// maker may never have given the gauge. When the charge is done, the level is
// 100%. From then on it falls by the charge that the gauge counts out of the
// battery, as a share of the model's capacity, and rises by the charge that
// the gauge counts back in.
//
// Until the first full charge, that level starts from the battery's voltage,
// by the model's table, and counts from there. It does not start that way
// while the battery charges, because a battery that is charging reads a
// higher voltage than its charge gives; it then has no level until the charge
// is done or the charging stops.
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
// Where a gauge works out the percentage from a profile of this battery
// (core::Power::GaugePercent()), the level is that percentage.
//
// Where nothing counts the charge, the level is what the model's table gives
// for the battery's voltage. It uses the median of the last kVoltages
// readings, so that a moment of heavy load does not move it. It falls with
// that median, and rises only when the median gives at least kLeastRise
// percent more, so that it does not go up and down with the noise of the
// readings. While the battery charges there is no level, until the charge is
// done.
//
// A gauge can fail to answer. Once a gauge has given the level, a reading
// without that gauge's value changes nothing.
//
// Used by one task.
class BatteryLevel {
 public:
  // Where the level comes from.
  enum class Basis : std::uint8_t {
    kNone,          // There is no level yet.
    kVoltage,       // Counted from a start that the battery's voltage gave.
    kFull,          // Counted from the last full charge; where nothing counts, the charge is done now.
    kVoltageAlone,  // The battery's voltage: nothing counts the charge.
    kGauge,         // The percentage that the gauge works out.
  };

  // What the device reported at one moment.
  struct Reading {
    // The gauge's count (core::BatteryCurrent), if a gauge counts.
    std::optional<std::int16_t> countedOutMah = std::nullopt;
    // The gauge's percentage (core::Power::GaugePercent()), if it has one.
    std::optional<std::uint8_t> gaugePercent = std::nullopt;
    std::uint16_t millivolts = 0;  // The battery's voltage.
    bool charging = false;         // Whether the battery charges, or external power is present.
    bool chargeDone = false;       // Whether the charge is done.
  };

  // How many readings of the voltage the median covers, where the level
  // comes from the voltage alone.
  static constexpr std::size_t kVoltages = 5;
  // The least that such a level rises by, in percent.
  static constexpr std::int32_t kLeastRise = 5;

  // The reading that a device's answers make. A current into the battery
  // counts as charging, even where the port cannot tell that external power
  // is present.
  static Reading ReadingOf(const core::BatteryReading& voltage, const core::BatteryCurrent& current,
                           std::optional<std::uint8_t> gaugePercent, bool externalPower, bool chargeDone) noexcept;

  // `model` must outlive this object. With no model, or one with no
  // capacity, there is never a level.
  explicit BatteryLevel(const core::BatteryModel* model) noexcept : model_(model) {}

  // Takes a reading. Call it as often as the level should follow the
  // battery; nothing changes between calls.
  void Update(const Reading& reading) noexcept;

  // The level, from 0 to 100; none before there is one.
  std::optional<std::uint8_t> Percent() const noexcept;
  Basis From() const noexcept { return basis_; }
  // Whether the level counts the charge that a gauge measures.
  bool Counts() const noexcept { return counting_; }
  // The charge counted out of the battery since it was full, by the level's
  // reckoning; 0 while there is no level, and where nothing counts.
  std::uint32_t UsedMah() const noexcept { return static_cast<std::uint32_t>(usedMah_); }

  // The percentage that the model's table gives for `millivolts`: between
  // two of its points, in proportion to the distance between them; 0 at or
  // below its first point and 100 at or above its last.
  static std::uint8_t PercentAtVoltage(const core::BatteryModel& model, std::uint16_t millivolts) noexcept;

 private:
  // Takes a reading for a level that counts,
  void Count(std::int16_t countedOutMah, const Reading& reading) noexcept;
  // and for one that comes from the voltage alone.
  void FollowVoltage(const Reading& reading) noexcept;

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
  // The level where nothing counts, and the last voltages, of which
  // `voltageCount_` are filled, the others are 0, and `nextVoltage_` is
  // overwritten next.
  std::uint8_t percent_ = 0;
  std::array<std::uint16_t, kVoltages> voltages_{};
  std::size_t voltageCount_ = 0;
  std::size_t nextVoltage_ = 0;
};

}  // namespace bn::reader
