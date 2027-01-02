#include "books/reading_stats.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

#include "books/book_shelf.h"
#include "books/card_paths.h"
#include "books/stats_store.h"
#include "core/date_time.h"
#include "core/endian.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "core/wall_clock.h"
#include "epub/bundle.h"
#include "epub/import_reason.h"
#include "library/settings_screen.h"
#include "reader/book_viewer.h"
#include "storage_fakes.h"
#include "viewer_fixture.h"

namespace {

using bn::core::Button;
using bn::reader::BookViewer;
using bn::reader::ReadingStats;
using bn::reader::StatsStore;
using bn::test::viewer::CutShort;
using bn::test::viewer::Fixture;
using bn::test::viewer::Short;

using bn::core::DateTime;
using bn::core::WallClockStatus;

constexpr DateTime kNewYear{.year = 2028, .month = 1, .day = 1};
constexpr std::uint64_t kDayUs = 86'400'000'000ULL;

class LocalClock final : public bn::core::WallClock {
 public:
  std::expected<DateTime, WallClockStatus> Read() noexcept override {
    ++reads;
    return time;
  }
  WallClockStatus Set(const DateTime& local) noexcept override {
    if (failSet) {
      return WallClockStatus::kNoAnswer;
    }
    time = local;
    return WallClockStatus::kOk;
  }
  DateTime Earliest() noexcept override { return kNewYear; }
  std::expected<DateTime, WallClockStatus> time = kNewYear;
  bool failSet = false;
  int reads = 0;
};

std::string DailyPath() { return std::string(bn::reader::kStatsFolder) + "/daily"; }

TEST(ReadingStats, SplitsOnlyTheCreditedTimeAtMidnightAndKeepsThePageLimit) {
  ReadingStats stats;
  stats.StartCalendar({.year = 2028, .month = 2, .day = 28, .hour = 23, .minute = 59, .second = 30}, 500);
  stats.OpenBook("book", {});
  stats.BeginPage(500, 100);
  constexpr std::uint64_t kLater = 600'000'500;
  EXPECT_EQ(stats.DayAt(kLater, 0).timeUs, 90'000'000U);
  EXPECT_EQ(stats.DayAt(kLater, 1).timeUs, 30'000'000U);
  stats.EndPage(kLater, true);
  EXPECT_EQ(stats.DayAt(kLater, 0).timeUs, 90'000'000U);
  EXPECT_EQ(stats.DayAt(kLater, 1).timeUs, 30'000'000U);
  EXPECT_EQ(stats.Read(kLater).session.timeUs, ReadingStats::kMaximumUs);
  EXPECT_EQ(stats.Read(kLater).book.paceTimeUs, 0U);
  EXPECT_EQ(stats.DayAt(kLater + kDayUs, 1).timeUs, 90'000'000U);
  EXPECT_EQ(stats.DayAt(kLater + 7 * kDayUs, 0).timeUs, 0U);
  EXPECT_EQ(stats.DayAt(kLater, 30).number, 0U);
}

TEST(ReadingStats, WaitsForTwoSecondsAcrossPausesAndDoesNotCreditTimeInTheMenu) {
  ReadingStats stats;
  stats.StartCalendar(kNewYear, 0);
  stats.OpenBook("book", {});
  stats.BeginPage(0, 10);
  stats.EndPage(1'999'999);
  stats.BeginPage(kDayUs - 1'000'000, 10);
  stats.Pause(kDayUs - 500'000);
  EXPECT_EQ(stats.DayAt(kDayUs, 1).timeUs, 0U);
  stats.Resume(kDayUs + 60'000'000);
  EXPECT_EQ(stats.DayAt(kDayUs + 61'499'999, 1).timeUs, 0U);
  EXPECT_EQ(stats.DayAt(kDayUs + 61'500'000, 1).timeUs, 500'000U);
  stats.Pause(kDayUs + 61'500'000);
  EXPECT_EQ(stats.DayAt(kDayUs + 70'000'000, 0).timeUs, 1'500'000U);
  stats.Resume(kDayUs + 70'000'000);
  stats.EndPage(kDayUs + 300'000'000);
  EXPECT_EQ(stats.DayAt(kDayUs + 300'000'000, 0).timeUs, 119'500'000U);
  EXPECT_EQ(stats.DayAt(kDayUs + 300'000'000, 1).timeUs, 500'000U);
}

TEST(ReadingStats, StreaksOutlastTheWeekAndAllowTodayToBeUnfinished) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  ReadingStats stats;
  stats.StartCalendar(kNewYear, 0);
  stats.OpenBook("a.epub", {});
  for (std::uint64_t day = 0; day < 12; ++day) {
    stats.BeginPage(day * kDayUs, 20);
    stats.EndPage(day * kDayUs + 5'000'000);
  }
  stats.ChooseGoal(60);
  ASSERT_TRUE(store.Save(stats, "a.epub", true, 0));
  ReadingStats restored;
  restored.StartCalendar(kNewYear, 0);
  ASSERT_TRUE(store.Load(restored, "a.epub"));
  const auto week = restored.LastWeek(11 * kDayUs);
  EXPECT_EQ(week.days, 7);
  EXPECT_EQ(week.timeUs, 35'000'000U);
  EXPECT_EQ(week.current, 12);
  EXPECT_EQ(restored.LastWeek(12 * kDayUs).current, 12);
  EXPECT_EQ(restored.LastWeek(13 * kDayUs).current, 0);
  restored.OpenBook("b", {});
  restored.BeginPage(13 * kDayUs, 10);
  EXPECT_EQ(restored.LastWeek(13 * kDayUs + 1'000'000).current, 0);
  EXPECT_EQ(restored.LastWeek(13 * kDayUs + 3'000'000).current, 1);
  restored.EndPage(13 * kDayUs + 5'000'000);
  EXPECT_EQ(restored.LastWeek(14 * kDayUs).longest, 12);
  EXPECT_EQ(restored.LastWeek(14 * kDayUs).current, 1);
  // The clock goes back to before the latest run. The earlier run is then the
  // current streak again.
  restored.StartCalendar({.year = 2028, .month = 1, .day = 12}, 14 * kDayUs);
  const auto earlier = restored.LastWeek(14 * kDayUs);
  EXPECT_EQ(earlier.current, 12);
  EXPECT_EQ(earlier.days, 7);
  EXPECT_EQ(earlier.timeUs, 35'000'000U);
  restored.StartCalendar(kNewYear, 14 * kDayUs);
  EXPECT_EQ(restored.LastWeek(14 * kDayUs).current, 1);
  restored.StartCalendar({.year = 2027, .month = 12, .day = 31}, 14 * kDayUs);
  EXPECT_EQ(restored.LastWeek(14 * kDayUs).current, 0);
}

TEST(ReadingStats, ExtendsACorrectedStreakPastAWeekEvenAfterRestart) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  ReadingStats stats;
  stats.StartCalendar({.year = 2028, .month = 2, .day = 1}, 0);
  stats.OpenBook("book.epub", {});
  stats.BeginPage(0, 10);
  stats.EndPage(4'000'000);
  stats.StartCalendar(kNewYear, 5'000'000);
  for (std::uint64_t day = 0; day < 10; ++day) {
    stats.BeginPage(day * kDayUs + 6'000'000, 10);
    stats.EndPage(day * kDayUs + 10'000'000);
  }
  const auto week = stats.LastWeek(9 * kDayUs + 10'000'000);
  EXPECT_EQ(week.days, 7);
  EXPECT_EQ(week.current, 10);
  EXPECT_EQ(week.longest, 10);
  ASSERT_TRUE(store.Save(stats, "book.epub", true, 0));
  ReadingStats restored;
  restored.StartCalendar({.year = 2028, .month = 1, .day = 11}, 0);
  ASSERT_TRUE(store.Load(restored, "book.epub"));
  restored.OpenBook("book.epub", {});
  restored.BeginPage(0, 10);
  restored.EndPage(4'000'000);
  EXPECT_EQ(restored.LastWeek(4'000'000).current, 11);
}

TEST(ReadingStats, CorrectsAFutureRunLoadedFromTheCardEvenAfterAReadFailure) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  ReadingStats original;
  original.StartCalendar({.year = 2028, .month = 2, .day = 1}, 0);
  original.OpenBook("book.epub", {});
  original.BeginPage(0, 10);
  original.EndPage(4'000'000);
  ASSERT_TRUE(store.Save(original, "book.epub", true, 0));

  for (const bool failed : {false, true}) {
    ReadingStats stats;
    stats.StartCalendar(kNewYear, 0);
    stats.OpenBook("book.epub", {});
    storage.failReads = failed;
    EXPECT_EQ(store.Load(stats, "book.epub"), !failed);
    for (std::uint64_t day = 0; day < 10; ++day) {
      stats.BeginPage(day * kDayUs, 10);
      stats.EndPage(day * kDayUs + 4'000'000);
    }
    storage.failReads = false;
    ASSERT_TRUE(store.Load(stats, "book.epub"));
    EXPECT_EQ(stats.LastWeek(10 * kDayUs).current, 10);
    EXPECT_EQ(stats.LastWeek(10 * kDayUs).longest, 10);
  }
}

TEST(ReadingStats, KeepsTheKnownPartOfALongRunWhenTheClockMovesBackOneDay) {
  ReadingStats stats;
  stats.StartCalendar(kNewYear, 0);
  stats.OpenBook("book.epub", {});
  for (std::uint64_t day = 0; day < 12; ++day) {
    stats.BeginPage(day * kDayUs, 10);
    stats.EndPage(day * kDayUs + 4'000'000);
  }
  stats.StartCalendar({.year = 2028, .month = 1, .day = 11}, 12 * kDayUs);
  EXPECT_EQ(stats.LastWeek(12 * kDayUs).current, 11);
  EXPECT_EQ(stats.LastWeek(12 * kDayUs).longest, 12);
  EXPECT_EQ(stats.LastWeek(13 * kDayUs).current, 12);
}

TEST(ReadingStats, KeepsThirtyDatesAcrossWrapAndRestartWithoutChangingTheWeek) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  ReadingStats stats;
  stats.StartCalendar(kNewYear, 0);
  stats.OpenBook("a.epub", {});
  for (std::uint64_t i = 0; i < 35; ++i) {
    stats.BeginPage(i * kDayUs, 10);
    stats.EndPage(i * kDayUs + (i + 2) * 1'000'000);
  }
  constexpr auto kNow = 34 * kDayUs + 60'000'000;
  ASSERT_TRUE(store.Save(stats, "a.epub", true, kNow));
  const auto& slot = storage.Contents(DailyPath());
  ASSERT_EQ(slot.size(), bn::core::kSlotBytes);
  ReadingStats restored;
  restored.StartCalendar(kNewYear, 0);
  ASSERT_TRUE(store.Load(restored, "a.epub"));
  for (std::size_t ago = 0; ago < 30; ++ago) {
    const auto day = restored.DayAt(kNow, ago);
    EXPECT_EQ(day.timeUs, (36 - ago) * 1'000'000U) << ago;
    if (ago < 7) {
      // Older firmware reads these seven days.
      const std::size_t at = 12U + (day.number % 7U) * 10U;
      EXPECT_EQ(bn::core::LoadLe16(slot, at), day.number);
      EXPECT_EQ(bn::core::LoadLe64(slot, at + 2), day.timeUs);
    }
  }
  EXPECT_EQ(restored.DayAt(kNow, 30).number, 0U);
  EXPECT_EQ(restored.DayAt(kNow + 30 * kDayUs, 29).timeUs, 0U);
  const auto week = restored.LastWeek(kNow);
  EXPECT_EQ(week.timeUs, 231'000'000U);
  EXPECT_EQ(week.days, 7);
  EXPECT_EQ(week.current, 35);
  EXPECT_EQ(week.longest, 35);
  ASSERT_TRUE(store.Reset(restored, "a.epub", ReadingStats::Scope::kAll, kNow));
  ReadingStats cleared;
  cleared.StartCalendar(kNewYear, 0);
  ASSERT_TRUE(store.Load(cleared, "a.epub"));
  EXPECT_EQ(cleared.DayAt(kNow, 29).timeUs, 0U);
}

