#include "reader/displayed_page.h"

#include <gtest/gtest.h>

#include <cstdint>

#include "epub/import_reason.h"
#include "layout/chapter_lines.h"
#include "reader/book_note.h"
#include "reader/book_page.h"

namespace {
using bn::epub::ImportReason;
using bn::reader::BookNote;
using bn::reader::BookPage;
using bn::reader::DisplayedPage;

BookPage Text(std::uint32_t block) {
  bn::layout::ChapterPage page;
  page.found = true;
  page.first.block = block;
  return BookPage::OfText(1, page);
}

TEST(DisplayedPage, AReversalCanReturnToTheCoveredPageEvenAfterAnotherWasPrepared) {
  DisplayedPage shown;
  BookPage page = Text(3);
  shown.Record(0, page, 2);
  page = Text(9);
  shown.Cover();
  EXPECT_TRUE(shown.Covered());
  EXPECT_FALSE(shown.Visible());
  EXPECT_TRUE(shown.CanReturn(0));
  EXPECT_FALSE(shown.CanReturn(1));
  EXPECT_EQ(shown.Page().First().block, 3U);
  EXPECT_EQ(shown.Entry(), 2U);
  shown.Record(0, page, 4);
  EXPECT_TRUE(shown.Visible());
  EXPECT_FALSE(shown.Covered());
  EXPECT_EQ(shown.Page().First().block, 9U);
  EXPECT_EQ(shown.Entry(), 4U);
}

TEST(DisplayedPage, ReopeningTheSameBookKeepsTheRefreshChoiceButStartsANewRoute) {
  DisplayedPage shown;
  shown.Record(0, Text(3), 2);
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
  shown.Record(0, BookPage::OfNote(1, BookNote::kRefused, {.chapter = ImportReason::kNotXml}), 2);
  EXPECT_TRUE(shown.CanReturn(0));
  EXPECT_EQ(shown.Page().Note(), BookNote::kRefused);
  EXPECT_EQ(shown.Page().Reason().chapter, ImportReason::kNotXml);
  EXPECT_FALSE(shown.HasText());
  EXPECT_FALSE(shown.Entry());
  shown.Record(0, BookPage::None(1, BookNote::kBookNotOpened), 2);
  EXPECT_FALSE(shown.CanReturn(0));
  EXPECT_FALSE(shown.HasText());
}

}  // namespace
