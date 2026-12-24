#include "reader/displayed_page.h"

#include <gtest/gtest.h>

#include "epub/import_reason.h"
#include "reader/book_note.h"

namespace {
using bn::epub::ImportReason;
using bn::layout::ChapterPage;
using bn::reader::BookNote;
using bn::reader::DisplayedPage;

TEST(DisplayedPage, AReversalCanReturnToTheCoveredPageEvenAfterAnotherWasPrepared) {
  DisplayedPage shown;
  ChapterPage page;
  page.first.block = 3;
  shown.Record(0, 1, &page, BookNote::kNone, {}, 2);
  page.first.block = 9;
  shown.Cover();
  EXPECT_TRUE(shown.Covered());
  EXPECT_FALSE(shown.Visible());
  EXPECT_TRUE(shown.CanReturn(0));
  EXPECT_FALSE(shown.CanReturn(1));
  EXPECT_EQ(shown.Page().first.block, 3U);
  EXPECT_EQ(shown.Entry(), 2U);
  shown.Record(0, 1, &page, BookNote::kNone, {}, 4);
  EXPECT_TRUE(shown.Visible());
  EXPECT_FALSE(shown.Covered());
  EXPECT_EQ(shown.Page().first.block, 9U);
  EXPECT_EQ(shown.Entry(), 4U);
}

TEST(DisplayedPage, ReopeningTheSameBookKeepsTheRefreshChoiceButStartsANewRoute) {
  DisplayedPage shown;
  const ChapterPage page{};
  shown.Record(0, 1, &page, BookNote::kNone, {}, 2);
  shown.OpeningBook();
  EXPECT_FALSE(shown.CanReturn(0));
  EXPECT_FALSE(shown.HasText());
  EXPECT_FALSE(shown.Entry());
  EXPECT_TRUE(shown.SameChapter(0, 1));
  EXPECT_FALSE(shown.SameChapter(0, 2));
  shown.ForgetCard();
  EXPECT_FALSE(shown.SameChapter(0, 1));
  EXPECT_FALSE(shown.Visible());
}

TEST(DisplayedPage, AChapterNoteCanBeRevisitedButHasNoPlaceToSave) {
  DisplayedPage shown;
  const ChapterPage page{};
  shown.Record(0, 1, &page, BookNote::kRefused, {.chapter = ImportReason::kNotXml}, 2);
  EXPECT_TRUE(shown.CanReturn(0));
  EXPECT_EQ(shown.Note(), BookNote::kRefused);
  EXPECT_EQ(shown.Reason().chapter, ImportReason::kNotXml);
  EXPECT_FALSE(shown.HasText());
  EXPECT_FALSE(shown.Entry());
  shown.Record(0, 1, nullptr, BookNote::kBookNotOpened, {}, 2);
  EXPECT_FALSE(shown.CanReturn(0));
  EXPECT_FALSE(shown.HasText());
}

}  // namespace
