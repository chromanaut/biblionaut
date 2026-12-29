#include "reader/book_menu.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <span>
#include <string>
#include <string_view>

#include "core/date_time.h"
#include "core/input.h"
#include "core/log_line.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "layout/reading_choices.h"
#include "reader/about.h"
#include "reader/book_progress.h"
#include "reader/device_menu.h"
#include "reader/device_settings.h"
#include "reader/reading_stats.h"
#include "ui/actions.h"
#include "ui/control_menu.h"
#include "ui/control_session.h"
#include "ui/controls.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"

namespace bn::reader {

namespace {

// The ways to justify lines, in the order that the Text page's Alignment goes
// through them, and the name of each.
constexpr std::array<layout::Justification, 3> kJustifications = {
    layout::Justification::kRagged, layout::Justification::kAsTheBook, layout::Justification::kJustified};
constexpr std::array<const char*, 3> kJustificationLabels = {"Left", "As in the book", "Justified"};

// The names of the sizes of a fonts image, smallest first: the first row
// for an image with one size, the second for one with two, and so on. The
// menu numbers the sizes of an image with more sizes than the last row.
// The names say how a size compares with the others, which a size in pixels
// does not: the same number of pixels is smaller on a denser panel.
constexpr std::array<std::array<const char*, 7>, 7> kSizeNames = {{
    {"Medium"},
    {"Small", "Large"},
    {"Small", "Medium", "Large"},
    {"Smallest", "Small", "Large", "Largest"},
    {"Smallest", "Small", "Medium", "Large", "Largest"},
    {"Smallest", "Smaller", "Small", "Large", "Larger", "Largest"},
    {"Smallest", "Smaller", "Small", "Medium", "Large", "Larger", "Largest"},
}};

std::size_t SizeCount(const BookMenu::Chosen& chosen) noexcept {
  const auto range = chosen.bodySizes;
  return range.Valid() ? std::size_t{range.last} - range.first + 1 : chosen.sizes.size();
}

// The caller checks the index against SizeCount first.
std::uint16_t SizeAt(const BookMenu::Chosen& chosen, std::size_t index) noexcept {
  return chosen.bodySizes.Valid() ? static_cast<std::uint16_t>(chosen.bodySizes.first + index) : chosen.sizes[index];
}

std::string SizeLabel(const BookMenu::Chosen& chosen, std::size_t index) {
  const auto count = SizeCount(chosen);
  if (index >= count) {
    return {};
  }
  if (chosen.bodySizes.Valid()) {
    return std::to_string(SizeAt(chosen, index)) + " px";
  }
  return count <= kSizeNames.size() ? std::string(kSizeNames[count - 1][index])
                                    : std::to_string(index + 1) + " of " + std::to_string(count);
}

// The position of `justification` among kJustifications.
std::size_t JustificationIndex(layout::Justification justification) noexcept {
  const auto at = static_cast<std::size_t>(std::ranges::find(kJustifications, justification) - kJustifications.begin());
  return at < kJustifications.size() ? at : 0;
}

std::string Lower(std::string text) {
  if (!text.empty()) {
    text[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(text[0])));
  }
  return text;
}

// Position of the effective body size in the slider.
std::size_t SizeIndex(const BookMenu::Chosen& chosen) noexcept {
  const auto range = chosen.bodySizes;
  if (range.Valid()) {
    return static_cast<std::size_t>(std::clamp(chosen.size, range.first, range.last) - range.first);
  }
  const auto sizes = chosen.sizes;
  const auto size = chosen.size;
  std::size_t nearest = 0;
  for (std::size_t index = 1; index < sizes.size(); ++index) {
    if (std::abs(int{sizes[index]} - int{size}) < std::abs(int{sizes[nearest]} - int{size})) {
      nearest = index;
    }
  }
  return nearest;
}

constexpr const char* kDailyTitle = "Daily reading";
constexpr const char* kGoalTitle = "Daily goal";
constexpr const char* kManageTitle = "Manage statistics";
constexpr const char* kStatisticsTitle = "Reading statistics";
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

ui::MenuText DayText(ReadingStats::Day day, std::size_t daysAgo) {
  if (day.number == 0) {
    return {};
  }
  ui::MenuText row{.label = "Today", .value = Duration(day.timeUs)};
  if (daysAgo == 1) {
    row.label = "Yesterday";
  } else if (daysAgo > 1) {
    const auto date = core::TimeAfter2000((day.number - 1U) * ReadingStats::kSecondsPerDay);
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

ui::MenuText StatisticAt(const BookMenu::Statistics& stats, std::size_t index) {
  const auto& session = stats.totals.session;
  const auto& book = stats.totals.book;
  const auto& page = stats.progress;
  switch (index) {
    case kLifetimeTime:
      return {.label = "Time", .value = Duration(stats.totals.lifetime.timeUs)};
    case kLifetimePages:
      return {.label = "Pages", .value = std::to_string(stats.totals.lifetime.pages)};
    case kLifetimeFinished:
      return {.label = "Books finished", .value = std::to_string(stats.totals.lifetime.finished)};
    case kSessionTime:
      return {.label = "Time", .value = Duration(session.timeUs)};
    case kSessionPages:
      return {.label = "Pages", .value = std::to_string(session.pages)};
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
  // Divide first so the book's lifetime totals need no scaling up.
  const auto pace = book.paceCharacters == 0 ? 0 : book.paceTimeUs / book.paceCharacters;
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

// A paragraph covered by the runtime trial's small character set.
constexpr std::string_view kRuntimeSample =
    "The office was still dark when the first flight came in. A soft wind ruffled the flags on the roof.";

// The sample that the Text page shows below its controls, in what they choose:
// the start of Herman Melville's Moby-Dick (1851), which is in the public
// domain. Its dashes are em dashes, U+2014.
constexpr std::string_view kTextSample =
    "Call me Ishmael. Some years ago\xE2\x80\x94"
    "never mind how long precisely\xE2\x80\x94"
    "having little or no money in my purse, and nothing particular to interest me on shore, I thought I would "
    "sail about a little and see the watery part of the world. It is a way I have of driving off the spleen, "
    "and regulating the circulation.";

}  // namespace

BookMenu::BookMenu(Owner& owner, DeviceSettings& device, core::TraceStream& stream) noexcept
    : owner_(owner), stream_(stream), deviceMenu_(device, menu_.Page(), stream) {}

void BookMenu::Open(std::span<const Footnote> footnotes, bool notesOnly) noexcept {
  footnotes_ = footnotes;
  chosenFootnote_.reset();
  hasContents_ = owner_.MenuChosen().entries > 0;
  hasDaily_ = owner_.MenuDay(0).number != 0;
  deviceMenu_.Open();
  static_cast<void>(deviceMenu_.SyncLight());
  menu_.Open(notesOnly ? kFootnotes : kTop);
}

BookMenu::Took BookMenu::Take(const ui::ScreenPress& press) noexcept {
  // What the reader chose before this press, with an event that came while the
  // panel refreshed.
  Apply();
  if (press.bezelTap) {
    return Took::kNothing;  // A queued bezel tap has already reached the menu.
  }
  const bool swiped = press.swipe != ui::Swipe::kNone;
  if (menu_.PageOpen()) {
    SyncLight();
    const ui::Menu::Result result = menu_.Take(press);
    if (swiped) {
      ui::LogTouch(stream_, "book", press, "in the menu",
                   TapName(result == ui::Menu::Result::kLeft ? ui::MenuTap::Kind::kBack : ui::MenuTap::Kind::kNothing));
    }
    Apply();
    return TookOf(result);
  }
  if (swiped && press.action == ui::Action::kMenu) {
    // A swipe that opened the menu cannot also turn it.
    ui::LogTouch(stream_, "book", press, "in the menu", TapName(ui::MenuTap::Kind::kNothing));
    return Took::kNothing;
  }
  if (press.touch) {
    const ui::MenuTap tap = menu_.Lists().TapOf(press);
    ui::LogTouch(stream_, "book", press, "in the menu", TapName(tap.kind),
                 tap.kind == ui::MenuTap::Kind::kItem ? tap.index + 1 : 0);
  }
  const auto result = menu_.Take(press);
  if (result == ui::Menu::Result::kEntered) {
    resetResult_ = ResetResult::kNone;
    deviceMenu_.Entered(TheMenu().List());
  }
  return TookOf(result);
}

BookMenu::Took BookMenu::TookOf(ui::Menu::Result result) noexcept {
  switch (result) {
    case ui::Menu::Result::kNothing:
      break;
    case ui::Menu::Result::kMoved:
    case ui::Menu::Result::kEntered:
    case ui::Menu::Result::kLeft:
    case ui::Menu::Result::kChosen:
      return Took::kChanged;
    case ui::Menu::Result::kClosed:
      return Took::kClosed;
  }
  return Took::kNothing;
}

void BookMenu::Draw(ui::MenuDrawer& drawer, ui::GlyphPanel& panel, std::uint16_t margin,
                    const ui::ScreenText::PageSetter& page) noexcept {
  Apply();
  SyncLight();
  ui::TextSample sample;
  if (TextOpen()) {
    const auto text = owner_.MenuChosen().bodySizes.Valid() ? kRuntimeSample : kTextSample;
    sample = {.text = text, .page = page, .margin = menu_.Page().ValueAt(kMarginRow)};
  }
  menu_.Draw(drawer, panel, margin, sample);
}

void BookMenu::LogShown() noexcept {
  core::LogLine line;
  if (TextOpen()) {
    line.Text("book: menu: Text: ")
        .Text(TypefaceName())
        .Text(", ")
        .Text(SizeName())
        .Text(", ")
        .Text(AlignmentName())
        .Text(", margin ")
        .Number(menu_.Page().ValueAt(kMarginRow))
        .Text(" px")
        .Text(", the mark on ")
        .Number(menu_.Page().Mark() + 1);
    stream_.SendText(line.View());
    return;
  }
  if (LightOpen()) {
    line.Text("book: menu: ");
    deviceMenu_.AddLight(line);
    stream_.SendText(line.View());
    return;
  }
  line.Text("book: menu: ")
      .Text(ShownTitle())
      .Text(", ")
      .Count(ShownCount(), " item", " items")
      .Text(", the mark on ")
      .Number(TheMenu().Mark() + 1);
  stream_.SendText(line.View());
}

const char* BookMenu::TapName(ui::MenuTap::Kind kind) noexcept {
  switch (kind) {
    case ui::MenuTap::Kind::kNothing:
      return "nothing";
    case ui::MenuTap::Kind::kItem:
      return "item";
    case ui::MenuTap::Kind::kBack:
      return "back";
    case ui::MenuTap::Kind::kEarlier:
      return "previous items";
    case ui::MenuTap::Kind::kLater:
      return "next items";
    case ui::MenuTap::Kind::kTab:
      return "tab";
    case ui::MenuTap::Kind::kDetail:
      return "detail";
  }
  return "?";
}

// ---- What the lists hold ----

std::size_t BookMenu::SummaryStart() const noexcept {
  return 1 + std::min<std::size_t>(ReadingStats::kDays, owner_.MenuDay(0).number);
}

std::string BookMenu::MenuTitle(std::uint16_t list) const {
  if (DeviceMenu::Has(list)) {
    return deviceMenu_.Title(list);
  }
  switch (list) {
    case kTop:
      return "Menu";
    case kDaily:
      return kDailyTitle;
    case kGoal:
      return kGoalTitle;
    case kManage:
      return kManageTitle;
    case kResetBook:
      return "Reset this book?";
    case kResetAll:
      return "Clear all history?";
    case kStatistics:
      return kStatisticsTitle;
    case kFootnotes:
      return "Footnotes";
    case kContents:
      return "Contents";
    case kAbout:
      return "About";
    default:
      break;
  }
  return {};
}

std::size_t BookMenu::MenuCount(std::uint16_t list) const {
  if (DeviceMenu::Has(list)) {
    return deviceMenu_.Count(list);
  }
  switch (list) {
    case kTop:
      // Text, Reading statistics, About and Books, plus the optional items.
      return std::size_t{4} + (footnotes_.empty() ? 0 : 1) + (hasContents_ ? 1 : 0) + (hasDaily_ ? 1 : 0) +
             deviceMenu_.Count(DeviceMenu::kSettings) + (offerSleep_ ? 1 : 0);
    case kDaily:
      return SummaryStart() + kSummaryCount;
    case kGoal:
      return ReadingStats::kGoals.size();
    case kManage:
    case kResetBook:
    case kResetAll:
      return 2;
    case kStatistics:
      return kStatisticCount;
    case kFootnotes:
      return footnotes_.size();
    case kContents:
      return owner_.MenuChosen().entries;
    case kAbout:
      return AboutCount(aboutDevice_);
    default:
      break;
  }
  return 0;
}

ui::MenuText BookMenu::MenuTextAt(std::uint16_t list, std::size_t index) const {
  if (DeviceMenu::Has(list)) {
    return deviceMenu_.TextAt(list, index);
  }
  switch (list) {
    case kTop: {
      const TopRow row = TopRowAt(index);
      switch (row.item) {
        case TopItem::kText: {
          const Chosen chosen = owner_.MenuChosen();
          // The typeface, the size and the alignment in force.
          const bool numbered = !chosen.bodySizes.Valid() && chosen.sizes.size() > kSizeNames.size();
          const std::string size = Lower(SizeLabel(chosen, SizeIndex(chosen)));
          const std::string kind = FamilyLabel(chosen.family);
          return {.label = "Text",
                  .second = kind + (numbered ? ", size " : ", ") + size + ", " +
                            Lower(kJustificationLabels[JustificationIndex(chosen.justification)]),
                  .value = ui::MenuText::kOpens};
        }
        case TopItem::kSetting:
          return deviceMenu_.TextAt(DeviceMenu::kSettings, row.setting);
        case TopItem::kSleepNow:
          return {.label = "Sleep", .second = "On battery only"};
        case TopItem::kDaily:
          return {.label = kDailyTitle, .value = ui::MenuText::kOpens};
        case TopItem::kStatistics:
          return {.label = kStatisticsTitle, .value = ui::MenuText::kOpens};
        case TopItem::kBooks:
          return {.label = "Books", .value = ui::MenuText::kOpens};
        case TopItem::kFootnotes:
          return {.label = footnotes_.size() == 1 ? footnotes_.front().Title() : "Footnotes",
                  .value = ui::MenuText::kOpens};
        case TopItem::kContents:
          return {.label = "Contents", .value = ui::MenuText::kOpens};
        case TopItem::kAbout:
          return {.label = "About", .value = ui::MenuText::kOpens};
      }
      return {};
    }
    case kDaily:
      if (index == 0) {
        return {.label = kGoalTitle, .value = GoalLabel(owner_.MenuDay(0).goalMinutes) + " " + ui::MenuText::kOpens};
      }
      if (const auto start = SummaryStart(); index >= start) {
        return WeekText(owner_.MenuWeek(), index - start);
      }
      return DayText(owner_.MenuDay(index - 1), index - 1);
    case kGoal:
      return {.label = GoalLabel(ReadingStats::kGoals[index])};
    case kManage:
      if (index == 0) {
        return {.label = "This book", .value = resetResult_ == ResetResult::kBook ? "Reset" : ui::MenuText::kOpens};
      }
      return {.label = "All history", .value = resetResult_ == ResetResult::kAll ? "Cleared" : ui::MenuText::kOpens};
    case kResetBook:
    case kResetAll:
      if (index == 0) {
        return {.label = "Cancel"};
      }
      return {
          .label = list == kResetBook ? "Reset this book" : "Clear all history",
          .second = list == kResetBook ? "Time, pages and speed" : "All books, days and streaks",
          .third = resetResult_ == ResetResult::kFailed ? "Save failed. Try again." : "Keeps your reading position"};
    case kStatistics:
      if (index == kManageStats) {
        return {.label = kManageTitle, .value = ui::MenuText::kOpens};
      }
      return StatisticAt(owner_.MenuStatistics(), index);
    case kFootnotes:
      return {.label = footnotes_[index].Title(), .value = ui::MenuText::kOpens};
    case kContents:
      return {.label = owner_.MenuEntryLabel(index), .indent = owner_.MenuEntryDepth(index)};
    case kAbout:
      return AboutTextAt(aboutDevice_, index);
    default:
      break;
  }
  return {};
}

std::string_view BookMenu::MenuVerb(std::uint16_t list) const {
  if (DeviceMenu::Has(list)) {
    return deviceMenu_.Verb(list, TheMenu().Mark());
  }
  switch (list) {
    case kTop:
    case kFootnotes:
      return "Open";
    case kDaily:
      return TheMenu().Mark() == 0 ? "Open" : "Done";
    case kManage:
      return "Open";
    case kStatistics:
      return TheMenu().Mark() == kManageStats ? "Open" : "Done";
    case kContents:
      return "Go";
    case kAbout:
      return {};  // Its rows do nothing.
    default:
      return "Choose";
  }
}

ui::MenuHeading BookMenu::MenuHeadingAt(std::uint16_t list, std::size_t index) const {
  if (list == kAbout) {
    return AboutHeadingAt(aboutDevice_, index);
  }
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

ui::MenuItem BookMenu::MenuItemAt(std::uint16_t list, std::size_t index) const {
  if (DeviceMenu::Has(list)) {
    return deviceMenu_.ItemAt(list, index);
  }
  switch (list) {
    case kTop: {
      const TopRow row = TopRowAt(index);
      switch (row.item) {
        case TopItem::kText:
        case TopItem::kSleepNow:
          return {.kind = ui::MenuItem::Kind::kAction, .second = true};
        case TopItem::kSetting:
          return deviceMenu_.ItemAt(DeviceMenu::kSettings, row.setting);
        case TopItem::kFootnotes:
          if (footnotes_.size() > 1) {
            return {.kind = ui::MenuItem::Kind::kList, .list = kFootnotes};
          }
          [[fallthrough]];
        case TopItem::kBooks:
          return {.kind = ui::MenuItem::Kind::kAction};
        case TopItem::kDaily:
          return {.kind = ui::MenuItem::Kind::kList, .list = kDaily};
        case TopItem::kStatistics:
          return {.kind = ui::MenuItem::Kind::kList, .list = kStatistics};
        case TopItem::kContents:
          return {.kind = ui::MenuItem::Kind::kList, .list = kContents};
        case TopItem::kAbout:
          return {.kind = ui::MenuItem::Kind::kList, .list = kAbout};
      }
      return {};
    }
    case kDaily:
      if (index == 0) {
        return {.kind = ui::MenuItem::Kind::kList, .list = kGoal};
      }
      if (const auto start = SummaryStart(); index >= start) {
        return {.heading = index == start || index == start + kCurrentStreak};
      }
      return {.bar = true};
    case kGoal:
      return {.kind = ui::MenuItem::Kind::kOption,
              .current = ReadingStats::kGoals[index] == owner_.MenuDay(0).goalMinutes};
    case kManage:
      return {.kind = ui::MenuItem::Kind::kList, .list = index == 0 ? kResetBook : kResetAll};
    case kResetBook:
    case kResetAll:
      return {.second = index == 1, .third = index == 1};
    case kStatistics:
      if (index == kManageStats) {
        return {.kind = ui::MenuItem::Kind::kList, .list = kManage};
      }
      return {
          .bar = index == kProgress,
          .heading = index == kSessionTime || index == kBookTime || index == kChapterLeft || index == kLifetimeTime};
    case kFootnotes:
      return {.kind = ui::MenuItem::Kind::kAction};
    case kContents:
      return {.kind = ui::MenuItem::Kind::kOption, .current = index == owner_.MenuChosen().entry};
    case kAbout:
      return AboutItemAt(aboutDevice_, index);
    default:
      break;
  }
  return {};
}

ui::MenuAfter BookMenu::MenuChoose(std::uint16_t list, std::size_t index) {
  if (DeviceMenu::Has(list)) {
    const auto after = deviceMenu_.Choose(list, index);
    if (list == ClockMenu::kSetup && after == ui::MenuAfter::kUp) {
      hasDaily_ = owner_.MenuDay(0).number != 0;
    }
    return after;
  }
  switch (list) {
    case kTop: {
      const TopRow row = TopRowAt(index);
      switch (row.item) {
        case TopItem::kText:
          menu_.Page().Open(kTextPage, TextControls());
          return ui::MenuAfter::kStay;
        case TopItem::kSetting:
          return deviceMenu_.Choose(DeviceMenu::kSettings, row.setting);
        case TopItem::kSleepNow:
          sleepRequested_ = true;
          return ui::MenuAfter::kClose;
        case TopItem::kFootnotes:
          chosenFootnote_ = 0;
          return ui::MenuAfter::kClose;
        case TopItem::kBooks:
          owner_.MenuBooks();
          return ui::MenuAfter::kClose;
        case TopItem::kDaily:
        case TopItem::kStatistics:
        case TopItem::kContents:
        case TopItem::kAbout:
          break;  // Each opens its list.
      }
      return ui::MenuAfter::kStay;
    }
    case kGoal:
      owner_.MenuChooseGoal(ReadingStats::kGoals[index]);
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
    case kStatistics:
      return ui::MenuAfter::kUp;
    case kFootnotes:
      chosenFootnote_ = index;
      return ui::MenuAfter::kClose;
    case kContents:
      return owner_.MenuChooseEntry(index) ? ui::MenuAfter::kClose : ui::MenuAfter::kStay;
    default:
      break;
  }
  return ui::MenuAfter::kStay;
}

BookMenu::TopRow BookMenu::TopRowAt(std::size_t index) const noexcept {
  if (!footnotes_.empty()) {
    if (index == 0) {
      return {.item = TopItem::kFootnotes};
    }
    --index;
  }
  if (hasContents_) {
    if (index == 0) {
      return {.item = TopItem::kContents};
    }
    --index;
  }
  if (index == 0) {
    return {.item = TopItem::kText};
  }
  --index;
  const std::size_t settings = deviceMenu_.Count(DeviceMenu::kSettings);
  if (index < settings) {
    return {.item = TopItem::kSetting, .setting = index};
  }
  index -= settings;
  if (index == 0) {
    return {.item = TopItem::kStatistics};
  }
  if (hasDaily_) {
    if (index == 1) {
      return {.item = TopItem::kDaily};
    }
    --index;
  }
  if (index == 1) {
    return {.item = TopItem::kAbout};
  }
  return {.item = offerSleep_ && index == 3 ? TopItem::kSleepNow : TopItem::kBooks};
}

// ---- The pages of controls ----

std::string BookMenu::PageTitle(std::uint16_t page) const {
  return page == kTextPage ? "Text" : std::string(DeviceMenu::kLightTitle);
}

std::string_view BookMenu::PageLeave(std::uint16_t page) const {
  return page == kTextPage ? "Done" : ControlMenuSource::PageLeave(page);
}

ui::MenuText BookMenu::PageTextAt(std::uint16_t page, std::size_t row) const {
  if (page != kTextPage) {
    return deviceMenu_.LightText(row);
  }
  switch (row) {
    case kTypefaceRow:
      return {.label = "Typeface",
              .second = menu_.Page().Controls()[kTypefaceRow].most == 0 ? "The only one on this device" : "",
              .value = TypefaceName()};
    case kSizeRow:
      return {.label = "Size", .value = SizeName()};
    case kAlignmentRow:
      return {.label = "Alignment", .value = AlignmentName()};
    case kMarginRow:
      return {.label = "Margins", .value = std::to_string(menu_.Page().ValueAt(kMarginRow)) + " px"};
    default:
      break;
  }
  return {};
}

void BookMenu::PageDid(std::uint16_t page, const ui::ControlSession::Done& done) {
  if (page != kTextPage) {
    deviceMenu_.SetLight(done);
  } else if (done.result == ui::ControlPage::Result::kChanged) {
    textChosen_[done.row] = true;
  }
}

std::array<ui::Control, BookMenu::kTextRows> BookMenu::TextControls() const noexcept {
  const Chosen chosen = owner_.MenuChosen();
  const std::size_t serifs = owner_.MenuFamilies(draw::FaceRole::kSerif);
  const std::size_t families = serifs + owner_.MenuFamilies(draw::FaceRole::kSans);
  const std::size_t selected = chosen.family.number + (chosen.family.kind == draw::FaceRole::kSans ? serifs : 0);
  const auto choices = [](std::size_t value, std::size_t count, ui::Control::Kind kind) {
    return ui::Control{.value = static_cast<std::uint16_t>(value),
                       .most = static_cast<std::uint16_t>(std::max<std::size_t>(count, 1) - 1),
                       .kind = kind};
  };
  std::array<ui::Control, kTextRows> controls;
  controls[kTypefaceRow] = choices(selected, families, ui::Control::Kind::kOption);
  controls[kSizeRow] = choices(SizeIndex(chosen), SizeCount(chosen), ui::Control::Kind::kSlider);
  controls[kAlignmentRow] =
      choices(JustificationIndex(chosen.justification), kJustifications.size(), ui::Control::Kind::kOption);
  controls[kMarginRow] = {.value = chosen.margin, .most = chosen.mostMargin};
  return controls;
}

void BookMenu::SyncLight() noexcept {
  // Only the top list and the light's page say where the light is.
  const bool says = menu_.PageOpen() ? LightOpen() : IsOpen() && TheMenu().List() == kTop;
  if (says && deviceMenu_.SyncLight()) {
    menu_.NoteChange();
  }
}

draw::FamilyId BookMenu::FamilyAt(std::uint16_t index) const noexcept {
  const auto serifs = owner_.MenuFamilies(draw::FaceRole::kSerif);
  if (index < serifs) {
    return {draw::FaceRole::kSerif, static_cast<std::uint8_t>(index)};
  }
  return {draw::FaceRole::kSans, static_cast<std::uint8_t>(index - serifs)};
}

std::string BookMenu::FamilyLabel(draw::FamilyId family) const {
  const auto name = owner_.MenuFamilyName(family);
  if (!name.empty()) {
    return std::string(name);
  }
  return family.kind == draw::FaceRole::kSans ? "Sans" : "Serif";
}

std::string BookMenu::TypefaceName() const { return FamilyLabel(FamilyAt(menu_.Page().ValueAt(kTypefaceRow))); }

std::string BookMenu::SizeName() const { return SizeLabel(owner_.MenuChosen(), menu_.Page().ValueAt(kSizeRow)); }

std::string BookMenu::AlignmentName() const { return kJustificationLabels[menu_.Page().ValueAt(kAlignmentRow)]; }

void BookMenu::Apply() noexcept {
  if (std::ranges::none_of(textChosen_, std::identity())) {
    return;
  }
  const std::array<bool, kTextRows> changed = textChosen_;
  textChosen_ = {};
  // The size before the typeface, which may come in other sizes.
  const auto chosen = owner_.MenuChosen();
  const std::size_t size = menu_.Page().ValueAt(kSizeRow);
  if (changed[kSizeRow] && size < SizeCount(chosen)) {
    owner_.MenuChooseSize(SizeAt(chosen, size));
  }
  if (changed[kTypefaceRow]) {
    static_cast<void>(owner_.MenuChooseFamily(FamilyAt(menu_.Page().ValueAt(kTypefaceRow))));
  }
  if (changed[kAlignmentRow]) {
    owner_.MenuChooseJustification(kJustifications[menu_.Page().ValueAt(kAlignmentRow)]);
  }
  if (changed[kMarginRow]) {
    owner_.MenuChooseMargin(menu_.Page().ValueAt(kMarginRow));
  }
  if (TextOpen() && !menu_.Page().Held()) {
    // What the owner made of it.
    std::ranges::copy(TextControls(), menu_.Page().Controls().begin());
  }
}

void BookMenu::TakeEvent(const core::InputEvent& event) noexcept {
  SyncLight();
  menu_.TakeEvent(event);
}

}  // namespace bn::reader
