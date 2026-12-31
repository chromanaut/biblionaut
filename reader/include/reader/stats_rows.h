#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "reader/reading_calendar.h"
#include "reader/reading_stats.h"
#include "ui/menu.h"

// The rows of reading statistics that two menus show: the book's menu
// (reader/book_menu.h) and the library's Stats tab (reader/library_stats.h).
// Each menu chooses its rows and their order, and these functions return what
// a row shows. Neither menu includes the other.

namespace bn::reader {

inline constexpr std::uint64_t kMinuteUs = 60'000'000;

inline constexpr const char* kDailyTitle = "Daily reading";
inline constexpr const char* kGoalTitle = "Daily goal";
inline constexpr const char* kHistoryTitle = "Last 30 days";
inline constexpr const char* kStatisticsTitle = "Reading statistics";
inline constexpr const char* kManageTitle = "Manage statistics";
inline constexpr const char* kClearTitle = "Clear all history?";
inline constexpr const char* kSaveFailed = "Save failed. Try again.";

// A length of time, such as "45 sec", "12 min" or "3h 20m".
std::string DurationText(std::uint64_t us);
// A daily goal, or "Off".
std::string GoalLabel(std::uint8_t minutes);
// The row that opens the list of goals, and row `index` of that list
// (ReadingCalendar::kGoals), whose text is GoalLabel().
ui::MenuText GoalLink(ReadingStats::Day today);
ui::MenuItem GoalItem(ReadingStats::Day today, std::size_t index);

// The row that opens the question whether to clear all history, and the two rows
// that answer such a question: Cancel, and then clear, for one book or for all.
// `failed` is whether the last try could not save.
ui::MenuText ResetLink(bool cleared);
ui::MenuText ResetText(std::size_t index, bool book, bool failed);

// A total of the session or of all reading.
enum class StatsTotal : std::uint8_t { kSessionTime, kSessionPages, kLifetimeTime, kLifetimePages, kLifetimeFinished };
ui::MenuText TotalText(const ReadingStats::Snapshot& totals, StatsTotal total);

// Both menus list the daily rows in this order: the goal, the row that opens the
// last 30 days, a row for each of the last days from today back, and the
// WeekRow rows.
inline constexpr std::size_t kHistoryLinkRow = 1;
inline constexpr std::size_t kFirstDayRow = 2;
ui::MenuText HistoryLink();
// The row of a day, `daysAgo` days before today; empty if there is no such day.
ui::MenuText DayText(ReadingStats::Day day, std::size_t daysAgo);
// The rows about the last seven days and the streaks.
enum WeekRow : std::uint8_t { kWeekTime, kDaysRead, kCurrentStreak, kLongestStreak, kWeekRows };
ui::MenuText WeekText(ReadingStats::Week week, std::size_t index);

// The list of the last 30 days: two totals, then a row for each day.
inline constexpr std::size_t kHistoryTotals = 2;
std::size_t HistoryCount(ReadingStats::Day today) noexcept;
// Row `index` of that list. `dayAt(ago)` returns the day `ago` days before today.
// Computes the totals only for their two rows, and formats a date only when its
// row is shown.
ui::MenuText HistoryText(std::size_t index, const auto& dayAt) {
  if (index >= kHistoryTotals) {
    const auto ago = index - kHistoryTotals;
    return DayText(dayAt(ago), ago);
  }
  std::uint64_t timeUs = 0;
  std::size_t days = 0;
  for (std::size_t ago = 0; ago < ReadingCalendar::kDays; ++ago) {
    const auto day = dayAt(ago);
    if (day.timeUs != 0) {
      timeUs += day.timeUs;
      ++days;
    }
  }
  if (index == 0) {
    return {.label = "Time", .value = DurationText(timeUs)};
  }
  return {.label = "Days read", .value = std::to_string(days)};
}

}  // namespace bn::reader
