#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "core/date_time.h"
#include "reader/book_menu.h"
#include "reader/book_progress.h"
#include "reader/book_shelf.h"
#include "reader/library_stats.h"
#include "reader/reading_calendar.h"
#include "reader/reading_stats.h"
#include "ui/menu.h"

namespace bn::reader {
namespace {

constexpr const char* kDailyTitle = "Daily reading";
constexpr const char* kGoalTitle = "Daily goal";
constexpr const char* kManageTitle = "Manage statistics";
constexpr const char* kStatisticsTitle = "Reading statistics";
constexpr const char* kClearTitle = "Clear all history?";
constexpr const char* kSaveFailed = "Save failed. Try again.";
enum Statistic : std::uint8_t {
  kSessionTime,
  kSessionPages,
  kBookTime,
  kBookPages,
  kProgress,
  kSpeed,
  kChapterLeft,
  kBookLeft,
  kLifetimeTime,
  kLifetimePages,
  kLifetimeFinished,
  kManageStats,
  kStatisticCount
};
constexpr std::uint64_t kMinuteUs = 60'000'000;

std::string Duration(std::uint64_t us) {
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
  ui::MenuText row{.label = "Today", .value = Duration(day.timeUs)};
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

enum Summary : std::uint8_t { kWeekTime, kDaysRead, kCurrentStreak, kLongestStreak, kSummaryCount };

std::string DayCount(std::uint16_t days) { return std::to_string(days) + (days == 1 ? " day" : " days"); }

ui::MenuText WeekText(ReadingStats::Week week, std::size_t index) {
  switch (index) {
    case kWeekTime:
      return {.label = "Time", .value = Duration(week.timeUs)};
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

std::string TimeLeft(std::uint64_t characters, std::uint64_t usPerCharacter) {
  if (characters == 0) {
    return "Done";
  }
  if (usPerCharacter == 0) {
    return "Learning";
  }
  // Round an estimate to the nearest minute, keeping short passages distinct.
  if (characters > (UINT64_MAX - kMinuteUs / 2) / usPerCharacter) {
    return "Unavailable";
  }
  const auto us = characters * usPerCharacter;
  return us < kMinuteUs ? "<1 min" : "~" + Duration(us + kMinuteUs / 2);
}

ui::MenuText TotalText(const ReadingStats::Snapshot& totals, std::size_t index) {
  const auto& session = totals.session;
  switch (index) {
    case kLifetimeTime:
      return {.label = "Time", .value = Duration(totals.lifetime.timeUs)};
    case kLifetimePages:
      return {.label = "Pages", .value = std::to_string(totals.lifetime.pages)};
    case kLifetimeFinished:
      return {.label = "Books finished", .value = std::to_string(totals.lifetime.finished)};
    case kSessionTime:
      return {.label = "Time", .value = Duration(session.timeUs)};
    case kSessionPages:
      return {.label = "Pages", .value = std::to_string(session.pages)};
    default:
      return {};
  }
}

ui::MenuText StatisticAt(const BookMenu::Statistics& stats, std::size_t index) {
  const auto& book = stats.totals.book;
  const auto& page = stats.progress;
  switch (index) {
    case kLifetimeTime:
    case kLifetimePages:
    case kLifetimeFinished:
    case kSessionTime:
    case kSessionPages:
      return TotalText(stats.totals, index);
    case kBookTime:
      return {.label = "Time", .value = Duration(book.timeUs)};
    case kBookPages:
      return {.label = "Pages", .value = std::to_string(book.pages)};
    case kProgress:
      if (page.share) {
        return {.label = "Progress",
                .value = (page.share->exact ? "" : "~") + std::to_string(page.share->percent) + "%",
                .percent = page.share->percent};
      }
      return {.label = "Progress", .value = "Unavailable"};
    default:
      break;
  }
  const auto pace = stats.totals.PaceUsPerCharacter();
  switch (index) {
    case kSpeed:
      if (pace == 0) {
        return {.label = "Speed", .value = "Learning"};
      }
      if (pace > kMinuteUs) {
        return {.label = "Speed", .value = "<1 char/min"};
      }
      return {.label = "Speed", .value = std::to_string((kMinuteUs + pace / 2) / pace) + " chars/min"};
    case kChapterLeft:
      return {.label = "Chapter", .value = page.chapterLeft ? TimeLeft(*page.chapterLeft, pace) : "Unavailable"};
    case kBookLeft:
      return {.label = "Book", .value = page.share ? TimeLeft(page.bookLeft, pace) : "Unavailable"};
    default:
      return {};
  }
}

// The library skips the open book's progress, pace and reset actions.
constexpr std::array kLibraryTotals = {kLifetimeTime, kLifetimePages, kLifetimeFinished, kSessionTime, kSessionPages};
constexpr std::size_t kDailyGoal = kLibraryTotals.size();
constexpr std::size_t kHistoryLink = 1;  // Immediately after the daily goal.
constexpr std::size_t kFirstDay = kHistoryLink + 1;
constexpr std::size_t kHistoryTotals = 2;

std::size_t HistoryCount(ReadingStats::Day today) noexcept {
  return kHistoryTotals + std::min<std::size_t>(ReadingCalendar::kDays, today.number);
}

ui::MenuText HistoryLink() { return {.label = LibraryStats::kHistoryTitle, .opens = true}; }

// Both menus read the same paused calendar. Compute the totals only for
// their two rows, and format individual dates only as they come into view.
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
    return {.label = "Time", .value = Duration(timeUs)};
  }
  return {.label = "Days read", .value = std::to_string(days)};
}

}  // namespace

LibraryStats::LibraryStats(ReadingStats& reading, std::uint64_t now, BookShelf* shelf) noexcept
    : reading_(&reading), shelf_(shelf), now_(now) {
  // Keep the layout fixed until the tab reopens, so a reset can report
  // success on the row that opened it. Daily records can outlive a lost
  // lifetime file, and even one day of reading makes a streak.
  const auto totals = reading.Read(now).lifetime;
  if (totals.timeUs != 0 || totals.pages != 0 || totals.finished != 0 ||
      (reading.HasCalendar() && reading.LastWeek(now).longest != 0)) {
    state_ = State::kHistory;
  }
}

std::size_t LibraryStats::SummaryStart() const noexcept {
  return kDailyGoal + kFirstDay + std::min<std::size_t>(ReadingCalendar::kWeekDays, reading_->DayAt(now_, 0).number);
}

std::size_t LibraryStats::ResetRow() const noexcept {
  return reading_->HasCalendar() ? SummaryStart() + kSummaryCount : kLibraryTotals.size();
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
  if (!reading_) {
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
      return {.second = true};
    }
    return {.kind = ui::MenuItem::Kind::kList, .list = kGoal};
  }
  if (index == ResetRow()) {
    return {.kind = ui::MenuItem::Kind::kList, .list = kResetAll, .heading = true};
  }
  if (index == kDailyGoal) {
    return {.kind = ui::MenuItem::Kind::kList, .list = kGoal, .heading = true};
  }
  if (index == kDailyGoal + kHistoryLink) {
    return {.kind = ui::MenuItem::Kind::kList, .list = kHistory};
  }
  if (index < kDailyGoal) {
    return {.heading = kLibraryTotals[index] == kLifetimeTime || kLibraryTotals[index] == kSessionTime, .figure = true};
  }
  const auto start = SummaryStart();
  return {.bar = index >= kDailyGoal + kFirstDay && index < start,
          .heading = index == start || index == start + kCurrentStreak,
          .figure = true};
}

ui::MenuHeading LibraryStats::HeadingAt(std::size_t index) const {
  if (state_ != State::kHistory) {
    return {};
  }
  if (index < kDailyGoal) {
    switch (kLibraryTotals[index]) {
      case kLifetimeTime:
        return {.text = "Lifetime"};
      case kSessionTime:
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
      return {.label = "No reading history yet", .second = "Read a book to see stats here."};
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
  if (index == kDailyGoal + kHistoryLink) {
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
  const auto ago = index - kDailyGoal - kFirstDay;
  return DayText(reading_->DayAt(now_, ago), ago);
}

std::size_t BookMenu::SummaryStart() const noexcept {
  return kFirstDay + std::min<std::size_t>(ReadingCalendar::kWeekDays, owner_.MenuDay(0).number);
}

std::string BookMenu::StatsTitle(std::uint16_t list) {
  switch (list) {
    case kDaily:
      return kDailyTitle;
    case kHistory:
      return LibraryStats::kHistoryTitle;
    case kGoal:
      return kGoalTitle;
    case kManage:
      return kManageTitle;
    case kResetBook:
      return "Reset this book?";
    case kResetAll:
      return kClearTitle;
    case kStatistics:
      return kStatisticsTitle;
    default:
      return {};
  }
}

std::size_t BookMenu::StatsCount(std::uint16_t list) const {
  switch (list) {
    case kDaily:
      return SummaryStart() + kSummaryCount;
    case kHistory:
      return HistoryCount(owner_.MenuDay(0));
    case kGoal:
      return ReadingCalendar::kGoals.size();
    case kManage:
    case kResetBook:
    case kResetAll:
      return 2;
    case kStatistics:
      return kStatisticCount;
    default:
      return 0;
  }
}

ui::MenuText BookMenu::StatsTextAt(std::uint16_t list, std::size_t index) const {
  switch (list) {
    case kDaily:
      if (index == 0) {
        return GoalLink(owner_.MenuDay(0));
      }
      if (index == kHistoryLink) {
        return HistoryLink();
      }
      if (const auto start = SummaryStart(); index >= start) {
        return WeekText(owner_.MenuWeek(), index - start);
      }
      return DayText(owner_.MenuDay(index - kFirstDay), index - kFirstDay);
    case kHistory:
      return HistoryText(index, [this](std::size_t ago) { return owner_.MenuDay(ago); });
    case kGoal:
      return {.label = GoalLabel(ReadingCalendar::kGoals[index])};
    case kManage:
      if (index == 0) {
        return {.label = "This book", .value = resetResult_ == ResetResult::kBook ? "Reset" : "", .opens = true};
      }
      return ResetLink(resetResult_ == ResetResult::kAll);
    case kResetBook:
    case kResetAll:
      return ResetText(index, list == kResetBook, resetResult_ == ResetResult::kFailed);
    case kStatistics:
      if (index == kManageStats) {
        return {.label = kManageTitle, .opens = true};
      }
      return StatisticAt(owner_.MenuStatistics(), index);
    default:
      return {};
  }
}

std::string_view BookMenu::StatsVerb(std::uint16_t list) const {
  switch (list) {
    case kDaily:
      return TheMenu().Mark() < kFirstDay ? "Open" : "Done";
    case kHistory:
      return "Done";
    case kManage:
      return "Open";
    case kStatistics:
      return TheMenu().Mark() == kManageStats ? "Open" : "Done";
    default:
      return "Choose";
  }
}

ui::MenuItem BookMenu::StatsItemAt(std::uint16_t list, std::size_t index) const {
  switch (list) {
    case kDaily:
      if (index == 0) {
        return {.kind = ui::MenuItem::Kind::kList, .list = kGoal};
      }
      if (index == kHistoryLink) {
        return {.kind = ui::MenuItem::Kind::kList, .list = kHistory};
      }
      if (const auto start = SummaryStart(); index >= start) {
        return {.heading = index == start || index == start + kCurrentStreak, .figure = true};
      }
      return {.bar = true, .figure = true};
    case kHistory:
      return {.bar = index >= kHistoryTotals, .figure = true};
    case kGoal:
      return GoalItem(owner_.MenuDay(0), index);
    case kManage:
      return {.kind = ui::MenuItem::Kind::kList, .list = index == 0 ? kResetBook : kResetAll};
    case kResetBook:
    case kResetAll:
      return {.second = index == 1, .third = index == 1};
    case kStatistics:
      if (index == kManageStats) {
        return {.kind = ui::MenuItem::Kind::kList, .list = kManage};
      }
      return {.bar = index == kProgress,
              .heading = index == kSessionTime || index == kBookTime || index == kChapterLeft || index == kLifetimeTime,
              .figure = true};
    default:
      return {};
  }
}

ui::MenuAfter BookMenu::StatsChoose(std::uint16_t list, std::size_t index) {
  switch (list) {
    case kGoal:
      owner_.MenuChooseGoal(ReadingCalendar::kGoals[index]);
      return ui::MenuAfter::kUp;
    case kResetBook:
    case kResetAll:
      if (index == 0) {
        return ui::MenuAfter::kUp;
      }
      if (!owner_.MenuResetStats(list == kResetBook ? ReadingStats::Scope::kBook : ReadingStats::Scope::kAll)) {
        resetResult_ = ResetResult::kFailed;
        return ui::MenuAfter::kStay;
      }
      resetResult_ = list == kResetBook ? ResetResult::kBook : ResetResult::kAll;
      return ui::MenuAfter::kUp;
    case kDaily:
    case kHistory:
    case kStatistics:
      return ui::MenuAfter::kUp;
    default:
      return ui::MenuAfter::kStay;
  }
}

ui::MenuHeading BookMenu::StatsHeadingAt(std::uint16_t list, std::size_t index) const {
  if (list == kDaily) {
    const auto start = SummaryStart();
    if (index == start) {
      return {.text = "Last 7 days"};
    }
    if (index == start + kCurrentStreak) {
      return {.text = "Reading streaks"};
    }
  }
  if (list == kStatistics) {
    switch (index) {
      case kSessionTime:
        return {.text = "This session"};
      case kBookTime:
        return {.text = "This book"};
      case kLifetimeTime:
        return {.text = "Lifetime"};
      case kChapterLeft:
        return {.text = "Time left"};
      default:
        break;
    }
  }
  return {};
}

}  // namespace bn::reader