TEST(ReadingStats, ImportsASevenDaySlotAndMergesReadingDuringARetryOnlyOnce) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  ReadingStats stats;
  stats.StartCalendar(kNewYear, 0);
  const auto today = stats.DayAt(0, 0).number;
  std::array<std::uint8_t, bn::core::kSlotBytes> slot{};
  slot[6] = 15;
  const auto record = [&](std::uint16_t number, std::uint64_t timeUs) {
    const std::size_t at = 12U + (number % 7U) * 10U;
    bn::core::StoreLe16(slot, at, number);
    bn::core::StoreLe64(slot, at + 2, timeUs);
  };
  record(today - 31, 99'000'000);
  record(today - 1, 12'000'000);
  record(today, 7'000'000);
  bn::core::SealSlot({.magic = {'B', 'N', 'R', 'D'}, .version = 1}, 1, slot);
  storage.Put(DailyPath(), {slot.begin(), slot.end()});
  stats.OpenBook("a.epub", {});
  storage.failReads = true;
  EXPECT_FALSE(store.Load(stats, "a.epub"));
  stats.BeginPage(0, 40);
  stats.EndPage(3'000'000);
  storage.failReads = false;
  ASSERT_TRUE(store.Load(stats, "a.epub"));
  ASSERT_TRUE(store.Save(stats, "a.epub", true, 3'000'000));
  ReadingStats next;
  next.StartCalendar(kNewYear, 0);
  ASSERT_TRUE(store.Load(next, "a.epub"));
  EXPECT_EQ(next.DayAt(0, 0).goalMinutes, 15);
  EXPECT_EQ(next.DayAt(0, 0).timeUs, 10'000'000U);
  EXPECT_EQ(next.DayAt(28 * kDayUs, 29).timeUs, 12'000'000U);
  EXPECT_EQ(next.LastWeek(0).current, 2);
  EXPECT_EQ(storage.Contents(DailyPath()).size(), 2 * bn::core::kSlotBytes);
}

TEST(ReadingStats, PreservesDailyReadingAcrossFailedReadsAndWrites) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  ReadingStats stats;
  stats.StartCalendar(kNewYear, 0);
  stats.ChooseGoal(20);
  stats.OpenBook("a.epub", {});
  stats.BeginPage(0, 30);
  stats.EndPage(7'000'000);
  ASSERT_TRUE(store.Save(stats, "a.epub", true, 0));
  const int writes = storage.writes;
  ASSERT_TRUE(store.Save(stats, "a.epub", true, 0));
  EXPECT_EQ(storage.writes, writes);
  ReadingStats next;
  next.StartCalendar(kNewYear, 0);
  next.OpenBook("b.epub", {});
  storage.failReads = true;
  EXPECT_FALSE(store.Load(next, "b.epub"));
  next.ChooseGoal(30);
  next.BeginPage(0, 100);
  next.EndPage(4'000'000);
  EXPECT_FALSE(store.Save(next, "b.epub", true, 0));
  EXPECT_EQ(storage.writes, writes);
  storage.failReads = false;
  storage.failSyncs = true;
  EXPECT_FALSE(store.Save(next, "b.epub", true, 0));
  storage.failSyncs = false;
  EXPECT_TRUE(store.Save(next, "b.epub", true, 0));
  ReadingStats restored;
  restored.StartCalendar(kNewYear, 0);
  ASSERT_TRUE(store.Load(restored, "a.epub"));
  EXPECT_EQ(restored.DayAt(0, 0).timeUs, 11'000'000U);
  EXPECT_EQ(restored.DayAt(0, 0).goalMinutes, 30);
  EXPECT_EQ(storage.Contents(DailyPath()).size(), 2 * bn::core::kSlotBytes);
}

TEST(ReadingStats, RecoversTheDailyGoalAndTimeFromTheLastWholeSlot) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  ReadingStats stats;
  stats.StartCalendar(kNewYear, 0);
  stats.ChooseGoal(15);
  ASSERT_TRUE(store.Save(stats, "a.epub", true, 0));
  stats.OpenBook("a.epub", {});
  stats.BeginPage(0, 15);
  stats.EndPage(3'000'000);
  ASSERT_TRUE(store.Save(stats, "a.epub", true, 0));
  stats.ChooseGoal(45);
  storage.unsynced = bn::test::FakeStorage::Unsynced::kInPlace;
  storage.changesUntilPowerOff = 1;
  storage.tornBytes = 100;
  storage.tornSpoilsSectors = true;
  EXPECT_FALSE(store.Save(stats, "a.epub", true, 0));
  ASSERT_FALSE(storage.powered);
  storage.PowerOn();
  ReadingStats restored;
  restored.StartCalendar(kNewYear, 0);
  ASSERT_TRUE(store.Load(restored, "a.epub"));
  EXPECT_EQ(restored.DayAt(0, 0).timeUs, 3'000'000U);
  EXPECT_EQ(restored.DayAt(0, 0).goalMinutes, 15);
}

TEST(BookViewer, ReadingStatsSaveAGoalWithoutRequiringAPageTurn) {
  LocalClock clock;
  Fixture fixture;
  fixture.wallClock = &clock;
  fixture.Book("book", {Short(30)});
  fixture.StartAgain();
  fixture.Wait(BookViewer::kSaveAfterUs);
  EXPECT_FALSE(fixture.storage.Has(DailyPath()));
  ASSERT_TRUE(fixture.Choose({"Daily reading", "Daily goal", "30 min"}));
  fixture.Wait(BookViewer::kSaveAfterUs);
  EXPECT_TRUE(fixture.storage.Has(DailyPath()));
  fixture.StartAgain();
  ASSERT_TRUE(fixture.Choose({"Daily reading", "Daily goal"}, true));
  EXPECT_EQ(fixture.viewer->ShownMenuMark(), 5U);
  EXPECT_EQ(fixture.viewer->Statistics().session.pages, 0U);
}

TEST(BookViewer, ReadingStatsShowDailyTimeAcrossBooksSleepAndTheNewYear) {
  LocalClock clock;
  clock.time = DateTime{.year = 2027, .month = 12, .day = 31, .hour = 10};
  Fixture fixture;
  fixture.wallClock = &clock;
  fixture.Book("a", {Short(60)});
  fixture.Book("b", {Short(60)});
  fixture.StartAgain();
  ASSERT_TRUE(fixture.Choose({"Daily reading", "Daily goal", "5 min"}));
  fixture.Wait(120'000'000);
  fixture.Go(Button::kDown);
  fixture.Wait(120'000'000);
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  fixture.Wait(61'000'000);
  ASSERT_TRUE(fixture.Choose({"Daily reading"}, true));
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(2), "Today (goal met)");
  EXPECT_EQ(fixture.viewer->ShownMenuText(2).value, "5 min");
  EXPECT_EQ(fixture.viewer->ShownMenuText(2).percent, 100);
  fixture.Wait(180'000'000);
  EXPECT_EQ(fixture.viewer->ShownMenuText(2).value, "5 min");
  fixture.viewer->Sleep();
  fixture.Settle();
  EXPECT_EQ(clock.reads, 1);
  clock.time = kNewYear;
  fixture.StartAgain();
  ASSERT_TRUE(fixture.Choose({"Daily reading"}, true));
  EXPECT_EQ(fixture.viewer->ShownMenuCount(), 13U);
  EXPECT_EQ(fixture.viewer->ShownMenuText(9).value, "5 min");
  EXPECT_EQ(fixture.viewer->ShownMenuText(10).value, "1");
  EXPECT_EQ(fixture.viewer->ShownMenuText(11).value, "1 day");
  EXPECT_EQ(fixture.viewer->ShownMenuText(12).value, "1 day");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(2), "Today");
  EXPECT_EQ(fixture.viewer->ShownMenuText(2).percent, 0);
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(3), "Yesterday");
  EXPECT_EQ(fixture.viewer->ShownMenuText(3).value, "5 min");
  EXPECT_EQ(fixture.viewer->ShownMenuText(3).percent, 100);
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(4), "2027-12-30");
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(fixture.viewer->ShownMenuMark(), 1U);
  fixture.Go(Button::kUp);
  fixture.Go(Button::kConfirm);
  EXPECT_FALSE(fixture.viewer->ShownMenuText(3).percent);
  EXPECT_EQ(clock.reads, 2);
}

TEST(BookViewer, ReadingStatsShowThirtyDaysAcrossLeapDayAndReturnToTheWeek) {
  Fixture fixture;
  LocalClock clock;
  clock.time = DateTime{.year = 2028, .month = 3, .day = 1};
  fixture.wallClock = &clock;
  fixture.Book("book", {Short(30)});
  ReadingStats saved;
  saved.StartCalendar({.year = 2028, .month = 1, .day = 31}, 0);
  saved.OpenBook("previous.epub", {});
  for (const auto day : {0U, 1U, 29U, 30U}) {
    saved.BeginPage(day * kDayUs, 40);
    saved.EndPage(day * kDayUs + 60'000'000);
  }
  StatsStore store(fixture.storage);
  ASSERT_TRUE(store.Save(saved, "previous.epub", true, 31 * kDayUs));
  fixture.StartAgain();
  ASSERT_TRUE(fixture.Choose({"Daily reading", "Last 30 days"}, true));
  ASSERT_EQ(fixture.viewer->ShownMenuCount(), 32U);
  EXPECT_EQ(fixture.viewer->ShownMenuText(0).value, "3 min");
  EXPECT_EQ(fixture.viewer->ShownMenuText(1).value, "3");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(2), "Today");
  EXPECT_EQ(fixture.viewer->ShownMenuText(3).value, "1 min");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(4), "2028-02-28");
  EXPECT_EQ(fixture.viewer->ShownMenuText(4).value, "0 sec");
  EXPECT_FALSE(fixture.viewer->ShownMenuText(4).percent);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->ShownMenuMark(), 31U);
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(31), "2028-02-01");
  EXPECT_EQ(fixture.viewer->ShownMenuText(31).value, "1 min");
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Daily reading");
  EXPECT_EQ(fixture.viewer->ShownMenuMark(), 1U);
  EXPECT_EQ(fixture.viewer->ShownMenuText(9).value, "2 min");
  EXPECT_EQ(clock.reads, 1);
}

