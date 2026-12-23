#include "reader/page_count.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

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

// Where the next page to lay out begins, while the chapter's first is shown.
std::optional<ChapterPlace> NextFirst(const PageCount& count) {
  const std::optional<PageCount::Page> next = count.Next({});
  return next ? std::optional<ChapterPlace>(next->first) : std::nullopt;
}

// Three pages: from the start, from 10 characters into block 12, and from
// block 25.
void CountThree(PageCount& count) {
  count.Begin(4);
  count.Add({}, PageOf({}, {.block = 12, .into = 10}), kEnd);
  count.Add({}, PageOf({.block = 12, .into = 10}, {.block = 25, .into = 0}), kEnd);
  count.Add({}, PageOf({.block = 25, .into = 0}, kEnd), kEnd);
}

TEST(PageCount, CountsPagesUntilOneEndsAtTheChaptersEnd) {
  PageCount count;
  count.Begin(4);
  EXPECT_EQ(count.Chapter(), std::optional<std::size_t>{4});
  count.Add({}, PageOf({}, {.block = 12, .into = 10}), kEnd);
  EXPECT_FALSE(count.Done());
  EXPECT_EQ(NextFirst(count), (ChapterPlace{.block = 12, .into = 10}));
  count.Add({}, PageOf({.block = 12, .into = 10}, {.block = 25, .into = 0}), kEnd);
  count.Add({}, PageOf({.block = 25, .into = 0}, kEnd), kEnd);
  EXPECT_TRUE(count.Done());
  EXPECT_EQ(count.Pages(), 3U);
}

TEST(PageCount, CountsOnlyStartsStrictlyBeforeAHeading) {
  PageCount count;
  EXPECT_FALSE(count.StartsBefore({}));
  CountThree(count);
  EXPECT_EQ(count.StartsBefore({}), 0U);
  EXPECT_EQ(count.StartsBefore({.block = 12, .into = 9}), 1U);
  EXPECT_EQ(count.StartsBefore({.block = 12, .into = 10}), 1U);
  EXPECT_EQ(count.StartsBefore({.block = 12, .into = 11}), 2U);
  EXPECT_EQ(count.StartsBefore(kEnd), 3U);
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
  count.Add({}, PageOf({}, {.block = 12, .into = 10}), kEnd);
  EXPECT_FALSE(count.NumberOf(4, {}).has_value());
  count.Add({}, PageOf({.block = 12, .into = 10}, kEnd), kEnd);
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
  EXPECT_FALSE(count.Done());
  EXPECT_EQ(count.Pages(), 0U);
  EXPECT_EQ(NextFirst(count), ChapterPlace{});
  count.Add({}, PageOf({}, kEnd), kEnd);
  EXPECT_EQ(Shown(count, 5, {.block = 25, .into = 0}), "1/1");
}

TEST(PageCount, FailsOnAPageThatDoesNotMoveOn) {
  PageCount count;
  count.Begin(0);
  count.Add({}, PageOf({}, {.block = 3, .into = 0}), kEnd);
  count.Add({}, PageOf({.block = 3, .into = 0}, {.block = 3, .into = 0}), kEnd);
  EXPECT_FALSE(count.Next({}).has_value());
  EXPECT_FALSE(count.Done());
  EXPECT_FALSE(count.NumberOf(0, {}).has_value());

  count.Begin(0);
  count.Add({}, ChapterPage{}, kEnd);
  EXPECT_FALSE(count.Next({}).has_value());
  EXPECT_FALSE(count.Done());
}

TEST(PageCount, ResumingALookupCannotReviveAnIncompleteCount) {
  PageCount count;
  count.Begin(0);
  count.Add({}, PageOf({}, {.block = 3}), kEnd);
  count.LayoutFailed();
  count.Resume();
  EXPECT_FALSE(count.Paused());
  EXPECT_FALSE(count.Done());
  EXPECT_FALSE(count.Next({}));
  EXPECT_FALSE(count.NumberOf(0, {}));
}

TEST(PageCount, RejectsOutOfOrderStartsAndPagesPastTheEnd) {
  for (const ChapterPage& page :
       {PageOf({.block = 2}, kEnd), PageOf({.block = 3}, {.block = 2}), PageOf({.block = 3}, {.block = 31})}) {
    PageCount count;
    count.Begin(0);
    count.Add({}, PageOf({}, {.block = 3}), kEnd);
    count.Add({}, page, kEnd);
    EXPECT_FALSE(count.Next({}));
    EXPECT_FALSE(count.Done());
  }
  PageCount count;
  CountThree(count);
  EXPECT_FALSE(count.NumberOf(4, kEnd));
  EXPECT_FALSE(count.NumberOf(4, {.block = 31}));
}

