#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/date_time.h"

namespace bn::reader {

// Calendar time and streaks across books. The caller applies the page limit
// and tells us when a visit qualifies, including time before a pause.
class ReadingCalendar final {
 public:
  // Days are numbered from 1 (1 January 2000). Zero means no local date.
  static constexpr std::size_t kWeekDays = 7;
  static constexpr std::size_t kDays = 30;
  static constexpr std::uint32_t kSecondsPerDay = 86'400;
  static constexpr std::array<std::uint8_t, 8> kGoals = {0, 5, 10, 15, 20, 30, 45, 60};
  struct Day {
    std::uint64_t timeUs = 0;
    std::uint16_t number = 0;
    std::uint8_t goalMinutes = 0;
  };

  struct Week {
    std::uint64_t timeUs = 0;
    std::uint16_t current = 0;
    std::uint16_t longest = 0;
    std::uint8_t days = 0;
  };
  struct Interval {
    std::uint64_t since = 0;
    std::uint64_t timeUs = 0;
    bool qualifies = false;
  };

  void Start(const core::DateTime& local, std::uint64_t now) noexcept;
  bool Started() const noexcept { return localUs_ != 0; }
  bool GoalChanged() const noexcept { return goalChanged_; }
  void ChooseGoal(std::uint8_t minutes) noexcept;
  Day DayAt(std::uint64_t now, std::size_t daysAgo, const Interval& active) const noexcept;
  Week LastWeek(std::uint64_t now, const Interval& active) const noexcept;
  void AddInterval(const Interval& interval) noexcept;
  void DiscardPending() noexcept { FinishIntervals(0); }
  void ClearHistory() noexcept;

 private:
  friend class StatsStore;
  static constexpr std::uint64_t kDayUs = std::uint64_t{kSecondsPerDay} * 1'000'000;
  static constexpr std::uint16_t kLastDay = 36'525;
  struct Record {
    std::uint64_t timeUs = 0;
    // Pauses can split a visit before it qualifies for credit.
    std::uint32_t pendingUs = 0;
    std::uint16_t number = 0;
  };
  std::uint64_t LocalTime(std::uint64_t now) const noexcept;
  // Credit pending time through the final date of the interval, or discard it at zero.
  void FinishIntervals(std::uint16_t through) noexcept;

  struct Streak {
    std::uint16_t last = 0;
    std::uint16_t length = 0;
    std::uint16_t longest = 0;
    Streak Through(std::uint16_t today) const noexcept;
    void Include(std::uint16_t number) noexcept;
  };
  void RestoreStreak(std::uint16_t last, std::uint16_t length, std::uint16_t longest) noexcept;
  void UpdateStreak(std::uint16_t through) noexcept;
  Streak streak_;
  std::array<Record, kDays> days_{};
  std::uint64_t localUs_ = 0;
  std::uint64_t anchorUs_ = 0;
  std::uint8_t goalMinutes_ = 0;
  bool goalChanged_ = false;
  bool daysLoaded_ = false;
  bool daysChanged_ = false;
};

}  // namespace bn::reader