// Sets the clock in the library's settings, to the time that they show or to the
// same time a day later.
void SetClockFromLibrary(Fixture& fixture, bool dayLater = false) {
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  fixture.Go(Button::kRight);
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  // Up from the first row wraps to Date and time, the last.
  fixture.Go(Button::kUp);
  fixture.Go(Button::kConfirm);
  const bn::ui::ControlMenu& menu = fixture.switcher->Settings()->Menu();
  ASSERT_EQ(menu.Title(), "Date and time");
  if (dayLater) {
    fixture.Go(Button::kDown);
    fixture.Go(Button::kDown);
    fixture.Go(Button::kConfirm);
    ASSERT_EQ(menu.Title(), "Day");
    fixture.Go(Button::kDown);
    fixture.Go(Button::kConfirm);
  }
  while (menu.Mark() != 5) {
    fixture.Go(Button::kDown);
  }
  fixture.Go(Button::kConfirm);
}

// As SetClockFromLibrary(), from a page of a book and back to it.
void SetClockFromBook(Fixture& fixture, bool dayLater = false) {
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  ASSERT_NO_FATAL_FAILURE(SetClockFromLibrary(fixture, dayLater));
  fixture.Go(Button::kBack);
  fixture.Go(Button::kBack);
  ASSERT_EQ(fixture.switcher->Library(), nullptr);
}

TEST(BookViewer, ReadingStatsApplyClockSetupAndCorrectionsWhileTheBookIsOpen) {
  LocalClock clock;
  Fixture fixture;
  fixture.wallClock = &clock;
  fixture.Book("book", {Short(30)});
  fixture.StartAgain();
  ASSERT_TRUE(fixture.Choose({"Daily reading", "Daily goal", "30 min"}));
  fixture.viewer->Sleep();
  fixture.Settle();

  clock.time = std::unexpected(WallClockStatus::kNotSet);
  fixture.StartAgain();
  fixture.Wait(65'000'000);
  ASSERT_NO_FATAL_FAILURE(SetClockFromBook(fixture));
  fixture.Wait(45'000'000);
  ASSERT_NO_FATAL_FAILURE(SetClockFromBook(fixture, true));
  ASSERT_TRUE(fixture.Choose({"Daily reading"}, true));
  EXPECT_TRUE(fixture.viewer->ShownMenuText(0).value.starts_with("30 min"));
  EXPECT_EQ(fixture.viewer->ShownMenuText(3).value, "45 sec");
  EXPECT_EQ(fixture.viewer->Statistics().session.pages, 1U);
  EXPECT_EQ(clock.reads, 4);
}

TEST(ScreenSwitcher, LibraryStatsLoadHistoryWithoutAnOpenBookAndNeverCountBrowsing) {
  Fixture fixture;
  LocalClock clock;
  fixture.wallClock = &clock;
  fixture.openFirst = false;
  ReadingStats saved;
  StatsStore store(fixture.storage);
  saved.StartCalendar(kNewYear, 0);
  saved.ChooseGoal(5);
  for (const auto* name : {"a.epub", "b.epub"}) {
    saved.OpenBook(name, {});
    saved.BeginPage(0, 100, true);
    saved.EndPage(90'000'000);
    ASSERT_TRUE(store.Save(saved, name, true, 90'000'000));
    saved.CloseBook(90'000'000);
  }
  fixture.StartAgain();
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  const int writes = fixture.storage.writes;
  fixture.Go(Button::kLeft);
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  const auto& menu = fixture.switcher->Settings()->Menu();
  ASSERT_EQ(menu.Title(), "Reading statistics");
  ASSERT_EQ(menu.Count(), 19U);
  EXPECT_EQ(menu.TextAt(0).value, "3 min");
  EXPECT_EQ(menu.TextAt(1).value, "2");
  EXPECT_EQ(menu.TextAt(2).value, "2");
  EXPECT_EQ(menu.TextAt(3).value, "0 sec");
  EXPECT_EQ(menu.TextAt(4).value, "0");
  EXPECT_TRUE(menu.TextAt(5).value.starts_with("5 min"));
  EXPECT_EQ(menu.TextAt(7).label, "Today");
  EXPECT_EQ(menu.TextAt(7).percent, 60);
  EXPECT_EQ(menu.TextAt(8).label, "Yesterday");
  EXPECT_EQ(menu.TextAt(14).value, "3 min");
  EXPECT_EQ(menu.TextAt(15).value, "1");
  EXPECT_EQ(menu.TextAt(16).value, "1 day");
  EXPECT_EQ(menu.TextAt(17).value, "1 day");
  EXPECT_EQ(menu.TextAt(6).label, "Last 30 days");
  const auto reads = fixture.storage.reads.size();
  for (int i = 0; i < 6; ++i) {
    fixture.Go(Button::kDown);
  }
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(menu.Title(), "Last 30 days");
  ASSERT_EQ(menu.Count(), 32U);
  EXPECT_EQ(menu.TextAt(0).value, "3 min");
  EXPECT_EQ(menu.TextAt(1).value, "1");
  EXPECT_EQ(menu.TextAt(2).percent, 60);
  EXPECT_EQ(menu.TextAt(31).label, "2027-12-03");
  fixture.Go(Button::kBack);
  EXPECT_EQ(menu.Title(), "Reading statistics");
  EXPECT_EQ(menu.Mark(), 6U);
  fixture.Wait(200'000'000);
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.storage.reads.size(), reads);
  EXPECT_EQ(fixture.storage.writes, writes);
  EXPECT_EQ(fixture.viewer->Statistics().session.pages, 0U);
  fixture.Go(Button::kConfirm);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
}

TEST(ScreenSwitcher, LibraryStatsShowOneLineOnAnEmptyCard) {
  Fixture fixture;
  fixture.openFirst = false;
  fixture.StartAgain();
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  const int writes = fixture.storage.writes;
  fixture.Go(Button::kLeft);
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  const auto& menu = fixture.switcher->Settings()->Menu();
  ASSERT_EQ(menu.Count(), 1U);
  EXPECT_EQ(menu.TextAt(0).label, "No reading history");
  EXPECT_TRUE(menu.TextAt(0).second.empty());
  fixture.Go(Button::kConfirm);
  EXPECT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(fixture.storage.writes, writes);
}

TEST(ScreenSwitcher, LibraryStatsShowDailyReadingBeforeTheFirstLifetimeCheckpoint) {
  LocalClock clock;
  Fixture fixture;
  fixture.wallClock = &clock;
  fixture.openFirst = false;
  ReadingStats saved;
  saved.StartCalendar(kNewYear, 0);
  saved.OpenBook("a.epub", {});
  saved.BeginPage(0, 100);
  saved.EndPage(30'000'000);
  StatsStore store(fixture.storage);
  ASSERT_TRUE(store.SetGoal(saved, 5));

  fixture.StartAgain();
  fixture.Go(Button::kLeft);
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  const auto& menu = fixture.switcher->Settings()->Menu();
  ASSERT_GT(menu.Count(), 7U);
  EXPECT_EQ(menu.TextAt(0).value, "0 sec");
  EXPECT_EQ(menu.TextAt(7).label, "Today");
  EXPECT_EQ(menu.TextAt(7).value, "30 sec");
}

TEST(ScreenSwitcher, LibraryStatsSaveTheGoalImmediatelyInAnEmptyLibrary) {
  LocalClock clock;
  Fixture fixture;
  fixture.wallClock = &clock;
  fixture.openFirst = false;
  fixture.StartAgain();
  fixture.Go(Button::kLeft);
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  const auto& menu = fixture.switcher->Settings()->Menu();
  ASSERT_EQ(menu.Count(), 2U);
  EXPECT_EQ(menu.TextAt(0).label, "No reading history");
  EXPECT_EQ(menu.TextAt(1).label, "Daily goal");
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(menu.Title(), "Daily goal");
  ASSERT_EQ(menu.TextAt(menu.Mark()).label, "Off");
  fixture.Go(Button::kDown);
  fixture.storage.failSyncs = true;
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(menu.Title(), "Save failed. Try again.");
  fixture.Go(Button::kBack);
  EXPECT_TRUE(menu.TextAt(1).value.starts_with("Off"));
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(menu.Title(), "Daily goal");
  EXPECT_EQ(menu.Mark(), 0U);
  fixture.storage.failSyncs = false;
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(menu.Title(), "Reading statistics");
  EXPECT_TRUE(menu.TextAt(1).value.starts_with("5 min"));
  ReadingStats onCard;
  StatsStore store(fixture.storage);
  onCard.StartCalendar(kNewYear, 0);
  ASSERT_TRUE(store.Load(onCard, {}));
  EXPECT_EQ(onCard.DayAt(0, 0).goalMinutes, 5U);
  const int writes = fixture.storage.writes;
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(menu.TextAt(menu.Mark()).label, "5 min");
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(fixture.storage.writes, writes);
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kUp);
  fixture.Go(Button::kConfirm);
  EXPECT_TRUE(menu.TextAt(1).value.starts_with("Off"));
  ReadingStats off;
  off.StartCalendar(kNewYear, 0);
  ASSERT_TRUE(store.Load(off, {}));
  EXPECT_EQ(off.DayAt(0, 0).goalMinutes, 0U);
}

TEST(ScreenSwitcher, LibraryStatsKeepTheGoalWhenClearingHistoryWithoutAnOpenBook) {
  LocalClock clock;
  Fixture fixture;
  fixture.wallClock = &clock;
  fixture.openFirst = false;
  ReadingStats saved;
  StatsStore store(fixture.storage);
  saved.StartCalendar(kNewYear, 0);
  saved.ChooseGoal(5);
  saved.OpenBook("a.epub", {});
  saved.BeginPage(0, 100, true);
  saved.EndPage(90'000'000);
  ASSERT_TRUE(store.Save(saved, "a.epub", true, 90'000'000));

  fixture.StartAgain();
  fixture.Go(Button::kLeft);
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  const auto& menu = fixture.switcher->Settings()->Menu();
  EXPECT_EQ(menu.TextAt(7).percent, 30);
  for (auto i = menu.Mark() + 1; i < menu.Count(); ++i) {
    fixture.Go(Button::kDown);
  }
  ASSERT_EQ(menu.TextAt(menu.Mark()).label, "All history");
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(menu.Title(), "Clear all history?");
  EXPECT_EQ(menu.TextAt(menu.Mark()).label, "Cancel");
  const int writes = fixture.storage.writes;
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(fixture.storage.writes, writes);
  EXPECT_EQ(menu.TextAt(1).value, "1");
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(menu.Title(), "Reading statistics");
  EXPECT_EQ(menu.TextAt(menu.Mark()).value, "Cleared");
  EXPECT_EQ(menu.TextAt(1).value, "0");
  EXPECT_EQ(menu.TextAt(7).value, "0 sec");
  EXPECT_EQ(menu.TextAt(16).value, "0 days");
  fixture.StartAgain();
  fixture.Go(Button::kLeft);
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  const auto& reopened = fixture.switcher->Settings()->Menu();
  ASSERT_EQ(reopened.Count(), 2U);
  EXPECT_EQ(reopened.TextAt(0).label, "No reading history");
  EXPECT_TRUE(reopened.TextAt(1).value.starts_with("5 min"));
}