// A chapter whose pages begin where `starts` says, the first at its start, and
// what the book viewer does to count it: it lays out the page that the count
// asks for, and passes it on.
class Counted {
 public:
  explicit Counted(std::vector<ChapterPlace> starts) : starts_(std::move(starts)) {
    const ChapterPlace last = starts_.back();
    end_ = {.block = last.block + 3, .into = 0};
    count.Begin(0);
  }

  // Lays out the next page while the page that begins at `shown` is shown.
  // Returns false where the count asks for none.
  bool Step(ChapterPlace shown) {
    const std::optional<PageCount::Page> next = count.Next(shown);
    if (!next) {
      return false;
    }
    const auto found = std::ranges::find(starts_, next->first);
    if (found == starts_.end()) {
      ADD_FAILURE() << "no page begins at " << next->first.block << "+" << next->first.into;
      return false;
    }
    const auto index = static_cast<std::size_t>(found - starts_.begin());
    EXPECT_EQ(next->number, index + 1);
    count.Add(shown, PageOf(starts_[index], index + 1 < starts_.size() ? starts_[index + 1] : end_), end_);
    ++laidOut;
    return true;
  }
  // Counts the whole chapter.
  void CountChapter() {
    while (!count.Done() && Step({})) {
    }
  }
  // Lays out what the page that begins at `shown` still needs, and returns how
  // many pages that took.
  std::size_t Settle(ChapterPlace shown) {
    const std::size_t before = laidOut;
    while (Step(shown)) {
    }
    return laidOut - before;
  }
  // The number of the page that begins at `first`: how many pages begin at or
  // before it.
  std::size_t NumberOf(ChapterPlace first) const {
    const auto before = [](ChapterPlace a, ChapterPlace b) {
      return a.block != b.block ? a.block < b.block : a.into < b.into;
    };
    return static_cast<std::size_t>(std::ranges::upper_bound(starts_, first, before) - starts_.begin());
  }
  const std::vector<ChapterPlace>& Starts() const { return starts_; }
  ChapterPlace End() const { return end_; }

  PageCount count;
  std::size_t laidOut = 0;

 private:
  std::vector<ChapterPlace> starts_;
  ChapterPlace end_;
};

// A chapter of `pages` pages, each of which begins a block. About 4 KB of it is
// the count, more than a test's stack should hold.
std::unique_ptr<Counted> OnePageABlock(std::size_t pages) {
  std::vector<ChapterPlace> starts;
  starts.reserve(pages);
  for (std::uint32_t page = 0; page < pages; ++page) {
    starts.push_back({.block = page, .into = 0});
  }
  return std::make_unique<Counted>(std::move(starts));
}

TEST(PageCount, KeepsEveryPageOfAChapterThatHasRoom) {
  const auto chapter = OnePageABlock(PageCount::kMostKept);
  chapter->CountChapter();
  ASSERT_TRUE(chapter->count.Done());
  EXPECT_FALSE(chapter->count.Next({.block = 500, .into = 0}).has_value());
  for (std::uint32_t page = 0; page < PageCount::kMostKept; ++page) {
    ASSERT_EQ(Shown(chapter->count, 0, {.block = page, .into = 1}), std::to_string(page + 1) + "/1024");
  }
}

TEST(PageCount, UsesThePageAlreadyLaidOutOnlyAtAnExactBoundary) {
  const auto chapter = OnePageABlock(PageCount::kMostPages);
  chapter->CountChapter();
  ChapterPage page = PageOf({}, {.block = 1});
  page.filledDown = false;
  chapter->count.Remember(page);
  EXPECT_EQ(Shown(chapter->count, 0, page.next), "");
  page.filledDown = true;
  page.first.into = 1;
  chapter->count.Remember(page);
  EXPECT_EQ(Shown(chapter->count, 0, page.next), "");
  page.first.into = 0;
  chapter->count.Remember(page);
  EXPECT_EQ(Shown(chapter->count, 0, page.next), "2/15360");
  EXPECT_EQ(Shown(chapter->count, 0, {.into = 7}), "1/15360");
  EXPECT_EQ(Shown(chapter->count, 0, {.block = 1, .into = 7}), "");
}

