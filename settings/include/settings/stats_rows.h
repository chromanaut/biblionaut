#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "books/reading_calendar.h"
#include "books/reading_stats.h"
#include "ui/menu.h"

// The rows of the reading statistics, for the two menus that show them: the
// book menu (reader/book_menu.h) and the Stats tab (library/library_stats.h).
// Each menu chooses its rows and their order.

namespace bn::reader {

inline constexpr std::uint64_t kMinuteUs = 60'000'000;

inline constexpr const char* kDailyTitle = "Daily reading";
inline constexpr const char* kGoalTitle = "Daily goal";
inline constexpr const char* kHistoryTitle = "Last 30 days";
inline constexpr const char* kStatisticsTitle = "Reading statistics";
inline constexpr const char* kManageTitle = "Manage statistics";
inline constexpr const char* kClearTitle = "Clear all history?";
inline constexpr const char* kSaveFailed = "Save failed. Try again.";

// Returns a length of time, such as "45 sec", "12 min", or "3h 20m".
std::string DurationText(std::uint64_t us);
// Returns a daily goal, such as "20 min" or "Off".
std::string GoalLabel(std::uint8_t minutes);
// Return the row that opens the list of goals, and row `index` of that list
// (ReadingCalendar::kGoals). The text of the latter is GoalLabel().
ui::MenuText GoalLink(ReadingStats::Day today);
ui::MenuItem GoalItem(ReadingStats::Day today, std::size_t index);

// Return the row that opens the question whether to clear all history, and the
// answers to such a question: row 0 cancels, and row 1 clears one book or all
// of them. `failed` is whether the last attempt to save failed.
//
// On a touch screen, row 0 covers the places of the first two rows of the
// previous list. "All history" is the second row in the book's menu, so another
// tap in the same place cancels.
ui::MenuText ResetLink(bool cleared);
ui::MenuItem ResetItem(std::size_t index) noexcept;
ui::MenuText ResetText(std::size_t index, bool book, bool failed);

// A total of the session, or of all books.
enum class StatsTotal : std::uint8_t { kSessionTime, kSessionPages, kLifetimeTime, kLifetimePages, kLifetimeFinished };
ui::MenuText TotalText(const ReadingStats::Snapshot& totals, StatsTotal total);

// Both menus show the daily rows in this order: the goal, the link to the last
// 30 days, a row for each of the last seven days from today back, and the rows
// of WeekRow.
inline constexpr std::size_t kHistoryLinkRow = 1;
inline constexpr std::size_t kFirstDayRow = 2;
ui::MenuText HistoryLink();
// Returns the row of the day `daysAgo` days before today, or an empty row if
// `day` is none.
ui::MenuText DayText(ReadingStats::Day day, std::size_t daysAgo);
// The rows about the last seven days and the streaks.
enum WeekRow : std::uint8_t { kWeekTime, kDaysRead, kCurrentStreak, kLongestStreak, kWeekRows };
ui::MenuText WeekText(ReadingStats::Week week, std::size_t index);

// The list of the last 30 days: two totals, then a row for each day.
inline constexpr std::size_t kHistoryTotals = 2;
std::size_t HistoryCount(ReadingStats::Day today) noexcept;
// Returns row `index` of that list. `dayAt(ago)` must return the day `ago` days
// before today.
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