TEST(ScreenSwitcher, LibraryStatsCanRetryClearingWithoutAClockAndResumeThePausedPage) {
  Fixture fixture;
  fixture.Book("book", {Short(60)});
  fixture.StartAgain();
  fixture.Go(Button::kDown);
  fixture.Wait(5'000'000);
  const auto where = fixture.Where();
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  fixture.Go(Button::kLeft);
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  const auto& menu = fixture.switcher->Settings()->Menu();
  for (int i = 0; i < 5; ++i) {
    fixture.Go(Button::kDown);
  }
  ASSERT_EQ(menu.TextAt(menu.Mark()).label, "All history");
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(menu.Title(), "Clear all history?");
  fixture.Go(Button::kDown);
  fixture.storage.failSyncs = true;
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(menu.Title(), "Clear all history?");
  EXPECT_EQ(menu.TextAt(1).third, "Save failed. Try again.");
  EXPECT_GT(fixture.viewer->Statistics().session.pages, 0U);
  fixture.storage.failSyncs = false;
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(menu.TextAt(5).value, "Cleared");
  EXPECT_EQ(fixture.viewer->Statistics().session.pages, 0U);
  EXPECT_EQ(fixture.viewer->Statistics().book.pages, 0U);
  fixture.Go(Button::kBack);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.Where(), where);
  EXPECT_EQ(fixture.viewer->Statistics().lifetime.pages, 0U);
}

TEST(ScreenSwitcher, StatsTabWithoutAClockShowsTotalsAndPreservesThePausedPage) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.StartAgain();
  fixture.Wait(10'000'000);
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  const auto paused = fixture.viewer->Statistics().session;
  fixture.TouchAt(fixture.viewer->PageWidth() * 5 / 6, 1);
  fixture.Settle();
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  const auto& menu = fixture.switcher->Settings()->Menu();
  ASSERT_EQ(menu.Title(), "Reading statistics");
  ASSERT_EQ(menu.Count(), 6U);
  EXPECT_EQ(menu.TextAt(1).value, "1");
  EXPECT_EQ(menu.TextAt(3).value, menu.TextAt(0).value);
  EXPECT_EQ(menu.TextAt(4).value, "1");
  fixture.Wait(200'000'000);
  fixture.TouchAt(fixture.viewer->PageWidth() / 2, 1);
  fixture.Settle();
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  EXPECT_EQ(fixture.switcher->Settings()->Menu().Title(), "Settings");
  fixture.Press(Button::kRight);
  fixture.Press(Button::kDown);
  fixture.Settle();
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  EXPECT_EQ(fixture.switcher->Settings()->Menu().Title(), "Reading statistics");
  EXPECT_EQ(fixture.switcher->Settings()->Menu().Mark(), 1U);
  fixture.Go(Button::kBack);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(fixture.viewer->Statistics().session.timeUs, paused.timeUs);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->Statistics().session.pages, 1U);
  EXPECT_LT(fixture.viewer->Statistics().session.timeUs, paused.timeUs + 100'000);
}

TEST(ScreenSwitcher, LibraryStatsRetryUnreadHistoryAndCanSleepOnTheTab) {
  Fixture fixture;
  fixture.openFirst = false;
  ReadingStats saved;
  saved.OpenBook("old.epub", {});
  saved.BeginPage(0, 100);
  saved.EndPage(12'000'000);
  StatsStore store(fixture.storage);
  ASSERT_TRUE(store.Save(saved, "old.epub", true, 0));
  fixture.StartAgain();
  fixture.storage.failReads = true;
  fixture.Go(Button::kLeft);
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  EXPECT_EQ(fixture.switcher->Settings()->Menu().Count(), 1U);
  EXPECT_EQ(fixture.switcher->Settings()->Menu().TextAt(0).label, "Cannot read statistics");
  EXPECT_EQ(fixture.switcher->Settings()->Menu().TextAt(0).second, "Check the memory card.");
  fixture.storage.failReads = false;
  fixture.Go(Button::kBack);
  fixture.Go(Button::kLeft);
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  EXPECT_EQ(fixture.switcher->Settings()->Menu().TextAt(0).value, "12 sec");
  fixture.switcher->Sleep();
  fixture.Settle();
  EXPECT_TRUE(fixture.switcher->Resting());
}

TEST(BookViewer, ReadingStatsUseTheTimeSavedBeforeTheFirstBookOpens) {
  LocalClock clock;
  Fixture fixture;
  fixture.openFirst = false;
  fixture.wallClock = &clock;
  fixture.Book("book", {Short(30)});
  fixture.StartAgain();
  clock.time = DateTime{.year = 2028, .month = 2, .day = 28, .hour = 23, .minute = 59};
  ASSERT_NO_FATAL_FAILURE(SetClockFromLibrary(fixture));
  fixture.Wait(70'000'000);
  fixture.Go(Button::kBack);
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->HasPage());
  fixture.Wait(5'000'000);
  ASSERT_TRUE(fixture.Choose({"Daily reading"}, true));
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(4), "2028-02-27");
  EXPECT_EQ(fixture.viewer->ShownMenuText(2).value, "5 sec");
  EXPECT_EQ(clock.reads, 2);
}

TEST(BookViewer, ReadingStatsUseOnlySuccessfulClockChangesFromLibrarySettings) {
  LocalClock clock;
  Fixture fixture;
  fixture.wallClock = &clock;
  fixture.Book("book", {Short(30)});
  fixture.StartAgain();
  ASSERT_TRUE(fixture.Choose({"Daily reading", "Daily goal", "30 min"}));
  fixture.viewer->Sleep();
  fixture.Settle();

  clock.time = std::unexpected(WallClockStatus::kNotSet);
  fixture.StartAgain();
  for (const bool fail : {true, false}) {
    clock.failSet = fail;
    ASSERT_TRUE(fixture.Choose({"Library"}, true));
    ASSERT_NO_FATAL_FAILURE(SetClockFromLibrary(fixture));
    if (fail) {
      fixture.Go(Button::kBack);
    }
    fixture.Go(Button::kBack);
    fixture.Go(Button::kBack);
    ASSERT_EQ(fixture.switcher->Library(), nullptr);
    fixture.Wait(5'000'000);
  }
  ASSERT_TRUE(fixture.Choose({"Daily reading"}, true));
  EXPECT_TRUE(fixture.viewer->ShownMenuText(0).value.starts_with("30 min"));
  EXPECT_EQ(fixture.viewer->ShownMenuText(2).value, "5 sec");
  EXPECT_EQ(clock.reads, 4);
}

TEST(BookViewer, ReadingStatsLeaveDailyReadingAloneWithoutAValidDate) {
  Fixture fixture;
  LocalClock clock;
  fixture.Book("book", {Short(30)});
  for (const auto status : {WallClockStatus::kNotSet, WallClockStatus::kNoAnswer}) {
    clock.time = std::unexpected(status);
    fixture.wallClock = &clock;
    fixture.StartAgain();
    fixture.Wait(5'000'000);
    fixture.Go(Button::kConfirm);
    EXPECT_EQ(fixture.viewer->ShownMenuCount(), 4U);
    EXPECT_EQ(fixture.viewer->ShownMenuLabel(2), "Reading statistics");
    EXPECT_EQ(fixture.viewer->ShownMenuLabel(3), "Library");
    fixture.viewer->Sleep();
    fixture.Settle();
    EXPECT_FALSE(fixture.storage.Has(DailyPath()));
    EXPECT_EQ(fixture.viewer->Statistics().session.pages, 1U);
  }
}

