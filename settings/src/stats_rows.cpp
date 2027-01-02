#include "settings/stats_rows.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

#include "books/book_progress.h"
#include "books/reading_calendar.h"
#include "books/reading_stats.h"
#include "core/date_time.h"
#include "ui/menu.h"

namespace bn::reader {
namespace {

std::string DayCount(std::uint16_t days) { return std::to_string(days) + (days == 1 ? " day" : " days"); }

}  // namespace

std::string DurationText(std::uint64_t us) {
  const auto minutes = us / kMinuteUs;
  if (minutes == 0) {
    return std::to_string(us / 1'000'000) + " sec";
  }
  if (minutes < 60) {
    return std::to_string(minutes) + " min";
  }
  return std::to_string(minutes / 60) + "h " + std::to_string(minutes % 60) + "m";
}

std::string GoalLabel(std::uint8_t minutes) { return minutes == 0 ? "Off" : std::to_string(minutes) + " min"; }

ui::MenuText GoalLink(ReadingStats::Day today) {
  return {.label = kGoalTitle, .value = GoalLabel(today.goalMinutes), .opens = true};
}

ui::MenuItem GoalItem(ReadingStats::Day today, std::size_t index) {
  return {.kind = ui::MenuItem::Kind::kOption, .current = ReadingCalendar::kGoals[index] == today.goalMinutes};
}

ui::MenuText ResetLink(bool cleared) {
  return {.label = "All history", .value = cleared ? "Cleared" : "", .opens = true};
}

ui::MenuItem ResetItem(std::size_t index) noexcept {
  return index == 0 ? ui::MenuItem{.tall = true} : ui::MenuItem{.second = true, .third = true};
}

ui::MenuText ResetText(std::size_t index, bool book, bool failed) {
  if (index == 0) {
    return {.label = "Cancel"};
  }
  return {.label = book ? "Reset this book" : "Clear all history",
          .second = book ? "Time, pages and speed" : "All books, days and streaks",
          .third = failed ? kSaveFailed : "Keeps your reading position"};
}

ui::MenuText DayText(ReadingStats::Day day, std::size_t daysAgo) {
  if (day.number == 0) {
    return {};
  }
  ui::MenuText row{.label = "Today", .value = DurationText(day.timeUs)};
  if (daysAgo == 1) {
    row.label = "Yesterday";
  } else if (daysAgo > 1) {
    const auto date = core::TimeAfter2000((day.number - 1U) * ReadingCalendar::kSecondsPerDay);
    row.label.assign(core::TextOfTime(date).data(), 10);
  }
  if (day.goalMinutes != 0) {
    row.percent = BookProgress::PercentOf(day.timeUs, day.goalMinutes * kMinuteUs);
    if (daysAgo == 0 && row.percent == 100) {
      row.label = "Today (goal met)";
    }
  }
  return row;
}

ui::MenuText WeekText(ReadingStats::Week week, std::size_t index) {
  switch (index) {
    case kWeekTime:
      return {.label = "Time", .value = DurationText(week.timeUs)};
    case kDaysRead:
      return {.label = "Days read", .value = std::to_string(week.days)};
    case kCurrentStreak:
      return {.label = "Current", .value = DayCount(week.current)};
    case kLongestStreak:
      return {.label = "Longest", .value = DayCount(week.longest)};
    default:
      return {};
  }
}

ui::MenuText TotalText(const ReadingStats::Snapshot& totals, StatsTotal total) {
  const auto& session = totals.session;
  switch (total) {
    case StatsTotal::kLifetimeTime:
      return {.label = "Time", .value = DurationText(totals.lifetime.timeUs)};
    case StatsTotal::kLifetimePages:
      return {.label = "Pages", .value = std::to_string(totals.lifetime.pages)};
    case StatsTotal::kLifetimeFinished:
      return {.label = "Books finished", .value = std::to_string(totals.lifetime.finished)};
    case StatsTotal::kSessionTime:
      return {.label = "Time", .value = DurationText(session.timeUs)};
    case StatsTotal::kSessionPages:
      return {.label = "Pages", .value = std::to_string(session.pages)};
  }
  return {};
}

std::size_t HistoryCount(ReadingStats::Day today) noexcept {
  return kHistoryTotals + std::min<std::size_t>(ReadingCalendar::kDays, today.number);
}

ui::MenuText HistoryLink() { return {.label = kHistoryTitle, .opens = true}; }

}  // namespace bn::reader
