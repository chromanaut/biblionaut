#include "books/page_route.h"

#include <gtest/gtest.h>

#include <cstddef>

#include "books/page_finder.h"

namespace {
using bn::reader::PageRoute;
using Asked = PageRoute::Asked;
using Decision = PageRoute::Decision;
using Entry = bn::reader::PageFinder::Entry;
using Progress = PageRoute::Progress;

constexpr PageRoute::Page kPage{.chapter = 2, .first = {.block = 3}, .next = {.block = 5}, .note = false};

TEST(PageRoute, AFullRouteCanReverseToTheLastSkippedPage) {
  PageRoute route;
  for (std::size_t i = 0; i < PageRoute::kCapacity; ++i) {
    ASSERT_NE(route.Append(Asked::kEntry, kPage, i, true), nullptr);
  }
  EXPECT_TRUE(route.Full());
  EXPECT_EQ(route.Append(Asked::kNextPage, kPage, 0, false), nullptr);
  EXPECT_EQ(route.Pending(Asked::kNextPage, Progress::kDrawn, true), Decision::kWait);
  const auto* skipped = route.Back();
  ASSERT_NE(skipped, nullptr);
  EXPECT_EQ(skipped->goal.chapter, PageRoute::kCapacity - 2);
  EXPECT_EQ(skipped->goal.entry, Entry::kAbout);
  ASSERT_NE(route.Append(Asked::kNextPage, kPage, 0, false), nullptr);
  EXPECT_EQ(route.Pending(Asked::kPreviousPage, Progress::kFinding, true), Decision::kReverse);
  EXPECT_EQ(route.Pending(Asked::kPreviousPage, Progress::kDrawn, false), Decision::kWait);
}

TEST(PageRoute, WaitsForTheFirstPageAndOnlyReversesTheMatchingKindOfTurn) {
  PageRoute route;
  ASSERT_NE(route.Append(Asked::kNextChapter, kPage, 0, false), nullptr);
  EXPECT_EQ(route.Pending(Asked::kPreviousChapter, Progress::kDrawing, false), Decision::kWait);
  EXPECT_EQ(route.Pending(Asked::kPreviousChapter, Progress::kDrawn, false), Decision::kAdvance);
  EXPECT_EQ(route.Pending(Asked::kPreviousChapter, Progress::kFinding, true), Decision::kReverse);
  EXPECT_EQ(route.Pending(Asked::kPreviousPage, Progress::kFinding, true), Decision::kWait);
  EXPECT_EQ(route.Pending(Asked::kPreviousPage, Progress::kDrawing, true), Decision::kAdvance);
  EXPECT_EQ(route.Pending(Asked::kMenu, Progress::kDrawn, true), Decision::kWait);
  EXPECT_EQ(route.Pending(Asked::kLibrary, Progress::kDrawn, true), Decision::kWait);
  EXPECT_EQ(route.Back(), nullptr);
}

TEST(PageRoute, ReusesDisplayedRangesAcrossTurnsButForgetsThemWhenLayoutChanges) {
  PageRoute route;
  route.Remember(2, {.found = true, .filledDown = true, .first = {.block = 1}, .next = kPage.first}, false);
  route.Clear();
  const auto previous = route.Previous(kPage);
  EXPECT_TRUE(previous.asShown);
  EXPECT_EQ(previous.goal.entry, Entry::kDown);
  EXPECT_EQ(previous.goal.place.block, 1U);
  auto changing = kPage;
  changing.sameLayout = false;
  const auto up = route.Previous(changing);
  EXPECT_FALSE(up.asShown);
  EXPECT_EQ(up.goal.entry, Entry::kUp);
  EXPECT_EQ(up.goal.place, kPage.first);
  EXPECT_TRUE(route.Previous(kPage).asShown);
  route.ForgetHistory();
  EXPECT_EQ(route.Previous(kPage).goal.entry, Entry::kUp);
  EXPECT_EQ(PageRoute::ReturnTo(kPage, true).entry, Entry::kAbout);
  EXPECT_EQ(PageRoute::ReturnTo(kPage, false).entry, Entry::kDown);
}

TEST(PageRoute, KnowsWhetherThePressForThePendingPageWentForward) {
  PageRoute route;
  EXPECT_EQ(route.LastAsked(), Asked::kNothing);
  for (const Asked asked : {Asked::kPreviousPage, Asked::kNextPage, Asked::kEntry, Asked::kNextChapter}) {
    ASSERT_NE(route.Append(asked, kPage, 0, false), nullptr);
    EXPECT_EQ(route.LastAsked(), asked);
  }
  route.Clear();
  EXPECT_EQ(route.LastAsked(), Asked::kNothing);
  EXPECT_TRUE(PageRoute::Forward(Asked::kNextPage));
  EXPECT_TRUE(PageRoute::Forward(Asked::kNextChapter));
  for (const Asked asked : {Asked::kNothing, Asked::kPreviousPage, Asked::kPreviousChapter, Asked::kEntry, Asked::kMenu,
                            Asked::kReturn, Asked::kAgain}) {
    EXPECT_FALSE(PageRoute::Forward(asked));
  }
}

TEST(PageRoute, DownFromANoteStartsTheNextChapter) {
  PageRoute route;
  auto page = kPage;
  page.note = true;
  const auto* next = route.Append(Asked::kNextPage, page, 0, false);
  ASSERT_NE(next, nullptr);
  EXPECT_EQ(next->goal.chapter, 3U);
  EXPECT_EQ(next->goal.entry, Entry::kStart);
}

}  // namespace