TEST(ReadingStats, RecentPaceTracksChangesWithoutRewritingTotals) {
  ReadingStats stats;
  stats.OpenBook("book", {});
  const auto read = [&](int pages, std::uint64_t duration) {
    for (int i = 0; i < pages; ++i) {
      stats.BeginPage(0, 100);
      stats.EndPage(duration, true);
    }
    return stats.Read(0).PaceUsPerCharacter();
  };
  EXPECT_EQ(read(40, 10'000'000), 100'000U);
  const auto faster = read(8, 4'000'000);
  EXPECT_GT(faster, 55'000U);
  EXPECT_LT(faster, 65'000U);
  EXPECT_GT(read(8, 20'000'000), 140'000U);
  const auto snapshot = stats.Read(0);
  EXPECT_EQ(snapshot.book.pages, 56U);
  EXPECT_EQ(snapshot.book.paceTimeUs, 592'000'000U);
  EXPECT_EQ(snapshot.book.paceCharacters, 5600U);
  EXPECT_EQ(snapshot.session.timeUs, 592'000'000U);
}

TEST(ReadingStats, WeightsByCharactersAndIgnoresIneligibleVisits) {
  ReadingStats stats;
  stats.OpenBook("book", {});
  stats.BeginPage(0, 100);
  stats.EndPage(10'000'000, true);
  stats.BeginPage(0, 300);
  stats.EndPage(10'000'000, true);
  // The sums are 18.75 seconds and 387.5 characters.
  EXPECT_EQ(stats.Read(0).PaceUsPerCharacter(), 48'387U);
  stats.BeginPage(0, 1);
  stats.EndPage(10'000'000, false);
  stats.BeginPage(0, 1);
  stats.EndPage(1'999'999, true);
  stats.BeginPage(0, 1);
  stats.EndPage(120'000'001, true);
  stats.BeginPage(0, 0);
  stats.EndPage(10'000'000, true);
  stats.BeginPage(0, 1);
  EXPECT_EQ(stats.Read(10'000'000).PaceUsPerCharacter(), 48'387U);
}

TEST(ReadingStats, SavesPaceWhenAPausedVisitEndsWithoutMoreTime) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  ReadingStats stats;
  stats.OpenBook("a.epub", {});
  stats.BeginPage(0, 100);
  stats.EndPage(10'000'000, true);
  stats.BeginPage(0, 300);
  stats.Pause(10'000'000);
  ASSERT_TRUE(store.Save(stats, "a.epub", true, 0));
  stats.EndPage(10'000'000, true);
  ASSERT_TRUE(store.Save(stats, "a.epub", true, 0));

  ReadingStats next;
  next.OpenBook("a.epub", {});
  ASSERT_TRUE(store.Load(next, "a.epub"));
  EXPECT_EQ(next.Read(0).PaceUsPerCharacter(), 48'387U);
  next.OpenBook("b.epub", {});
  EXPECT_EQ(next.Read(0).PaceUsPerCharacter(), 0U);
  next.OpenBook("a.epub", {});
  EXPECT_EQ(next.Read(0).PaceUsPerCharacter(), 48'387U);
  ASSERT_TRUE(store.Reset(next, "a.epub", ReadingStats::Scope::kBook, 0));
  EXPECT_EQ(next.Read(0).PaceUsPerCharacter(), 0U);
  next.BeginPage(0, 20);
  next.EndPage(4'000'000, true);
  EXPECT_EQ(next.Read(0).PaceUsPerCharacter(), 200'000U);
  ASSERT_TRUE(store.Reset(next, "a.epub", ReadingStats::Scope::kAll, 0));
  EXPECT_EQ(next.Read(0).PaceUsPerCharacter(), 0U);
}

TEST(ReadingStats, LoadingAfterAReadFailureAgesSavedPaceOnce) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  ReadingStats stats;
  stats.OpenBook("a.epub", {});
  stats.BeginPage(0, 100);
  stats.EndPage(10'000'000, true);
  stats.BeginPage(0, 300);
  stats.EndPage(10'000'000, true);
  ASSERT_TRUE(store.Save(stats, "a.epub", true, 0));

  ReadingStats next;
  next.OpenBook("a.epub", {});
  storage.failReads = true;
  EXPECT_FALSE(store.Load(next, "a.epub"));
  for (auto* reader : {&stats, &next}) {
    reader->BeginPage(0, 50);
    reader->EndPage(20'000'000, true);
    reader->BeginPage(0, 80);
    reader->EndPage(3'000'000, true);
  }
  storage.failReads = false;
  ASSERT_TRUE(store.Load(next, "a.epub"));
  ASSERT_TRUE(store.Load(next, "a.epub"));
  EXPECT_EQ(next.Read(0).PaceUsPerCharacter(), stats.Read(0).PaceUsPerCharacter());
}

TEST(ReadingStats, IncludesBothTimeLimitsButRejectsLongVisitsForPace) {
  ReadingStats stats;
  stats.OpenBook("book", {});
  const auto visit = [&](std::uint64_t duration) {
    stats.BeginPage(0, 100);
    stats.EndPage(duration, true);
  };
  visit(1'999'999);
  EXPECT_EQ(stats.Read(0).session.pages, 0U);
  visit(2'000'000);
  visit(120'000'000);
  visit(120'000'001);
  const auto totals = stats.Read(0).book;
  EXPECT_EQ(totals.pages, 3U);
  EXPECT_EQ(totals.timeUs, 242'000'000U);
  EXPECT_EQ(totals.characters, 300U);
  EXPECT_EQ(totals.paceTimeUs, 122'000'000U);
  EXPECT_EQ(totals.paceCharacters, 200U);
}

TEST(ReadingStats, CountsOneVisitAcrossPausesAndRepeatedReads) {
  ReadingStats stats;
  stats.OpenBook("book", {});
  stats.BeginPage(100, 10);
  stats.Pause(90);  // A press that came during the refresh.
  EXPECT_EQ(stats.Read(500).session.timeUs, 0U);
  stats.Resume(1'000'000);
  stats.Pause(2'000'000);
  stats.Resume(12'000'000);
  EXPECT_EQ(stats.Read(13'000'000).session.timeUs, 2'000'000U);
  EXPECT_EQ(stats.Read(14'000'000).session.timeUs, 3'000'000U);
  stats.EndPage(15'000'000, true);
  stats.EndPage(16'000'000);
  const auto totals = stats.Read(17'000'000).session;
  EXPECT_EQ(totals.timeUs, 4'000'000U);
  EXPECT_EQ(totals.paceTimeUs, 4'000'000U);
  EXPECT_EQ(totals.pages, 1U);
}

TEST(ReadingStats, FinishesABookOnlyWhereTheReaderPassesItsLastPage) {
  ReadingStats stats;
  stats.PassEnd();
  EXPECT_EQ(stats.Read(0).lifetime.finished, 0U);
  stats.OpenBook("book", {});
  stats.PassEnd();
  stats.BeginPage(0, 10);
  stats.PassEnd();
  EXPECT_EQ(stats.Read(0).lifetime.finished, 0U);
  stats.BeginPage(0, 10, true);
  EXPECT_EQ(stats.Read(0).lifetime.finished, 0U);
  stats.PassEnd();
  EXPECT_EQ(stats.Read(0).lifetime.finished, 1U);
  stats.PassEnd();
  stats.EndPage(5'000'000, true);
  EXPECT_EQ(stats.Read(5'000'000).lifetime.finished, 1U);
}

TEST(ReadingStats, KeepsSessionTotalsWhenBooksAreReplacedOrEvicted) {
  ReadingStats stats;
  bn::epub::BundleBook book;
  for (const std::string_view name : {"a", "b", "c", "d", "a", "e"}) {
    stats.OpenBook(name, book);
    stats.BeginPage(0, 10);
    stats.CloseBook(3'000'000);
  }
  stats.OpenBook("a", book);
  EXPECT_EQ(stats.Read(0).book.pages, 2U);
  stats.CloseBook(0);
  stats.OpenBook("b", book);
  EXPECT_EQ(stats.Read(0).book.pages, 0U);
  stats.CloseBook(0);
  ++book.epubDirectoryChecksum;
  stats.OpenBook("a", book);
  EXPECT_EQ(stats.Read(0).book.pages, 0U);
  EXPECT_EQ(stats.Read(0).session.pages, 6U);
}

TEST(BookViewer, ReadingStatsUseThePageShownAndStopAtThePress) {
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {Short(11), Short(9)});
  fixture.Start();
  fixture.Settle();
  fixture.clock.now += 3'000'000;
  fixture.Press(Button::kDown);
  fixture.clock.now += 60'000'000;  // The time of the page turn does not count.
  fixture.Settle();
  const auto first = fixture.viewer->Statistics().book;
  EXPECT_EQ(first.pages, 1U);
  EXPECT_EQ(first.characters, 18U);
  EXPECT_EQ(first.paceCharacters, 18U);
  EXPECT_GE(first.paceTimeUs, 3'000'000U);
  EXPECT_LT(first.paceTimeUs, 3'100'000U);
  fixture.Wait(4'000'000);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->Statistics().book.paceCharacters, 22U);
}

TEST(BookViewer, ReadingStatsExcludeRapidTurnsAndCountRereadingWithoutBackwardOrChapterPace) {
  Fixture fixture;
  fixture.Book("book", {Short(30), Short(9)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Wait(3'000'000);
  fixture.Go(Button::kUp);
  fixture.Wait(3'000'000);
  fixture.Go(Button::kRight);
  const auto totals = fixture.viewer->Statistics().session;
  EXPECT_EQ(totals.pages, 2U);
  EXPECT_EQ(totals.characters, 36U);
  EXPECT_EQ(totals.paceTimeUs, 0U);
}

TEST(BookViewer, ReadingStatsExcludeSkippedPagesFromPace) {
  Fixture fixture;
  fixture.Book("book", {Short(40)});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(4'000'000);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 18+0");
  const auto totals = fixture.viewer->Statistics().session;
  EXPECT_EQ(totals.pages, 1U);
  EXPECT_EQ(totals.paceCharacters, 0U);
}

TEST(BookViewer, ReadingStatsShareOneCapAcrossMenuAndRedraw) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(70'000'000);
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  const auto before = fixture.viewer->Statistics().book.timeUs;
  fixture.Wait(300'000'000);
  EXPECT_EQ(fixture.viewer->Statistics().book.timeUs, before);
  fixture.Go(Button::kBack);
  fixture.Wait(60'000'000);
  fixture.Go(Button::kDown);
  const auto totals = fixture.viewer->Statistics().book;
  EXPECT_EQ(totals.pages, 1U);
  EXPECT_EQ(totals.timeUs, 120'000'000U);
  EXPECT_EQ(totals.paceTimeUs, 0U);
}

TEST(BookViewer, ReadingStatisticsUseTheDisplayedPageAndPauseInTheMenu) {
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.drawAhead = true;
  fixture.Book("book", {Short(1), Short(1), Short(58)});
  fixture.StartAgain();
  fixture.Wait(5'000'000);
  fixture.Go(Button::kDown);
  fixture.Wait(3'000'000);
  ASSERT_TRUE(fixture.Choose({"Reading statistics"}, true));
  EXPECT_EQ(fixture.viewer->ShownMenuText(1).value, "2");
  EXPECT_EQ(fixture.viewer->ShownMenuText(3).value, "2");
  EXPECT_EQ(fixture.viewer->ShownMenuText(4).value, "3%");
  EXPECT_EQ(fixture.viewer->ShownMenuText(6).value, "Done");
  // 58 paragraphs of five seconds each are left, which is 4 minutes 50 seconds.
  EXPECT_EQ(fixture.viewer->ShownMenuText(7).value, "~5 min");
  const auto before = fixture.viewer->Statistics().book.timeUs;
  fixture.Wait(300'000'000);
  EXPECT_EQ(fixture.viewer->Statistics().book.timeUs, before);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
}

TEST(BookViewer, ReadingStatsResumeAfterCancellationAndStopAtSleep) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(3'000'000);
  fixture.Press(Button::kDown);
  fixture.viewer->Tick();
  fixture.Press(Button::kUp);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  fixture.Wait(4'000'000);
  fixture.viewer->Sleep();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->CurrentState(), BookViewer::State::kAsleep);
  fixture.clock.now += 600'000'000;
  const auto totals = fixture.viewer->Statistics().book;
  EXPECT_EQ(totals.pages, 1U);
  EXPECT_GE(totals.timeUs, 7'000'000U);
  EXPECT_LT(totals.timeUs, 7'100'000U);
  EXPECT_EQ(totals.paceTimeUs, 0U);
}

TEST(BookViewer, ReadingStatsKeepBookTotalsAndIgnoreNotesAndLibraryTime) {
  Fixture fixture;
  fixture.Book("a", {CutShort(2, bn::epub::ImportReason::kNoMemory)});
  fixture.Book("b", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(3'000'000);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kCutShort);
  fixture.Wait(60'000'000);
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  EXPECT_EQ(fixture.viewer->Statistics().book.timeUs, 0U);
  fixture.Wait(5'000'000);
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  const auto before = fixture.viewer->Statistics().session.timeUs;
  fixture.Wait(60'000'000);
  EXPECT_EQ(fixture.viewer->Statistics().session.timeUs, before);
  fixture.Go(Button::kBack);
  ASSERT_TRUE(fixture.Choose({"Library", "a"}));
  const auto totals = fixture.viewer->Statistics();
  EXPECT_EQ(totals.session.pages, 2U);
  EXPECT_EQ(totals.session.paceTimeUs, 0U);
  EXPECT_EQ(totals.book.characters, 4U);
  EXPECT_LT(totals.session.timeUs, 8'100'000U);
}

TEST(BookViewer, ReadingStatsCapAnUnattendedPageWithoutWakingTheReaderOrWritingAgain) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kSaveAfterUs);
  ASSERT_TRUE(fixture.viewer->Idle());
  const int writes = fixture.storage.writes;
  fixture.clock.now += BookViewer::kSleepAfterUs;
  EXPECT_EQ(fixture.viewer->Statistics().session.timeUs, 120'000'000U);
  EXPECT_TRUE(fixture.viewer->Idle());
  fixture.Settle();
  EXPECT_EQ(fixture.storage.writes, writes);
  fixture.viewer->Sleep();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Statistics().session.timeUs, 120'000'000U);
  EXPECT_EQ(fixture.viewer->Statistics().session.pages, 1U);
}

TEST(BookViewer, ReadingStatsExcludeFailedRefreshAndPanelDowntime) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(3'000'000);
  fixture.display.failWrites = true;
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  const auto before = fixture.viewer->Statistics().session.timeUs;
  fixture.Wait(15'000'000);
  fixture.display.failWrites = false;
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->Shown(), 2U);
  const auto totals = fixture.viewer->Statistics().session;
  EXPECT_EQ(totals.timeUs, before);
  EXPECT_EQ(totals.pages, 1U);
  EXPECT_EQ(totals.paceTimeUs, 0U);
}

