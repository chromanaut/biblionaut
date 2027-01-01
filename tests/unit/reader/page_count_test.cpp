#include "books/page_count.h"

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

// Returns a page that holds only the character at `first`, and so is within one
// counted page.
ChapterPage OneCharacterAt(ChapterPlace first) { return PageOf(first, {.block = first.block, .into = first.into + 1}); }

// Returns the number of `page` as the footer shows it, or an empty text if the
// page has no number.
std::string PageShown(const PageCount& count, std::size_t chapter, const ChapterPage& page) {
  std::array<char, 24> out{};
  return std::string(PageCount::Write(count.NumberOf(chapter, page), out));
}
std::string Shown(const PageCount& count, std::size_t chapter, ChapterPlace first) {
  return PageShown(count, chapter, OneCharacterAt(first));
}

// Returns where the next page to lay out begins while the reader is on the
// chapter's first page.
std::optional<ChapterPlace> NextFirst(const PageCount& count) {
  const std::optional<PageCount::Page> next = count.Next({});
  return next ? std::optional<ChapterPlace>(next->first) : std::nullopt;
}

// Counts three pages, which begin at the chapter's start, 10 characters into
// block 12, and at block 25.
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

TEST(PageCount, NumbersAnotherPageAsTheCountedPageThatHoldsItsLastLine) {
  PageCount count;
  CountThree(count);
  // Pages that end before, at, and after the start of the second counted page.
  EXPECT_EQ(PageShown(count, 4, PageOf({.block = 5}, {.block = 12, .into = 9})), "1/3");
  EXPECT_EQ(PageShown(count, 4, PageOf({.block = 5}, {.block = 12, .into = 10})), "1/3");
  EXPECT_EQ(PageShown(count, 4, PageOf({.block = 5}, {.block = 12, .into = 11})), "2/3");
  EXPECT_EQ(PageShown(count, 4, PageOf({.block = 12, .into = 9}, {.block = 25})), "2/3");
  EXPECT_EQ(PageShown(count, 4, PageOf({.block = 12, .into = 11}, {.block = 25, .into = 1})), "3/3");
}

TEST(PageCount, NumbersThePageThatEndsTheChapterAsItsLastWhereverItBegins) {
  PageCount count;
  CountThree(count);
  for (const ChapterPlace first : {ChapterPlace{.block = 12, .into = 11}, ChapterPlace{.block = 24, .into = 8000},
                                   ChapterPlace{.block = 25}, ChapterPlace{.block = 29}}) {
    EXPECT_EQ(PageShown(count, 4, PageOf(first, kEnd)), "3/3") << first.block << "+" << first.into;
  }
  // A page cannot end after the chapter does.
  EXPECT_EQ(PageShown(count, 4, PageOf({.block = 25}, {.block = 30, .into = 1})), "");
}

TEST(PageCount, SaysWhereThePagesAroundALineBegin) {
  PageCount count;
  EXPECT_FALSE(count.StartAt({}));
  count.Begin(4);
  EXPECT_FALSE(count.StartAt({}));
  EXPECT_FALSE(count.StartBefore({.block = 5}));
  // An unfinished count knows the pages counted so far.
  count.Add({}, PageOf({}, {.block = 12, .into = 10}), kEnd);
  EXPECT_EQ(count.StartAt({.block = 12, .into = 9}), ChapterPlace{});
  EXPECT_FALSE(count.StartAt({.block = 12, .into = 10}));
  EXPECT_EQ(count.StartBefore({.block = 12, .into = 10}), ChapterPlace{});
  EXPECT_FALSE(count.StartBefore({.block = 12, .into = 11}));
  EXPECT_FALSE(count.StartBefore(kEnd));
  CountThree(count);
  EXPECT_EQ(count.StartAt({}), ChapterPlace{});
  EXPECT_EQ(count.StartAt({.block = 12, .into = 10}), (ChapterPlace{.block = 12, .into = 10}));
  EXPECT_EQ(count.StartAt({.block = 29}), ChapterPlace{.block = 25});
  EXPECT_FALSE(count.StartAt(kEnd));
  EXPECT_FALSE(count.StartBefore({}));
  EXPECT_EQ(count.StartBefore({.block = 25}), (ChapterPlace{.block = 12, .into = 10}));
  EXPECT_EQ(count.StartBefore({.block = 25, .into = 1}), ChapterPlace{.block = 25});
  EXPECT_EQ(count.StartBefore(kEnd), ChapterPlace{.block = 25});
  // A count that failed returns no starts.
  count.Begin(4);
  count.Add({}, PageOf({}, {.block = 3}), kEnd);
  count.LayoutFailed();
  EXPECT_FALSE(count.StartAt({}));
}

