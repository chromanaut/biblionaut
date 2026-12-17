#include "reader/page_history.h"

#include <gtest/gtest.h>

#include <cstddef>

#include "layout/chapter_lines.h"
#include "reader/page_finder.h"

namespace {

using bn::layout::ChapterPage;
using bn::layout::ChapterPlace;
using bn::reader::PageFinder;
using bn::reader::PageHistory;

constexpr ChapterPlace kFirst{.block = 1, .into = 3};
constexpr ChapterPlace kNext{.block = 2, .into = 9};
constexpr ChapterPage kPage{.found = true, .filledDown = true, .first = kFirst, .next = kNext};

TEST(PageHistory, RepeatsTheOriginalLayoutOfTheNewestMatchingPage) {
  PageHistory history;
  history.Remember(3, kPage, false);
  history.Remember(4, kPage, false);
  const auto down = history.Before(3, kNext);
  if (!down) {
    FAIL() << "No goal for the previous page";
  }
  EXPECT_EQ(down->chapter, 3U);
  EXPECT_EQ(down->entry, PageFinder::Entry::kDown);
  EXPECT_EQ(down->place, kFirst);
  EXPECT_EQ(down->direction, -1);
  EXPECT_FALSE(history.Before(3, kFirst));
  EXPECT_FALSE(history.Before(5, kNext));

  // Another layout ended at the same line. Showing the older range again
  // leaves the newer one first in the search.
  ChapterPage up = kPage;
  up.first.into = 1;
  up.filledDown = false;
  history.Remember(3, up, false);
  history.Remember(3, kPage, false);
  const auto before = history.Before(3, kNext);
  if (!before) {
    FAIL() << "No goal for the previous page";
  }
  EXPECT_EQ(before->chapter, 3U);
  EXPECT_EQ(before->entry, PageFinder::Entry::kUp);
  EXPECT_EQ(before->place, kNext);
  EXPECT_EQ(before->direction, -1);
}

TEST(PageHistory, CrossesOnlyFromTheEndOfTheWholeChapterJustBefore) {
  PageHistory history;
  history.Remember(0, kPage, true);
  history.Remember(1, kPage, false);
  EXPECT_FALSE(history.Before(0, {}));
  const auto before = history.Before(1, {});
  if (!before) {
    FAIL() << "No goal for the previous page";
  }
  EXPECT_EQ(before->chapter, 0U);
  EXPECT_EQ(before->place, kFirst);
  EXPECT_FALSE(history.Before(2, {}));
  history.Clear();
  EXPECT_FALSE(history.Before(1, {}));
  EXPECT_FALSE(history.Before(1, kNext));
}

TEST(PageHistory, EvictsTheOldestDistinctRangeWhenFull) {
  PageHistory history;
  for (std::size_t chapter = 0; chapter < PageHistory::kCapacity; ++chapter) {
    history.Remember(chapter, kPage, true);
  }
  history.Remember(0, kPage, true);
  EXPECT_TRUE(history.Before(1, {}));
  history.Remember(PageHistory::kCapacity, kPage, true);
  EXPECT_FALSE(history.Before(1, {}));
  EXPECT_TRUE(history.Before(2, {}));
  EXPECT_TRUE(history.Before(PageHistory::kCapacity + 1, {}));
}

}  // namespace