std::string StatsPath(const std::string& name) {
  return std::string(bn::reader::kStatsFolder) + "/" + bn::reader::BundleName(Fixture::EpubOf(name));
}

TEST(ReadingStats, OlderBookRecordsSeedRecentPaceWithoutDominatingNewTurns) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  std::array<std::uint8_t, bn::core::kSlotBytes> slot{};
  bn::core::StoreLe64(slot, 20, 4'800'000'000);
  bn::core::StoreLe64(slot, 28, 400);
  bn::core::StoreLe64(slot, 36, 4000);
  bn::core::StoreLe64(slot, 44, 4'800'000'000);
  bn::core::StoreLe64(slot, 52, 4000);
  bn::core::SealSlot({.magic = {'B', 'N', 'R', 'S'}, .version = 1}, 1, slot);
  storage.Put(StatsPath("a"), {slot.begin(), slot.end()});
  ReadingStats stats;
  stats.OpenBook("a.epub", {});
  ASSERT_TRUE(store.Load(stats, "a.epub"));
  EXPECT_EQ(stats.Read(0).PaceUsPerCharacter(), 1'200'000U);
  stats.BeginPage(0, 100);
  stats.EndPage(15'000'000, true);
  EXPECT_EQ(stats.Read(0).PaceUsPerCharacter(), 640'000U);
  EXPECT_EQ(stats.Read(0).book.paceCharacters, 4100U);
}

TEST(BookViewer, ReadingStatsCheckpointOnlyCompletedVisitsWithADuePlace) {
  Fixture fixture;
  fixture.Book("book", {Short(60)});
  fixture.StartAgain();
  const auto path = StatsPath("book");
  for (int page = 0; page < 2; ++page) {
    fixture.Wait(60'000'000);
    fixture.Go(Button::kDown);
    fixture.Wait(BookViewer::kSaveAfterUs);
    EXPECT_FALSE(fixture.storage.Has(path));
  }
  fixture.Wait(60'000'000);
  fixture.Go(Button::kDown);
  EXPECT_FALSE(fixture.storage.Has(path));
  fixture.Wait(BookViewer::kSaveAfterUs);
  ASSERT_TRUE(fixture.storage.Has(path));
  EXPECT_EQ(fixture.storage.Contents(path).size(), bn::core::kSlotBytes);
  EXPECT_TRUE(fixture.viewer->Idle());
  const auto saved = fixture.viewer->Statistics().book;
  EXPECT_EQ(saved.pages, 3U);
  EXPECT_EQ(saved.characters, 54U);
  EXPECT_EQ(saved.paceTimeUs, saved.timeUs);
  const int writes = fixture.storage.writes;
  fixture.Wait(90'000'000);
  EXPECT_EQ(fixture.storage.writes, writes);
  fixture.StartAgain();
  const auto restored = fixture.viewer->Statistics();
  EXPECT_EQ(restored.session.pages, 0U);
  EXPECT_EQ(restored.lifetime.pages, saved.pages);
  EXPECT_EQ(restored.lifetime.timeUs, saved.timeUs);
  EXPECT_EQ(restored.book.pages, saved.pages);
  EXPECT_EQ(restored.book.timeUs, saved.timeUs);
  EXPECT_EQ(restored.book.paceCharacters, saved.paceCharacters);
  EXPECT_EQ(restored.book.paceTimeUs, saved.paceTimeUs);
  ASSERT_TRUE(fixture.Choose({"Reading statistics"}, true));
  EXPECT_EQ(fixture.viewer->ShownMenuText(1).value, "0");
  EXPECT_EQ(fixture.viewer->ShownMenuText(3).value, "3");
  EXPECT_EQ(fixture.viewer->ShownMenuText(5).value, "18 chars/min");
}

TEST(BookViewer, ReadingStatsCountFinishedBooksOnceWithoutAClockOrFooter) {
  Fixture fixture;
  fixture.Book("a", {Short(1), Short(1)});
  fixture.Book("b", {Short(1)});
  fixture.StartAgain();
  fixture.Wait(4'000'000);
  EXPECT_EQ(fixture.viewer->Statistics().lifetime.finished, 0U);
  fixture.Go(Button::kDown);
  fixture.Wait(1'000'000);
  EXPECT_EQ(fixture.viewer->Statistics().lifetime.finished, 0U);
  fixture.Wait(3'000'000);
  EXPECT_EQ(fixture.viewer->Statistics().lifetime.finished, 1U);
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  fixture.Wait(5'000'000);
  const auto before = fixture.viewer->Statistics();
  EXPECT_EQ(before.lifetime.finished, 2U);
  EXPECT_EQ(before.lifetime.pages, 3U);
  EXPECT_EQ(before.lifetime.timeUs, before.session.timeUs);
  fixture.viewer->Sleep();
  fixture.Settle();
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Statistics().lifetime.pages, 3U);
  fixture.Wait(3'000'000);
  ASSERT_TRUE(fixture.Choose({"Reading statistics"}, true));
  EXPECT_EQ(fixture.viewer->ShownMenuText(9).value, "4");
  EXPECT_EQ(fixture.viewer->ShownMenuText(10).value, "2");
}

TEST(BookViewer, ReadingStatsCountABookOnceWhereTheReaderGoesPastItsLastPage) {
  // The time on the last page before the reader turns forward. The first time
  // is long enough to finish the book without the turn, and the second is not.
  for (const std::uint64_t visit : {std::uint64_t{4'000'000}, std::uint64_t{500'000}}) {
    Fixture fixture;
    fixture.Book("book", {Short(12)});
    fixture.StartAgain();
    fixture.Wait(4'000'000);
    fixture.Go(Button::kDown);
    fixture.Wait(visit);
    const auto onLastPage = fixture.viewer->Statistics();
    fixture.Go(Button::kDown);
    ASSERT_TRUE(fixture.viewer->MenuOpen());
    EXPECT_EQ(fixture.viewer->Statistics().lifetime.finished, 1U) << visit;
    // The end of the book does not count as a page or as reading time.
    fixture.Wait(20'000'000);
    EXPECT_EQ(fixture.viewer->Statistics().lifetime.pages, onLastPage.lifetime.pages);
    EXPECT_LT(fixture.viewer->Statistics().lifetime.timeUs, onLastPage.lifetime.timeUs + 100'000);
    // Returns to the last page, where the same visit continues.
    fixture.Go(Button::kUp);
    fixture.Wait(4'000'000);
    fixture.Go(Button::kDown);
    fixture.Go(Button::kUp);
    EXPECT_EQ(fixture.viewer->Statistics().lifetime.finished, 1U) << visit;
    EXPECT_EQ(fixture.viewer->Statistics().lifetime.pages, 2U) << visit;
    // A visit after a restart does not count the book again either.
    fixture.viewer->Sleep();
    fixture.Settle();
    fixture.StartAgain();
    fixture.Wait(4'000'000);
    fixture.Go(Button::kDown);
    ASSERT_TRUE(fixture.viewer->MenuOpen());
    EXPECT_EQ(fixture.viewer->Statistics().lifetime.finished, 1U) << visit;
  }
}

TEST(BookViewer, ReadingStatsCountNoBookWhereAnEarlierPageHasNoChapterAfterIt) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.StartAgain();
  fixture.Wait(4'000'000);
  fixture.Go(Button::kRight);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Statistics().lifetime.finished, 0U);
}

TEST(BookViewer, ReadingStatsResetOnlyTheBookAndKeepTheCurrentVisitCapped) {
  Fixture fixture;
  fixture.Book("book", {Short(1)});
  fixture.StartAgain();
  fixture.Wait(90'000'000);
  ASSERT_TRUE(fixture.Choose({"Reading statistics", "Manage statistics", "This book", "Cancel"}));
  EXPECT_EQ(fixture.viewer->Statistics().book.pages, 1U);
  ASSERT_TRUE(fixture.Choose({"Reading statistics", "Manage statistics", "This book", "Reset this book"}));
  const auto reset = fixture.viewer->Statistics();
  EXPECT_EQ(reset.book.pages, 0U);
  EXPECT_EQ(reset.session.pages, 1U);
  EXPECT_EQ(reset.lifetime.finished, 1U);
  fixture.Wait(80'000'000);
  const auto after = fixture.viewer->Statistics();
  EXPECT_EQ(after.session.pages, 1U);
  EXPECT_EQ(after.lifetime.timeUs, ReadingStats::kMaximumUs);
  EXPECT_EQ(after.book.pages, 1U);
  EXPECT_LT(after.book.timeUs, 31'000'000U);
  ASSERT_TRUE(fixture.Choose({"Reading statistics", "Manage statistics", "This book", "Reset this book"}));
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Statistics().book.pages, 0U);
  fixture.Wait(5'000'000);
  EXPECT_EQ(fixture.viewer->Statistics().lifetime.finished, 1U);
}

TEST(BookViewer, ReadingStatsClearAllHistoryAcrossBooksAndRestartButKeepGoalAndPlace) {
  LocalClock clock;
  Fixture fixture;
  fixture.wallClock = &clock;
  fixture.Book("a", {Short(1)});
  fixture.Book("b", {Short(60)});
  fixture.StartAgain();
  ASSERT_TRUE(fixture.Choose({"Daily reading", "Daily goal", "30 min"}));
  fixture.Wait(4'000'000);
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  fixture.Wait(5'000'000);
  fixture.Go(Button::kDown);
  fixture.Wait(5'000'000 + BookViewer::kSaveAfterUs);
  const auto where = fixture.Where();
  ASSERT_TRUE(fixture.Choose({"Reading statistics", "Manage statistics", "All history"}, true));
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(fixture.viewer->ShownMenuMark()), "Cancel");
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->Statistics().lifetime.pages, 3U);
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(fixture.viewer->Statistics().session.pages, 0U);
  EXPECT_EQ(fixture.viewer->Statistics().book.pages, 0U);
  EXPECT_EQ(fixture.viewer->Statistics().lifetime.finished, 0U);
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), where);
  EXPECT_EQ(fixture.viewer->Statistics().lifetime.pages, 0U);
  EXPECT_EQ(fixture.viewer->Statistics().book.pages, 0U);
  ASSERT_TRUE(fixture.Choose({"Daily reading"}, true));
  EXPECT_TRUE(fixture.viewer->ShownMenuText(0).value.starts_with("30 min"));
  EXPECT_EQ(fixture.viewer->ShownMenuText(2).value, "0 sec");
  EXPECT_EQ(fixture.viewer->ShownMenuText(12).value, "0 days");
  fixture.Go(Button::kBack);
  fixture.Go(Button::kBack);
  ASSERT_TRUE(fixture.Choose({"Library", "a"}));
  EXPECT_EQ(fixture.viewer->Statistics().book.pages, 0U);
  fixture.Wait(4'000'000);
  EXPECT_EQ(fixture.viewer->Statistics().lifetime.finished, 1U);
  fixture.viewer->Sleep();
  fixture.Settle();
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Statistics().book.pages, 1U);
  EXPECT_EQ(fixture.viewer->Statistics().lifetime.pages, 1U);
}