TEST(PageCount, HasNoNumberBeforeTheCountIsDoneOrForAnotherChapter) {
  PageCount count;
  EXPECT_FALSE(count.Chapter().has_value());
  EXPECT_FALSE(count.NumberOf(0, OneCharacterAt({})).has_value());
  count.Begin(4);
  count.Add({}, PageOf({}, {.block = 12, .into = 10}), kEnd);
  EXPECT_FALSE(count.NumberOf(4, OneCharacterAt({})).has_value());
  count.Add({}, PageOf({.block = 12, .into = 10}, kEnd), kEnd);
  EXPECT_TRUE(count.NumberOf(4, OneCharacterAt({})).has_value());
  EXPECT_FALSE(count.NumberOf(5, OneCharacterAt({})).has_value());
  count.Reset();
  EXPECT_FALSE(count.Chapter().has_value());
  EXPECT_FALSE(count.NumberOf(4, OneCharacterAt({})).has_value());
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
  EXPECT_FALSE(count.NumberOf(0, OneCharacterAt({})).has_value());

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
  EXPECT_FALSE(count.NumberOf(0, OneCharacterAt({})));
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
  EXPECT_FALSE(count.NumberOf(4, OneCharacterAt(kEnd)));
  EXPECT_FALSE(count.NumberOf(4, OneCharacterAt({.block = 31})));
}

// A chapter whose pages begin at `starts`, and its count. Lays out the pages
// that the count requests, as the book viewer does.
class Counted {
 public:
  explicit Counted(std::vector<ChapterPlace> starts) : starts_(std::move(starts)) {
    const ChapterPlace last = starts_.back();
    end_ = {.block = last.block + 3, .into = 0};
    count.Begin(0);
  }

  // Lays out one page for the count while the page at `shown` is shown. Returns
  // false if the count requests none.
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
  void CountChapter() {
    while (!count.Done() && Step({})) {
    }
  }
  // Lays out every page that the count requests for the page at `shown`, and
  // returns how many.
  std::size_t Settle(ChapterPlace shown) {
    const std::size_t before = laidOut;
    while (Step(shown)) {
    }
    return laidOut - before;
  }
  // Returns the number of the page at `first`, which is how many pages begin at
  // or before it.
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

// Returns a chapter of `pages` pages, each of which begins a block. It is on
// the heap because the count is large for a stack.
std::unique_ptr<Counted> OnePageABlock(std::size_t pages) {
  std::vector<ChapterPlace> starts;
  starts.reserve(pages);
  for (std::uint32_t page = 0; page < pages; ++page) {
    starts.push_back({.block = page, .into = 0});
  }
  return std::make_unique<Counted>(std::move(starts));
}

TEST(PageCount, SaysWhereThePagesOfALongChapterBeginOnceItKnows) {
  // The count keeps every fourth start, and learns the others when the test
  // lays out the pages again.
  const auto chapter = OnePageABlock(2000);
  chapter->CountChapter();
  const PageCount& count = chapter->count;
  EXPECT_EQ(count.StartAt({.block = 100}), ChapterPlace{.block = 100});
  EXPECT_FALSE(count.StartAt({.block = 100, .into = 1}));
  EXPECT_FALSE(count.StartAt({.block = 102}));
  EXPECT_FALSE(count.StartBefore({.block = 102}));
  EXPECT_EQ(count.StartBefore({.block = 100, .into = 1}), ChapterPlace{.block = 100});
  static_cast<void>(chapter->Settle({.block = 102}));
  EXPECT_EQ(count.StartAt({.block = 101, .into = 5}), ChapterPlace{.block = 101});
  EXPECT_EQ(count.StartAt({.block = 102}), ChapterPlace{.block = 102});
  EXPECT_FALSE(count.StartAt({.block = 102, .into = 1}));
  // A page that ends after the known starts has a number only if it begins at a
  // known start.
  EXPECT_EQ(PageShown(count, 0, PageOf({.block = 101}, {.block = 102, .into = 1})), "102/2000");
  EXPECT_EQ(PageShown(count, 0, PageOf({.block = 100, .into = 5}, {.block = 102, .into = 1})), "");
  EXPECT_EQ(count.StartBefore({.block = 102}), ChapterPlace{.block = 101});
  EXPECT_EQ(count.StartBefore({.block = 100}), ChapterPlace{.block = 99});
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
      const auto number = chapter->count.NumberOf(0, OneCharacterAt(next));
      if (!number) {
        FAIL() << "page " << page + 1 << " of " << pages << " has no number";
      }
      ASSERT_EQ(number->page, page + 1);
    }
  }
}

