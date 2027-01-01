#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "books/reading_calendar.h"
#include "books/reading_stats.h"
#include "reader/book_menu.h"
#include "settings/stats_rows.h"
#include "ui/menu.h"

namespace bn::reader {
namespace {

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

std::string TimeLeft(std::uint64_t characters, std::uint64_t usPerCharacter) {
  if (characters == 0) {
    return "Done";
  }
  if (usPerCharacter == 0) {
    return "Learning";
  }
  // DurationText() rounds down, so add half a minute to round to the nearest
  // minute.
  if (characters > (UINT64_MAX - kMinuteUs / 2) / usPerCharacter) {
    return "Unavailable";
  }
  const auto us = characters * usPerCharacter;
  return us < kMinuteUs ? "<1 min" : "~" + DurationText(us + kMinuteUs / 2);
}

ui::MenuText StatisticAt(const BookMenu::Statistics& stats, std::size_t index) {
  const auto& book = stats.totals.book;
  const auto& page = stats.progress;
  switch (index) {
    case kLifetimeTime:
      return TotalText(stats.totals, StatsTotal::kLifetimeTime);
    case kLifetimePages:
      return TotalText(stats.totals, StatsTotal::kLifetimePages);
    case kLifetimeFinished:
      return TotalText(stats.totals, StatsTotal::kLifetimeFinished);
    case kSessionTime:
      return TotalText(stats.totals, StatsTotal::kSessionTime);
    case kSessionPages:
      return TotalText(stats.totals, StatsTotal::kSessionPages);
    case kBookTime:
      return {.label = "Time", .value = DurationText(book.timeUs)};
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

}  // namespace

std::size_t BookMenu::SummaryStart() const noexcept {
  return kFirstDayRow + std::min<std::size_t>(ReadingCalendar::kWeekDays, owner_.MenuDay(0).number);
}

std::string BookMenu::StatsTitle(std::uint16_t list) {
  switch (list) {
    case kDaily:
      return kDailyTitle;
    case kHistory:
      return kHistoryTitle;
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
      return SummaryStart() + kWeekRows;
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
      if (index == kHistoryLinkRow) {
        return HistoryLink();
      }
      if (const auto start = SummaryStart(); index >= start) {
        return WeekText(owner_.MenuWeek(), index - start);
      }
      return DayText(owner_.MenuDay(index - kFirstDayRow), index - kFirstDayRow);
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
      return TheMenu().Mark() < kFirstDayRow ? "Open" : "Done";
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
      if (index == kHistoryLinkRow) {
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