TEST(BookViewer, ReadingStatsReportResetFailuresAndAllowRetry) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.StartAgain();
  fixture.Wait(5'000'000);
  fixture.storage.refusedDirectory = bn::reader::kStatsFolder;
  ASSERT_TRUE(fixture.Choose({"Reading statistics", "Manage statistics", "All history", "Clear all history"}, true));
  EXPECT_EQ(fixture.viewer->ShownMenuText(1).third, "Save failed. Try again.");
  EXPECT_EQ(fixture.viewer->Statistics().book.pages, 1U);
  fixture.storage.refusedDirectory.clear();
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(fixture.viewer->ShownMenuText(1).value, "Cleared");
  EXPECT_EQ(fixture.viewer->Statistics().lifetime.pages, 0U);
}

TEST(BookViewer, ReadingStatsSaveOnSleepEvenWhenThePlaceIsUnchanged) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.StartAgain();
  fixture.Wait(5'000'000);
  fixture.viewer->Sleep();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->CurrentState(), BookViewer::State::kAsleep);
  const auto first = fixture.viewer->Statistics().book;
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Statistics().book.timeUs, first.timeUs);
  fixture.Wait(600'000'000);
  fixture.viewer->Sleep();
  fixture.Settle();
  fixture.StartAgain();
  const auto restored = fixture.viewer->Statistics();
  EXPECT_EQ(restored.book.timeUs, first.timeUs + ReadingStats::kMaximumUs);
  EXPECT_EQ(restored.book.pages, 2U);
  EXPECT_EQ(restored.book.characters, 36U);
  EXPECT_EQ(restored.book.paceTimeUs, 0U);
  EXPECT_EQ(restored.session.timeUs, 0U);
}

TEST(BookViewer, ReadingStatsReturningFromLibraryDoesNotCountTheSavedPageTwice) {
  Fixture fixture;
  fixture.Book("a", {Short(30)});
  fixture.Book("b", {Short(30)});
  fixture.StartAgain();
  fixture.Wait(3'000'000);
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  ASSERT_TRUE(fixture.storage.Has(StatsPath("a")));
  fixture.Wait(300'000'000);
  fixture.Go(Button::kBack);
  fixture.Wait(4'000'000);
  fixture.Go(Button::kDown);
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  EXPECT_EQ(fixture.viewer->Statistics().book.pages, 0U);
  EXPECT_EQ(fixture.storage.Contents(StatsPath("a")).size(), 2 * bn::core::kSlotBytes);
  fixture.Wait(5'000'000);
  ASSERT_TRUE(fixture.Choose({"Library", "a"}));
  fixture.Wait(BookViewer::kSaveAfterUs);
  fixture.StartAgain();
  const auto restored = fixture.viewer->Statistics().book;
  EXPECT_EQ(fixture.viewer->Statistics().lifetime.pages, 2U);
  EXPECT_EQ(restored.pages, 1U);
  EXPECT_EQ(restored.paceCharacters, 18U);
  EXPECT_GE(restored.timeUs, 7'000'000U);
  EXPECT_LT(restored.timeUs, 7'100'000U);
  EXPECT_EQ(restored.timeUs, restored.paceTimeUs);
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  EXPECT_EQ(fixture.viewer->Statistics().book.pages, 1U);
}

TEST(BookViewer, ReadingStatsFailureDoesNotPreventSavingThePlaceOrSleeping) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.StartAgain();
  fixture.storage.refusedDirectory = bn::reader::kStatsFolder;
  fixture.Wait(5'000'000);
  fixture.Go(Button::kDown);
  fixture.viewer->Sleep();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), BookViewer::State::kAsleep);
  EXPECT_TRUE(fixture.Said("book: could not save the reading statistics"));
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 9+0");
  EXPECT_FALSE(fixture.storage.Has(StatsPath("book")));
}

TEST(ReadingStats, RestoresLargeTotalsAfterEvictionAndRejectsAReplacedEpub) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  ReadingStats stats;
  bn::epub::BundleBook book;
  stats.OpenBook("a.epub", book);
  ASSERT_TRUE(store.Load(stats, "a.epub"));
  for (int page = 0; page < 40; ++page) {
    stats.BeginPage(0, 100);
    stats.EndPage(120'000'000, true);
  }
  ASSERT_TRUE(store.Save(stats, "a.epub", false, 0));
  stats.CloseBook(0);
  for (const std::string_view name : {"b.epub", "c.epub", "d.epub", "e.epub"}) {
    stats.OpenBook(name, book);
    stats.CloseBook(0);
  }
  stats.OpenBook("a.epub", book);
  ASSERT_TRUE(store.Load(stats, "a.epub"));
  EXPECT_EQ(stats.Read(0).book.timeUs, 4'800'000'000ULL);
  EXPECT_EQ(stats.Read(0).book.paceTimeUs, 4'800'000'000ULL);
  EXPECT_EQ(stats.Read(0).session.pages, 40U);
  stats.CloseBook(0);
  ++book.epubDirectoryChecksum;
  stats.OpenBook("a.epub", book);
  ASSERT_TRUE(store.Load(stats, "a.epub"));
  EXPECT_EQ(stats.Read(0).book.pages, 0U);
}

TEST(ReadingStats, CheckpointsUseOneWritePerChangedRecordAndSkipUnchangedSaves) {
  for (const bool clock : {false, true}) {
    bn::test::FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    StatsStore store(storage);
    ReadingStats stats;
    if (clock) {
      stats.StartCalendar(kNewYear, 0);
    }
    stats.OpenBook("a.epub", {});
    ASSERT_TRUE(store.Load(stats, "a.epub"));
    for (int checkpoint = 0; checkpoint < 3; ++checkpoint) {
      const auto reads = storage.reads.size();
      const int writes = storage.writes;
      const int syncs = storage.syncs;
      for (int page = 0; page < 3; ++page) {
        stats.BeginPage(0, 10);
        stats.EndPage(60'000'000);
        EXPECT_EQ(storage.reads.size(), reads);
        EXPECT_EQ(storage.writes, writes);
        ASSERT_TRUE(store.Save(stats, "a.epub", false, 0));
      }
      const int records = clock ? 3 : 2;
      EXPECT_EQ(storage.writes - writes, records);
      EXPECT_EQ(storage.syncs - syncs, records);
      const auto savedReads = storage.reads.size();
      ASSERT_TRUE(store.Save(stats, "a.epub", true, 0));
      EXPECT_EQ(storage.reads.size(), savedReads);
      EXPECT_EQ(storage.writes - writes, records);
      EXPECT_EQ(storage.syncs - syncs, records);
    }
  }
}

TEST(ReadingStats, SavingAnotherBookExcludesAnUncommittedFinishUntilRetry) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  ReadingStats stats;
  stats.OpenBook("a.epub", {});
  stats.BeginPage(0, 10, true);
  stats.EndPage(4'000'000);
  storage.failWriteAfter = 0;
  ASSERT_FALSE(store.Save(stats, "a.epub", true, 0));
  stats.CloseBook(0);
  stats.OpenBook("b.epub", {});
  stats.BeginPage(0, 10, true);
  stats.EndPage(4'000'000);
  ASSERT_TRUE(store.Save(stats, "b.epub", true, 0));
  EXPECT_EQ(stats.Read(0).lifetime.finished, 2U);
  ReadingStats saved;
  ASSERT_TRUE(store.Load(saved, "b.epub"));
  EXPECT_EQ(saved.Read(0).lifetime.finished, 1U);
  stats.CloseBook(0);
  stats.OpenBook("a.epub", {});
  ASSERT_TRUE(store.Save(stats, "a.epub", true, 0));
  ReadingStats restored;
  ASSERT_TRUE(store.Load(restored, "a.epub"));
  EXPECT_EQ(restored.Read(0).lifetime.finished, 2U);
}

TEST(ReadingStats, CountsOneFinishAfterEitherWriteFailsAndAnotherBookOpensFirst) {
  for (const int failed : {0, 1}) {
    SCOPED_TRACE(failed);
    Fixture fixture;
    auto& storage = fixture.storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    bn::reader::BookShelf shelf(storage, fixture.clock, fixture.stream);
    shelf.BeginOpen("a.epub");
    ReadingStats stats;
    stats.OpenBook("a.epub", {});
    shelf.ReadStats(stats);
    stats.BeginPage(0, 20, true);
    stats.EndPage(4'000'000);
    storage.failWriteAfter = failed;
    shelf.SaveStats(stats, true);
    ASSERT_EQ(storage.writesFailed, 1);
    storage.PowerOff();
    storage.PowerOn();

    ReadingStats other;
    shelf.BeginOpen("b.epub");
    other.OpenBook("b.epub", {});
    shelf.ReadStats(other);
    other.BeginPage(0, 20, true);
    other.EndPage(4'000'000);
    shelf.SaveStats(other, true);
    storage.PowerOff();
    storage.PowerOn();

    ReadingStats restored;
    shelf.BeginOpen("a.epub");
    restored.OpenBook("a.epub", {});
    shelf.ReadStats(restored);
    restored.BeginPage(0, 20, true);
    restored.EndPage(5'000'000);
    EXPECT_EQ(restored.Read(5'000'000).lifetime.finished, 2U);
    shelf.SaveStats(restored, true);
    ReadingStats finalStats;
    finalStats.OpenBook("a.epub", {});
    shelf.ReadStats(finalStats);
    EXPECT_EQ(finalStats.Read(0).lifetime.finished, 2U);
  }
}