TEST(PageCount, NumbersTheTargetAndPagesBeforeItWhateverTheChaptersLength) {
  // Chapters for every distance between kept starts, up to the longest chapter.
  // Pages begin inside blocks and several blocks apart. The test turns pages in
  // both directions, and jumps.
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
      // The page shown begins at a counted start, or one character after it.
      ChapterPlace shown = chapter->Starts()[at];
      shown.into += static_cast<std::uint32_t>(draw(2));
      const std::size_t laidOut = chapter->Settle(shown);
      EXPECT_LE(laidOut, (jumped || turn == 0 ? 2 : 1) * (PageCount::kMostApart - 1));
      // The count must know the starts up to the target, and the previous
      // stretch.
      for (std::size_t page = at < 2 ? 0 : at - 2; page <= at; ++page) {
        for (std::uint32_t on = 0; on <= (page == at ? shown.into - chapter->Starts()[at].into : 1U); ++on) {
          ChapterPlace first = chapter->Starts()[page];
          first.into += on;
          const std::optional<PageCount::Number> number = chapter->count.NumberOf(0, OneCharacterAt(first));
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

TEST(PageCount, NumbersAnyPageOnceItKnowsTheStartsUpToItsEnd) {
  // Pages that begin anywhere and are up to three counted pages long, in order
  // and after jumps.
  // NOLINTNEXTLINE(bugprone-random-generator-seed): the same pages every run, so that a failure can be found again.
  std::mt19937 random(20261226);
  const auto draw = [&random](std::size_t below) { return static_cast<std::size_t>(random()) % below; };
  for (const std::size_t pages : {std::size_t{3}, std::size_t{1024}, std::size_t{1025}, std::size_t{3841},
                                  std::size_t{7681}, PageCount::kMostPages}) {
    SCOPED_TRACE(pages);
    std::vector<ChapterPlace> starts;
    starts.reserve(pages);
    for (std::uint32_t page = 0; page < pages; ++page) {
      starts.push_back({.block = page * 10});
    }
    const auto chapter = std::make_unique<Counted>(std::move(starts));
    chapter->CountChapter();
    ASSERT_TRUE(chapter->count.Done());
    const std::uint32_t end = chapter->End().block;
    std::uint32_t first = 0;
    for (int turn = 0; turn < 400; ++turn) {
      if (first >= end || draw(10) == 0) {
        first = static_cast<std::uint32_t>(draw(end));
      }
      const auto length = static_cast<std::uint32_t>(1 + draw(30));
      const std::uint32_t next = std::min(first + length, end);
      EXPECT_LE(chapter->Settle({.block = next}), 2 * (PageCount::kMostApart - 1));
      const std::size_t expected = std::min<std::size_t>((next + 9) / 10, pages);
      ASSERT_EQ(PageShown(chapter->count, 0, PageOf({.block = first}, {.block = next})),
                std::to_string(expected) + "/" + std::to_string(pages))
          << first << " to " << next;
      first = next;
    }
  }
}

TEST(PageCount, KeepsThePagesOfAStretchWhereTheReaderTurnsBackBeforeItHasThemAll) {
  // The count keeps every sixteenth start. The page shown changes after the
  // test has laid out five of its stretch's fifteen pages again.
  const auto chapter = OnePageABlock(PageCount::kMostPages);
  chapter->CountChapter();
  const ChapterPlace shown{.block = 1607, .into = 0};
  for (int page = 0; page < 5; ++page) {
    ASSERT_TRUE(chapter->Step(shown));
  }
  EXPECT_EQ(Shown(chapter->count, 0, shown), "");
  // For a page two stretches later, the count has none of the starts.
  EXPECT_EQ(chapter->Settle({.block = 1640, .into = 0}), 23U);
  EXPECT_EQ(chapter->Settle(shown), 17U);
  EXPECT_EQ(Shown(chapter->count, 0, shown), "1608/15360");
}

TEST(PageCount, KeepsTheTotalAndPartialStretchWhenALookupFails) {
  const auto chapter = OnePageABlock(2000);
  chapter->CountChapter();
  PageCount& count = chapter->count;
  const ChapterPlace target{.block = 10};
  // The count keeps every fourth start. The test lays out the page that gives
  // the start at block 9, and fails to lay out the next.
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
  EXPECT_FALSE(count.NumberOf(0, OneCharacterAt({})));
  EXPECT_EQ(NextFirst(count), ChapterPlace{});
}

TEST(PageCount, FailsWhereAPageLaidOutAgainRunsPastItsStretch) {
  const auto chapter = OnePageABlock(PageCount::kMostKept + 1);
  chapter->CountChapter();
  const ChapterPlace shown{.block = 5, .into = 0};
  ASSERT_TRUE(chapter->count.Next(shown).has_value());
  EXPECT_TRUE(chapter->count.NumberOf(0, OneCharacterAt({.block = 4})).has_value());
  // The next kept start is at block 6, so this page skips the start at block 5.
  chapter->count.Add(shown, PageOf({.block = 4}, {.block = 6, .into = 0}), chapter->End());
  chapter->count.Resume();
  EXPECT_FALSE(chapter->count.Done());
  EXPECT_FALSE(chapter->count.Next(shown).has_value());
  EXPECT_FALSE(chapter->count.NumberOf(0, OneCharacterAt(shown)).has_value());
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
  EXPECT_FALSE(chapter->count.NumberOf(0, OneCharacterAt({})).has_value());
}

TEST(PageCount, KeepsNothingOfALongChapterForTheNext) {
  // The two chapters have different starts, so a start that remained from the
  // first would give a page of the second a wrong number.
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
