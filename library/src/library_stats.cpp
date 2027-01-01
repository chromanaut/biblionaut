#include "library/library_stats.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "books/book_shelf.h"
#include "books/reading_calendar.h"
#include "books/reading_stats.h"
#include "settings/stats_rows.h"
#include "ui/menu.h"

namespace bn::reader {
namespace {

// The book's menu shows more rows, about the open book.
constexpr std::array kLibraryTotals = {StatsTotal::kLifetimeTime, StatsTotal::kLifetimePages,
                                       StatsTotal::kLifetimeFinished, StatsTotal::kSessionTime,
                                       StatsTotal::kSessionPages};
// The daily rows follow the totals, and begin with the goal.
constexpr std::size_t kDailyGoal = kLibraryTotals.size();

}  // namespace

LibraryStats::LibraryStats(ReadingStats& reading, std::uint64_t now, BookShelf* shelf) noexcept
    : reading_(&reading), shelf_(shelf), now_(now) {
  // Choose the layout only once, so that the row that opens the reset is still
  // there afterward to report the success. Also look for a streak, because the
  // daily records can survive the loss of the file with the lifetime totals,
  // and even one day of reading is a streak.
  const auto totals = reading.Read(now).lifetime;
  if (totals.timeUs != 0 || totals.pages != 0 || totals.finished != 0 ||
      (reading.HasCalendar() && reading.LastWeek(now).longest != 0)) {
    state_ = State::kHistory;
  }
}

std::size_t LibraryStats::SummaryStart() const noexcept {
  return kDailyGoal + kFirstDayRow + std::min<std::size_t>(ReadingCalendar::kWeekDays, reading_->DayAt(now_, 0).number);
}

std::size_t LibraryStats::ResetRow() const noexcept {
  return reading_->HasCalendar() ? SummaryStart() + kWeekRows : kLibraryTotals.size();
}

std::string LibraryStats::Title(std::uint16_t list) const {
  switch (list) {
    case kGoal:
      return failed_ ? kSaveFailed : kGoalTitle;
    case kResetAll:
      return kClearTitle;
    case kHistory:
      return kHistoryTitle;
    default:
      return kStatisticsTitle;
  }
}

ui::MenuAfter LibraryStats::Choose(std::uint16_t list, std::size_t index) noexcept {
  if (list == kStats || !reading_) {
    return ui::MenuAfter::kClose;
  }
  if (list == kGoal) {
    failed_ = shelf_ == nullptr || !shelf_->SetGoal(*reading_, ReadingCalendar::kGoals[index]);
  } else if (list == kResetAll && index != 0) {
    cleared_ = shelf_ != nullptr && shelf_->ResetStats(*reading_, ReadingStats::Scope::kAll);
    failed_ = !cleared_;
  } else {
    return ui::MenuAfter::kUp;
  }
  return failed_ ? ui::MenuAfter::kStay : ui::MenuAfter::kUp;
}

std::size_t LibraryStats::Count(std::uint16_t list) const noexcept {
  if (!reading_) {
    return 1;
  }
  if (list == kHistory) {
    return HistoryCount(reading_->DayAt(now_, 0));
  }
  if (list == kGoal) {
    return ReadingCalendar::kGoals.size();
  }
  if (list == kResetAll) {
    return 2;
  }
  if (state_ == State::kEmpty) {
    return reading_->HasCalendar() ? 2 : 1;
  }
  return ResetRow() + 1;
}

ui::MenuItem LibraryStats::ItemAt(std::uint16_t list, std::size_t index) const noexcept {
  if (state_ == State::kReadFailed) {
    return {.second = true};
  }
  if (list == kHistory) {
    return {.bar = index >= kHistoryTotals, .figure = true};
  }
  if (list == kGoal) {
    return GoalItem(reading_->DayAt(now_, 0), index);
  }
  if (list == kResetAll) {
    return {.second = index == 1, .third = index == 1};
  }
  if (state_ == State::kEmpty) {
    if (index == 0) {
      return {};
    }
    return {.kind = ui::MenuItem::Kind::kList, .list = kGoal};
  }
  if (index == ResetRow()) {
    return {.kind = ui::MenuItem::Kind::kList, .list = kResetAll, .heading = true};
  }
  if (index == kDailyGoal) {
    return {.kind = ui::MenuItem::Kind::kList, .list = kGoal, .heading = true};
  }
  if (index == kDailyGoal + kHistoryLinkRow) {
    return {.kind = ui::MenuItem::Kind::kList, .list = kHistory};
  }
  if (index < kDailyGoal) {
    return {.heading =
                kLibraryTotals[index] == StatsTotal::kLifetimeTime || kLibraryTotals[index] == StatsTotal::kSessionTime,
            .figure = true};
  }
  const auto start = SummaryStart();
  return {.bar = index >= kDailyGoal + kFirstDayRow && index < start,
          .heading = index == start || index == start + kCurrentStreak,
          .figure = true};
}

ui::MenuHeading LibraryStats::HeadingAt(std::size_t index) const {
  if (state_ != State::kHistory) {
    return {};
  }
  if (index < kDailyGoal) {
    switch (kLibraryTotals[index]) {
      case StatsTotal::kLifetimeTime:
        return {.text = "Lifetime"};
      case StatsTotal::kSessionTime:
        return {.text = "This session"};
      default:
        return {};
    }
  }
  if (index == ResetRow()) {
    return {.text = kManageTitle};
  }
  if (index == kDailyGoal) {
    return {.text = kDailyTitle};
  }
  const auto start = SummaryStart();
  if (index == start) {
    return {.text = "Last 7 days"};
  }
  if (index == start + kCurrentStreak) {
    return {.text = "Reading streaks"};
  }
  return {};
}

ui::MenuText LibraryStats::TextAt(std::uint16_t list, std::size_t index) const {
  if (state_ == State::kReadFailed) {
    return {.label = "Cannot read statistics", .second = "Check the memory card."};
  }
  if (state_ == State::kEmpty && list == kStats) {
    if (index == 0) {
      return {.label = "No reading history"};
    }
    return GoalLink(reading_->DayAt(now_, 0));
  }
  if (list == kHistory) {
    return HistoryText(index, [this](std::size_t ago) { return reading_->DayAt(now_, ago); });
  }
  if (list == kGoal) {
    return {.label = GoalLabel(ReadingCalendar::kGoals[index])};
  }
  if (list == kResetAll) {
    return ResetText(index, false, failed_);
  }
  if (index == ResetRow()) {
    return ResetLink(cleared_);
  }
  if (index == kDailyGoal + kHistoryLinkRow) {
    return HistoryLink();
  }
  if (index < kDailyGoal) {
    return TotalText(reading_->Read(now_), kLibraryTotals[index]);
  }
  if (index == kDailyGoal) {
    return GoalLink(reading_->DayAt(now_, 0));
  }
  if (const auto start = SummaryStart(); index >= start) {
    return WeekText(reading_->LastWeek(now_), index - start);
  }
  const auto ago = index - kDailyGoal - kFirstDayRow;
  return DayText(reading_->DayAt(now_, ago), ago);
}

}  // namespace bn::reader