TEST(PageCount, NeedsNoSecondLayoutWalkingForwardAtAnySpacing) {
  for (const std::size_t pages : {1024U, 1025U, 1921U, 3841U, 15360U}) {
    const auto chapter = OnePageABlock(pages);
    chapter->CountChapter();
    ASSERT_TRUE(chapter->count.Done());
    for (std::uint32_t page = 1; page < pages; ++page) {
      const ChapterPlace next{.block = page};
      chapter->count.Remember(PageOf({.block = page - 1}, next));
      ASSERT_FALSE(chapter->count.Next(next)) << page;
      const auto number = chapter->count.NumberOf(0, next);
      if (!number) {
        FAIL() << "page " << page + 1 << " of " << pages << " has no number";
      }
      ASSERT_EQ(number->page, page + 1);
    }
  }
}

TEST(PageCount, NumbersTheTargetAndPagesBeforeItWhateverTheChaptersLength) {
  // Chapters of each distance between the pages kept, up to the longest, with
  // pages that begin partway down a block or some blocks on, read by turning
  // pages both ways and by jumping.
  // NOLINTNEXTLINE(bugprone-random-generator-seed): the same chapters every run, so that a failure can be found again.
  std::mt19937 random(20261217);
  const auto draw = [&random](std::size_t below) { return static_cast<std::size_t>(random()) % below; };
  for (const std::size_t pages :
       {std::size_t{1}, std::size_t{1024}, std::size_t{1025}, std::size_t{1920}, std::size_t{1921}, std::size_t{3841},
        std::size_t{7680}, std::size_t{7681}, std::size_t{11111}, PageCount::kMostPages}) {
    SCOPED_TRACE(pages);
    std::vector<ChapterPlace> starts{{}};
    while (starts.size() < pages) {
      ChapterPlace next = starts.back();
      const std::size_t blocks = draw(4);
      const std::size_t into = draw(400);
      next = {.block = next.block + static_cast<std::uint32_t>(blocks),
              .into = static_cast<std::uint32_t>(blocks == 0 ? next.into + 2 + (into % 8) : into)};
      starts.push_back(next);
    }
    const auto chapter = std::make_unique<Counted>(std::move(starts));
    chapter->CountChapter();
    ASSERT_TRUE(chapter->count.Done());
    EXPECT_EQ(chapter->count.Pages(), pages);
    EXPECT_EQ(chapter->laidOut, pages);

    std::size_t at = draw(pages);
    for (int turn = 0; turn < 400; ++turn) {
      const std::size_t how = draw(10);
      const bool jumped = how == 0;
      if (jumped) {
        at = draw(pages);
      } else if (how < 7) {
        at = std::min(at + 1, pages - 1);
      } else {
        at = at == 0 ? 0 : at - 1;
      }
      // Where the page shown begins: where a counted page does, or a little on.
      ChapterPlace shown = chapter->Starts()[at];
      shown.into += static_cast<std::uint32_t>(draw(2));
      const std::size_t laidOut = chapter->Settle(shown);
      EXPECT_LE(laidOut, (jumped || turn == 0 ? 2 : 1) * (PageCount::kMostApart - 1));
      // Only the prefix through the target and the preceding stretch are needed.
      for (std::size_t page = at < 2 ? 0 : at - 2; page <= at; ++page) {
        for (std::uint32_t on = 0; on <= (page == at ? shown.into - chapter->Starts()[at].into : 1U); ++on) {
          ChapterPlace first = chapter->Starts()[page];
          first.into += on;
          const std::optional<PageCount::Number> number = chapter->count.NumberOf(0, first);
          if (!number) {
            FAIL() << "page " << page + 1 << " has no number while page " << at + 1 << " is shown";
          }
          ASSERT_EQ(number->page, chapter->NumberOf(first));
          ASSERT_EQ(number->pages, pages);
        }
      }
    }
  }
}

TEST(PageCount, KeepsThePagesOfAStretchWhereTheReaderTurnsBackBeforeItHasThemAll) {
  // Every sixteenth page is kept, and the page shown changes after five of its
  // stretch's fifteen are laid out again.
  const auto chapter = OnePageABlock(PageCount::kMostPages);
  chapter->CountChapter();
  const ChapterPlace shown{.block = 1607, .into = 0};
  for (int page = 0; page < 5; ++page) {
    ASSERT_TRUE(chapter->Step(shown));
  }
  EXPECT_EQ(Shown(chapter->count, 0, shown), "");
  // The stretch after the next: the count has nothing that it needs yet.
  EXPECT_EQ(chapter->Settle({.block = 1640, .into = 0}), 23U);
  EXPECT_EQ(chapter->Settle(shown), 17U);
  EXPECT_EQ(Shown(chapter->count, 0, shown), "1608/15360");
}

