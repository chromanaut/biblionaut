#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "core/power.h"

namespace bn::reader {

// Calculates how much of the battery's charge is left, as a percentage
// (docs/power.md, How much charge is left). It uses the best source that the
// device has:
//
// - A gauge that counts the charge (core::BatteryCurrent::countedOutMah). The
//   level is 100% when the charge is done, or when the gauge clears its count,
//   and then follows the count. Until the first full charge, the level starts
//   from the battery's voltage. It does not start while the battery charges,
//   because charging raises the voltage.
// - A gauge that calculates a percentage from a profile of this battery
//   (core::Power::GaugePercent()).
// - The battery's voltage, if nothing counts the charge. There is no level
//   while the battery charges, until the charge is done.
//
// A gauge can fail to answer. Once a gauge has supplied the level, Update()
// ignores a reading without that gauge's value.
//
// Used by one task.
class BatteryLevel {
 public:
  // The source of the level.
  enum class Basis : std::uint8_t {
    kNone,          // There is no level yet.
    kVoltage,       // The gauge's count, from a start that the voltage gave.
    kFull,          // The gauge's count since the last full charge. Without a count: the charge is done.
    kVoltageAlone,  // The voltage, because nothing counts the charge.
    kGauge,         // The gauge's percentage.
  };

  // The values that the device reported at one moment.
  struct Reading {
    // The gauge's count (core::BatteryCurrent), if a gauge counts.
    std::optional<std::int16_t> countedOutMah = std::nullopt;
    // The gauge's percentage (core::Power::GaugePercent()), if it has one.
    std::optional<std::uint8_t> gaugePercent = std::nullopt;
    std::uint16_t millivolts = 0;  // The battery's voltage.
    bool charging = false;         // Whether the battery charges, or external power is present.
    bool chargeDone = false;       // Whether the charge is done.
  };

  // For kVoltageAlone, the level is that of the median of this many readings,
  // so that a moment of heavy load does not change it.
  static constexpr std::size_t kVoltages = 5;
  // For kVoltageAlone, the level rises only by at least this many percent, so
  // that it does not follow the noise of the readings.
  static constexpr std::int32_t kLeastRise = 5;

  // Combines the values from a device's port. A current into the battery counts
  // as charging, because some ports cannot detect external power.
  static Reading ReadingOf(const core::BatteryReading& voltage, const core::BatteryCurrent& current,
                           std::optional<std::uint8_t> gaugePercent, bool externalPower, bool chargeDone) noexcept;

  // `model` must outlive this object. If `model` is null or has no capacity,
  // Percent() always returns none.
  explicit BatteryLevel(const core::BatteryModel* model) noexcept : model_(model) {}

  // Updates the level from `reading`. Call this often enough that the count
  // moves by at most a quarter of the capacity between two calls. Update() takes
  // a larger move to mean that the gauge has cleared its count.
  void Update(const Reading& reading) noexcept;

  // Returns the level, from 0 to 100, or none if there is no level.
  std::optional<std::uint8_t> Percent() const noexcept;
  Basis From() const noexcept { return basis_; }
  // Returns whether the level follows a gauge's count.
  bool Counts() const noexcept { return counting_; }
  // Returns the charge used since the battery was full. Returns 0 if there is
  // no level, or if nothing counts the charge.
  std::uint32_t UsedMah() const noexcept { return static_cast<std::uint32_t>(usedMah_); }

  // Returns the percentage for `millivolts` from the model's table,
  // interpolated between its points. Returns 0 or 100 outside the table.
  static std::uint8_t PercentAtVoltage(const core::BatteryModel& model, std::uint16_t millivolts) noexcept;

 private:
  // Updates a level that follows a gauge's count.
  void Count(std::int16_t countedOutMah, const Reading& reading) noexcept;
  // Updates a level that comes from the voltage alone.
  void FollowVoltage(const Reading& reading) noexcept;

  const core::BatteryModel* model_;
  Basis basis_ = Basis::kNone;
  bool counting_ = false;
  std::int32_t countedMah_ = 0;  // The gauge's count, continued across its wraps.
  std::int16_t lastCountMah_ = 0;
  // The value of countedMah_ when the battery was full. If the level started
  // from the voltage, this is an estimate, and can be negative.
  std::int32_t fullAtMah_ = 0;
  std::int32_t usedMah_ = 0;  // Never negative.
  std::uint8_t percent_ = 0;  // The level if nothing counts the charge.
  // A ring of the last voltages. The unused places are 0.
  std::array<std::uint16_t, kVoltages> voltages_{};
  std::size_t voltageCount_ = 0;
  std::size_t nextVoltage_ = 0;
};

}  // namespace bn::reader
