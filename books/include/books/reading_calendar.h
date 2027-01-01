#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/date_time.h"

namespace bn::reader {

// Assigns reading time to local dates, and keeps the daily goal and the streaks
// (docs/reading-stats.md, Daily reading). ReadingStats owns it, and applies the
// limits for a visit before it passes an interval.
//
// Every `now` is a time of the monotonic clock in microseconds. Without
// Start(), the calendar has no date, and its functions return empty results.
class ReadingCalendar final {
 public:
  static constexpr std::size_t kWeekDays = 7;
  // How many days the calendar keeps.
  static constexpr std::size_t kDays = 30;
  static constexpr std::uint32_t kSecondsPerDay = 86'400;
  // The goals that the reader can choose, in minutes. 0 is no goal.
  static constexpr std::array<std::uint8_t, 8> kGoals = {0, 5, 10, 15, 20, 30, 45, 60};
  struct Day {
    std::uint64_t timeUs = 0;
    std::uint16_t number = 0;  // Counts from 1, which is 1 January 2000. 0 is no day.
    std::uint8_t goalMinutes = 0;
  };

  // The last seven days, today included, and the streaks in days.
  struct Week {
    std::uint64_t timeUs = 0;
    std::uint16_t current = 0;  // The current streak.
    std::uint16_t longest = 0;  // The longest streak.
    std::uint8_t days = 0;      // How many of the seven days have reading time.
  };
  // A part of a visit in which the reader saw the page without a pause.
  struct Interval {
    std::uint64_t since = 0;
    std::uint64_t timeUs = 0;  // At most what is left of the limit for the visit.
    bool qualifies = false;    // Whether the visit has reached ReadingStats::kMinimumUs.
  };

  // Sets the local time. Does nothing if `local` is not a valid time.
  void Start(const core::DateTime& local, std::uint64_t now) noexcept;
  bool Started() const noexcept { return localUs_ != 0; }
  // Returns whether the card does not have the goal yet.
  bool GoalChanged() const noexcept { return goalChanged_; }
  // Sets the goal. Does nothing before Start(), or if `minutes` is not in
  // kGoals.
  void ChooseGoal(std::uint8_t minutes) noexcept;
  // Return the figures of a day and of the week, with `active`, the interval
  // that has not ended yet.
  Day DayAt(std::uint64_t now, std::size_t daysAgo, const Interval& active) const noexcept;
  Week LastWeek(std::uint64_t now, const Interval& active) const noexcept;
  // Adds an interval that has ended. Its time stays pending until an interval
  // of the same visit qualifies.
  void AddInterval(const Interval& interval) noexcept;
  // Discards the pending time of a visit that ended too early.
  void DiscardPending() noexcept { FinishIntervals(0); }
  void ClearHistory() noexcept;

 private:
  friend class StatsStore;
  static constexpr std::uint64_t kDayUs = std::uint64_t{kSecondsPerDay} * 1'000'000;
  static constexpr std::uint16_t kLastDay = 36'525;
  struct Record {
    std::uint64_t timeUs = 0;
    // The time of a visit that does not qualify yet.
    std::uint32_t pendingUs = 0;
    std::uint16_t number = 0;
  };
  std::uint64_t LocalTime(std::uint64_t now) const noexcept;
  // Credits the pending time. `through` is the last day of the interval, or 0
  // to discard the time.
  void FinishIntervals(std::uint16_t through) noexcept;

  struct Streak {
    std::uint16_t last = 0;    // The last day read.
    std::uint16_t length = 0;  // The length of the run that ends on that day.
    std::uint16_t longest = 0;
    // Returns the streak without the days after `today`.
    Streak Through(std::uint16_t today) const noexcept;
    // Adds a day read. Call this in the order of the dates.
    void Include(std::uint16_t number) noexcept;
  };
  // Combines the streak in the daily file with the reading since startup.
  void RestoreStreak(std::uint16_t last, std::uint16_t length, std::uint16_t longest) noexcept;
  // Adds the recorded days up to `through` to the streak.
  void UpdateStreak(std::uint16_t through) noexcept;
  Streak streak_;
  std::array<Record, kDays> days_{};  // Each day at its number modulo kDays.
  // The local time that Start() received, in microseconds from the start of day
  // 0, and the monotonic time at that moment.
  std::uint64_t localUs_ = 0;
  std::uint64_t anchorUs_ = 0;
  std::uint8_t goalMinutes_ = 0;
  bool goalChanged_ = false;
  bool daysLoaded_ = false;
  bool daysChanged_ = false;
};

}  // namespace bn::reader