TEST(PageCount, KeepsTheTotalAndPartialStretchWhenALookupFails) {
  const auto chapter = OnePageABlock(2000);
  chapter->CountChapter();
  PageCount& count = chapter->count;
  const ChapterPlace target{.block = 10};
  // Every fourth page is kept. Recover the start at 9, then fail at 10.
  ASSERT_TRUE(chapter->Step(target));
  count.LayoutFailed();
  EXPECT_TRUE(count.Done());
  EXPECT_TRUE(count.Paused());
  EXPECT_EQ(count.Pages(), 2000U);
  EXPECT_EQ(Shown(count, 0, {.block = 8}), "9/2000");
  EXPECT_EQ(Shown(count, 0, {.block = 9}), "10/2000");
  EXPECT_EQ(Shown(count, 0, target), "");
  EXPECT_EQ(Shown(count, 0, {.block = 12}), "13/2000");
  EXPECT_FALSE(count.Next(target));
  count.Resume();
  ASSERT_TRUE(chapter->Step(target));
  EXPECT_EQ(Shown(count, 0, target), "11/2000");
  EXPECT_EQ(chapter->laidOut, 2002U);
}

TEST(PageCount, CanChangeTargetOrChapterAfterAPausedLookup) {
  const auto chapter = OnePageABlock(2000);
  chapter->CountChapter();
  PageCount& count = chapter->count;
  const ChapterPlace target{.block = 7};
  count.Add(target, ChapterPage{}, chapter->End());
  EXPECT_TRUE(count.Paused());
  count.Resume();
  EXPECT_EQ(chapter->Settle({.block = 101}), 4U);
  EXPECT_EQ(Shown(count, 0, {.block = 101}), "102/2000");
  count.LayoutFailed();
  count.Begin(1);
  count.Resume();
  EXPECT_FALSE(count.Done());
  EXPECT_FALSE(count.Paused());
  EXPECT_FALSE(count.NumberOf(0, {}));
  EXPECT_EQ(NextFirst(count), ChapterPlace{});
}

TEST(PageCount, FailsWhereAPageLaidOutAgainRunsPastItsStretch) {
  const auto chapter = OnePageABlock(PageCount::kMostKept + 1);
  chapter->CountChapter();
  const ChapterPlace shown{.block = 5, .into = 0};
  ASSERT_TRUE(chapter->count.Next(shown).has_value());
  EXPECT_TRUE(chapter->count.NumberOf(0, {.block = 4}).has_value());
  // The next page that the count keeps begins at block 6.
  chapter->count.Add(shown, PageOf({.block = 4}, {.block = 6, .into = 0}), chapter->End());
  chapter->count.Resume();
  EXPECT_FALSE(chapter->count.Done());
  EXPECT_FALSE(chapter->count.Next(shown).has_value());
  EXPECT_FALSE(chapter->count.NumberOf(0, shown).has_value());
}

TEST(PageCount, GivesUpOnAChapterOfMorePagesThanItCounts) {
  const auto chapter = OnePageABlock(PageCount::kMostPages + 1);
  for (std::size_t page = 0; page < PageCount::kMostPages; ++page) {
    ASSERT_TRUE(chapter->Step({}));
  }
  EXPECT_FALSE(chapter->Step({}));
  EXPECT_TRUE(chapter->count.TooLong());
  EXPECT_FALSE(chapter->count.Done());
  EXPECT_FALSE(chapter->count.Next({}).has_value());
  EXPECT_FALSE(chapter->count.NumberOf(0, {}).has_value());
}

TEST(PageCount, KeepsNothingOfALongChapterForTheNext) {
  // The second chapter's pages begin elsewhere than the first's, so a place
  // left over from the first would give a page of the second a wrong number.
  const auto chapter = OnePageABlock(2000);
  chapter->CountChapter();
  static_cast<void>(chapter->Settle({.block = 6, .into = 0}));
  std::vector<ChapterPlace> starts;
  starts.reserve(2000);
  for (std::uint32_t page = 0; page < 2000; ++page) {
    starts.push_back({.block = page * 3, .into = 0});
  }
  const auto next = std::make_unique<Counted>(std::move(starts));
  next->count = chapter->count;
  next->count.Begin(0);
  next->CountChapter();
  const ChapterPlace shown{.block = 18, .into = 0};
  EXPECT_EQ(next->Settle(shown), 5U);
  EXPECT_EQ(Shown(next->count, 0, shown), "7/2000");
}

TEST(PageCount, GivesUpOnAPageThatBeginsTooFarIntoTheChapterToKeep) {
  PageCount count;
  const ChapterPlace far{.block = std::uint32_t{1} << 18U, .into = 0};
  const ChapterPlace end{.block = far.block + 1, .into = 0};
  count.Begin(0);
  count.Add({}, PageOf({}, far), end);
  count.Add({}, PageOf(far, end), end);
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
