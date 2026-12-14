#include "reader/page_count.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace bn::reader {
namespace {

using layout::ChapterPage;
using layout::ChapterPlace;

ChapterPage PageOf(ChapterPlace first, ChapterPlace next) {
  return ChapterPage{.found = true, .first = first, .next = next, .height = 700, .lines = 20};
}

constexpr ChapterPlace kEnd{.block = 30, .into = 0};

// The number of the page of `chapter` that begins at `first`, as the line
// below the page shows it: empty where there is none.
std::string Shown(const PageCount& count, std::size_t chapter, ChapterPlace first) {
  std::array<char, 24> out{};
  return std::string(PageCount::Write(count.NumberOf(chapter, first), out));
}

// Three pages: from the start, from 10 characters into block 12, and from
// block 25.
void CountThree(PageCount& count) {
  count.Begin(4);
  count.Add(PageOf({}, {.block = 12, .into = 10}), kEnd);
  count.Add(PageOf({.block = 12, .into = 10}, {.block = 25, .into = 0}), kEnd);
  count.Add(PageOf({.block = 25, .into = 0}, kEnd), kEnd);
}

TEST(PageCount, CountsPagesUntilOneEndsAtTheChaptersEnd) {
  PageCount count;
  count.Begin(4);
  EXPECT_EQ(count.Chapter(), std::optional<std::size_t>{4});
  count.Add(PageOf({}, {.block = 12, .into = 10}), kEnd);
  EXPECT_FALSE(count.Over());
  EXPECT_EQ(count.Next(), (ChapterPlace{.block = 12, .into = 10}));
  count.Add(PageOf({.block = 12, .into = 10}, {.block = 25, .into = 0}), kEnd);
  count.Add(PageOf({.block = 25, .into = 0}, kEnd), kEnd);
  EXPECT_TRUE(count.Done());
  EXPECT_EQ(count.Pages(), 3U);
}

TEST(PageCount, NumbersAPageThatBeginsWhereACountedPageBegins) {
  PageCount count;
  CountThree(count);
  EXPECT_EQ(Shown(count, 4, {.block = 12, .into = 10}), "2/3");
  EXPECT_EQ(Shown(count, 4, {}), "1/3");
  EXPECT_EQ(Shown(count, 4, {.block = 25, .into = 0}), "3/3");
}

TEST(PageCount, NumbersAnotherPageAsTheCountedPageThatHoldsItsFirstLine) {
  PageCount count;
  CountThree(count);
  // Before the second page's first line, in its block.
  EXPECT_EQ(Shown(count, 4, {.block = 12, .into = 9}), "1/3");
  EXPECT_EQ(Shown(count, 4, {.block = 12, .into = 11}), "2/3");
  EXPECT_EQ(Shown(count, 4, {.block = 24, .into = 8000}), "2/3");
  EXPECT_EQ(Shown(count, 4, {.block = 29, .into = 0}), "3/3");
}

TEST(PageCount, HasNoNumberBeforeTheCountIsDoneOrForAnotherChapter) {
  PageCount count;
  EXPECT_FALSE(count.Chapter().has_value());
  EXPECT_FALSE(count.NumberOf(0, {}).has_value());
  count.Begin(4);
  count.Add(PageOf({}, {.block = 12, .into = 10}), kEnd);
  EXPECT_FALSE(count.NumberOf(4, {}).has_value());
  count.Add(PageOf({.block = 12, .into = 10}, kEnd), kEnd);
  EXPECT_TRUE(count.NumberOf(4, {}).has_value());
  EXPECT_FALSE(count.NumberOf(5, {}).has_value());
  count.Reset();
  EXPECT_FALSE(count.Chapter().has_value());
  EXPECT_FALSE(count.NumberOf(4, {}).has_value());
}

TEST(PageCount, BeginsAgainForAnotherChapter) {
  PageCount count;
  CountThree(count);
  count.Begin(5);
  EXPECT_FALSE(count.Over());
  EXPECT_EQ(count.Pages(), 0U);
  EXPECT_EQ(count.Next(), ChapterPlace{});
  count.Add(PageOf({}, kEnd), kEnd);
  EXPECT_EQ(Shown(count, 5, {.block = 25, .into = 0}), "1/1");
}

TEST(PageCount, FailsOnAPageThatDoesNotMoveOn) {
  PageCount count;
  count.Begin(0);
  count.Add(PageOf({}, {.block = 3, .into = 0}), kEnd);
  count.Add(PageOf({.block = 3, .into = 0}, {.block = 3, .into = 0}), kEnd);
  EXPECT_TRUE(count.Over());
  EXPECT_FALSE(count.Done());
  EXPECT_FALSE(count.NumberOf(0, {}).has_value());

  count.Begin(0);
  count.Add(ChapterPage{}, kEnd);
  EXPECT_TRUE(count.Over());
  EXPECT_FALSE(count.Done());
}

TEST(PageCount, GivesUpOnAChapterOfMorePagesThanItKeeps) {
  // About 4 KB, more than a test's stack should hold.
  const auto count = std::make_unique<PageCount>();
  const ChapterPlace end{.block = PageCount::kMostPages + 1, .into = 0};
  count->Begin(0);
  for (std::uint32_t page = 0; page < PageCount::kMostPages; ++page) {
    count->Add(PageOf({.block = page, .into = 0}, {.block = page + 1, .into = 0}), end);
  }
  EXPECT_FALSE(count->Over());
  count->Add(PageOf({.block = PageCount::kMostPages, .into = 0}, end), end);
  EXPECT_TRUE(count->TooLong());
  EXPECT_FALSE(count->Done());
  EXPECT_FALSE(count->NumberOf(0, {}).has_value());
}

TEST(PageCount, GivesUpOnAPageThatBeginsTooFarIntoTheChapterToKeep) {
  PageCount count;
  const ChapterPlace far{.block = std::uint32_t{1} << 18U, .into = 0};
  const ChapterPlace end{.block = far.block + 1, .into = 0};
  count.Begin(0);
  count.Add(PageOf({}, far), end);
  count.Add(PageOf(far, end), end);
  EXPECT_TRUE(count.TooLong());
}

TEST(PageCount, WritesTheNumberAndTheCount) {
  std::array<char, 24> out{};
  EXPECT_EQ(PageCount::Write(PageCount::Number{.page = 12, .pages = 34}, out), "12/34");
  EXPECT_EQ(PageCount::Write(std::nullopt, out), "");
  std::array<char, 5> small{};
  EXPECT_EQ(PageCount::Write(PageCount::Number{.page = 12, .pages = 34}, small), "");
}

}  // namespace
}  // namespace bn::reader
