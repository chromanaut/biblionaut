#include "reader/reading_stats.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string_view>

#include "epub/bundle.h"
#include "epub/import_reason.h"
#include "reader/book_viewer.h"
#include "viewer_fixture.h"

namespace {

using bn::core::Button;
using bn::reader::BookViewer;
using bn::reader::ReadingStats;
using bn::test::viewer::CutShort;
using bn::test::viewer::Fixture;
using bn::test::viewer::Short;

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
  stats.Pause(90);  // A queued press from before the refresh finished.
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
  fixture.clock.now += 60'000'000;  // Waiting for the turn is not reading.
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
  ASSERT_TRUE(fixture.Choose({"Books", "b"}));
  EXPECT_EQ(fixture.viewer->Statistics().book.timeUs, 0U);
  fixture.Wait(5'000'000);
  ASSERT_TRUE(fixture.Choose({"Books"}, true));
  const auto before = fixture.viewer->Statistics().session.timeUs;
  fixture.Wait(60'000'000);
  EXPECT_EQ(fixture.viewer->Statistics().session.timeUs, before);
  fixture.Go(Button::kBack);
  ASSERT_TRUE(fixture.Choose({"Books", "a"}));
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

TEST(BookViewer, ReadingStatsIgnoreTours) {
  Fixture fixture;
  fixture.Book("book", {Short(90)});
  fixture.tour = true;
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->TourDone());
  fixture.Wait(10'000'000);
  EXPECT_EQ(fixture.viewer->Statistics().session.timeUs, 0U);
}

}  // namespace