TEST(ReadingStats, RetriesAnInterruptedFinishRepairWithoutReplacingEarlierBookTotals) {
  Fixture fixture;
  auto& storage = fixture.storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  bn::reader::BookShelf shelf(storage, fixture.clock, fixture.stream);
  shelf.BeginOpen("a.epub");
  ReadingStats stats;
  stats.OpenBook("a.epub", {});
  shelf.ReadStats(stats);
  stats.BeginPage(0, 20);
  stats.EndPage(5'000'000);
  shelf.SaveStats(stats, true);
  stats.BeginPage(0, 20, true);
  stats.EndPage(4'000'000);
  storage.failWriteAfter = 1;
  shelf.SaveStats(stats, true);
  ASSERT_EQ(storage.writesFailed, 1);
  storage.PowerOff();
  storage.PowerOn();

  ReadingStats restored;
  restored.OpenBook("a.epub", {});
  storage.failWriteAfter = 0;
  shelf.ReadStats(restored);
  EXPECT_EQ(storage.writesFailed, 2);
  restored.BeginPage(0, 20, true);
  restored.EndPage(3'000'000);
  shelf.SaveStats(restored, true);
  EXPECT_EQ(restored.Read(0).lifetime.finished, 1U);
  EXPECT_EQ(restored.Read(0).book.timeUs, 8'000'000U);
  const int writes = storage.writes;
  shelf.SaveStats(restored, true);
  EXPECT_EQ(storage.writes, writes);
}

TEST(ReadingStats, RetriesTheSecondResetWriteWithoutRestoringTheOldGeneration) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  ReadingStats stats;
  stats.OpenBook("a.epub", {});
  stats.BeginPage(0, 10);
  stats.EndPage(4'000'000);
  ASSERT_TRUE(store.Save(stats, "a.epub", true, 0));
  storage.failWriteAfter = 1;
  EXPECT_FALSE(store.Reset(stats, "a.epub", ReadingStats::Scope::kAll, 0));
  EXPECT_EQ(stats.Read(0).lifetime.pages, 0U);
  storage.PowerOff();
  storage.PowerOn();
  ReadingStats restored;
  ASSERT_TRUE(store.Load(restored, "a.epub"));
  EXPECT_EQ(restored.Read(0).lifetime.pages, 0U);
  ASSERT_TRUE(store.Reset(restored, "a.epub", ReadingStats::Scope::kAll, 0));
}

TEST(ReadingStats, NeitherLifetimeSlotCanBringBackClearedHistory) {
  Fixture fixture;
  auto& storage = fixture.storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  bn::reader::BookShelf shelf(storage, fixture.clock, fixture.stream);
  shelf.BeginOpen("book.epub");
  ReadingStats stats;
  stats.StartCalendar(kNewYear, 0);
  stats.OpenBook("book.epub", {});
  shelf.ReadStats(stats);
  stats.ChooseGoal(30);
  stats.BeginPage(0, 20, true);
  stats.EndPage(4'000'000);
  shelf.SaveStats(stats, true);
  ASSERT_TRUE(shelf.ResetStats(stats, ReadingStats::Scope::kAll));
  const auto path = std::string(bn::reader::kStatsFolder) + "/lifetime";
  const auto saved = storage.Contents(path);
  ASSERT_EQ(saved.size(), 2 * bn::core::kSlotBytes);
  for (std::size_t slot = 0; slot < 2; ++slot) {
    auto damaged = saved;
    damaged[slot * bn::core::kSlotBytes + 48] ^= 1U;
    storage.Put(path, damaged);
    ReadingStats restored;
    restored.StartCalendar(kNewYear, 0);
    restored.OpenBook("book.epub", {});
    shelf.ReadStats(restored);
    EXPECT_EQ(restored.Read(0).book.pages, 0U);
    EXPECT_EQ(restored.Read(0).lifetime.finished, 0U);
    EXPECT_EQ(restored.DayAt(0, 0).timeUs, 0U);
    EXPECT_EQ(restored.DayAt(0, 0).goalMinutes, 30);
  }
}

TEST(ReadingStats, RetriesLifetimeAndBookReadsWithoutCountingTheSameFinishTwice) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  for (int attempt = 0; attempt < 2; ++attempt) {
    ReadingStats stats;
    stats.OpenBook("a.epub", {});
    storage.failReads = attempt != 0;
    EXPECT_EQ(store.Load(stats, "a.epub"), attempt == 0);
    stats.BeginPage(0, 10, true);
    stats.EndPage(4'000'000);
    if (attempt != 0) {
      EXPECT_FALSE(store.Save(stats, "a.epub", true, 0));
      storage.failReads = false;
    }
    ASSERT_TRUE(store.Load(stats, "a.epub"));
    ASSERT_TRUE(store.Save(stats, "a.epub", true, 0));
    const auto writes = storage.writes;
    ASSERT_TRUE(store.Save(stats, "a.epub", true, 0));
    EXPECT_EQ(storage.writes, writes);
  }
  ReadingStats restored;
  ASSERT_TRUE(store.Load(restored, "a.epub"));
  EXPECT_EQ(restored.Read(0).lifetime.finished, 1U);
  EXPECT_EQ(restored.Read(0).lifetime.pages, 2U);
}

TEST(ReadingStats, ProtectsUnreadTotalsAndRetriesWithoutAddingThemTwice) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  ReadingStats stats;
  stats.OpenBook("a.epub", {});
  stats.BeginPage(0, 40);
  stats.EndPage(4'000'000, true);
  ASSERT_TRUE(store.Save(stats, "a.epub", true, 0));
  const int writes = storage.writes;

  ReadingStats next;
  next.OpenBook("a.epub", {});
  storage.failReads = true;
  EXPECT_FALSE(store.Load(next, "a.epub"));
  next.BeginPage(0, 20);
  next.EndPage(3'000'000);
  EXPECT_FALSE(store.Save(next, "a.epub", true, 0));
  EXPECT_EQ(storage.writes, writes);
  storage.failReads = false;
  storage.failSyncs = true;
  EXPECT_FALSE(store.Save(next, "a.epub", true, 0));
  storage.failSyncs = false;
  EXPECT_TRUE(store.Save(next, "a.epub", true, 0));
  EXPECT_EQ(next.Read(0).session.timeUs, 3'000'000U);
  const int after = storage.writes;
  EXPECT_TRUE(store.Save(next, "a.epub", true, 0));
  EXPECT_EQ(storage.writes, after);
  ReadingStats restored;
  restored.OpenBook("a.epub", {});
  ASSERT_TRUE(store.Load(restored, "a.epub"));
  EXPECT_EQ(restored.Read(0).book.timeUs, 7'000'000U);
  EXPECT_EQ(restored.Read(0).book.characters, 60U);
  EXPECT_EQ(restored.Read(0).book.paceCharacters, 40U);
}

TEST(ReadingStats, InterruptedClearKeepsThePreviousGenerationAndRetryInvalidatesOldRecords) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  ReadingStats stats;
  stats.StartCalendar(kNewYear, 0);
  stats.ChooseGoal(20);
  stats.OpenBook("a.epub", {});
  for (int page = 0; page < 2; ++page) {
    stats.BeginPage(0, 10);
    stats.EndPage(5'000'000);
    ASSERT_TRUE(store.Save(stats, "a.epub", true, 0));
  }
  storage.unsynced = bn::test::FakeStorage::Unsynced::kInPlace;
  storage.changesUntilPowerOff = 1;
  storage.tornBytes = 100;
  storage.tornSpoilsSectors = true;
  EXPECT_FALSE(store.Reset(stats, "a.epub", ReadingStats::Scope::kAll, 0));
  ASSERT_FALSE(storage.powered);
  EXPECT_EQ(stats.Read(0).book.pages, 2U);
  storage.PowerOn();
  ReadingStats recovered;
  recovered.OpenBook("a.epub", {});
  ASSERT_TRUE(store.Load(recovered, "a.epub"));
  EXPECT_EQ(recovered.Read(0).lifetime.pages, 2U);
  EXPECT_EQ(recovered.Read(0).book.pages, 2U);
  // A device without a clock clears the history. A device with a clock must
  // then find the goal, but no reading from the previous generation.
  const int writes = storage.writes;
  ASSERT_TRUE(store.Reset(recovered, "a.epub", ReadingStats::Scope::kAll, 0));
  EXPECT_EQ(storage.writes, writes + 2);
  ReadingStats next;
  next.StartCalendar(kNewYear, 0);
  next.OpenBook("a.epub", {});
  ASSERT_TRUE(store.Load(next, "a.epub"));
  EXPECT_EQ(next.Read(0).book.pages, 0U);
  EXPECT_EQ(next.Read(0).lifetime.pages, 0U);
  EXPECT_EQ(next.DayAt(0, 0).goalMinutes, 20);
  EXPECT_EQ(next.LastWeek(0).longest, 0);
}

TEST(ReadingStats, RecoversTheLastWholeSlotAfterPowerFailsDuringAWrite) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  StatsStore store(storage);
  ReadingStats stats;
  stats.OpenBook("a.epub", {});
  for (int page = 0; page < 2; ++page) {
    stats.BeginPage(0, 10);
    stats.EndPage(10'000'000, true);
    ASSERT_TRUE(store.Save(stats, "a.epub", true, 0));
  }
  stats.BeginPage(0, 10);
  stats.EndPage(10'000'000, true);
  storage.unsynced = bn::test::FakeStorage::Unsynced::kInPlace;
  storage.changesUntilPowerOff = 4;  // Syncs the lifetime file, and then tears the book's slot.
  storage.tornBytes = 100;
  storage.tornSpoilsSectors = true;
  EXPECT_FALSE(store.Save(stats, "a.epub", true, 0));
  ASSERT_FALSE(storage.powered);
  storage.PowerOn();
  ReadingStats restored;
  restored.OpenBook("a.epub", {});
  ASSERT_TRUE(store.Load(restored, "a.epub"));
  EXPECT_EQ(restored.Read(0).book.pages, 2U);
  EXPECT_EQ(restored.Read(0).book.timeUs, 20'000'000U);
}

TEST(BookViewer, ReadingStatsIgnoreTours) {
  LocalClock clock;
  Fixture fixture;
  fixture.wallClock = &clock;
  fixture.Book("book", {Short(90)});
  fixture.tour = true;
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->TourDone());
  EXPECT_EQ(clock.reads, 0);
  EXPECT_FALSE(fixture.storage.Has(DailyPath()));
  fixture.Wait(10'000'000);
  EXPECT_EQ(fixture.viewer->Statistics().session.timeUs, 0U);
  EXPECT_FALSE(fixture.storage.Has(StatsPath("book")));
}

}  // namespace
