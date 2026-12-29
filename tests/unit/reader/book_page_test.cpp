#include "reader/book_page.h"

#include <gtest/gtest.h>

#include <cstdint>

#include "epub/import_reason.h"
#include "layout/chapter_lines.h"
#include "reader/book_note.h"

namespace {
using bn::epub::ImportReason;
using bn::layout::ChapterPage;
using bn::layout::ChapterPlace;
using bn::reader::BookNote;
using bn::reader::BookPage;
using bn::reader::NotOpened;

ChapterPage Lines(std::uint32_t first, std::uint32_t next) {
  ChapterPage page;
  page.found = true;
  page.first.block = first;
  page.next.block = next;
  page.lines = 20;
  return page;
}

TEST(BookPage, HasNoPageAndNoNoteUntilItIsGivenOne) {
  const BookPage page;
  EXPECT_FALSE(page.Exists());
  EXPECT_FALSE(page.HasText());
  EXPECT_EQ(page.Note(), BookNote::kNone);
}

TEST(BookPage, APageOfTextHasItsChapterAndItsPlacesAndNoNote) {
  const BookPage page = BookPage::OfText(4, Lines(3, 9));
  EXPECT_TRUE(page.Exists());
  EXPECT_TRUE(page.HasText());
  EXPECT_EQ(page.Chapter(), 4U);
  EXPECT_EQ(page.First().block, 3U);
  EXPECT_EQ(page.Next().block, 9U);
  EXPECT_EQ(page.Layout().lines, 20U);
  EXPECT_EQ(page.Note(), BookNote::kNone);
}

TEST(BookPage, ANoteAboutAChapterIsAPageWithoutTextAtOnePlace) {
  const ChapterPlace end = Lines(3, 9).next;
  const BookPage page = BookPage::OfNote(4, BookNote::kCutShort, {.chapter = ImportReason::kNotXml}, end);
  EXPECT_TRUE(page.Exists());
  EXPECT_FALSE(page.HasText());
  EXPECT_EQ(page.Chapter(), 4U);
  EXPECT_EQ(page.Note(), BookNote::kCutShort);
  EXPECT_EQ(page.Reason().chapter, ImportReason::kNotXml);
  EXPECT_EQ(page.First(), end);
  EXPECT_EQ(page.Next(), end);
  EXPECT_EQ(page.Layout().lines, 0U);
}

TEST(BookPage, ANoteAboutTheWholeBookIsNoPageButKeepsTheChapterBefore) {
  const BookPage page = BookPage::None(4, BookNote::kBookNotOpened, {.notOpened = NotOpened::kNotABook});
  EXPECT_FALSE(page.Exists());
  EXPECT_FALSE(page.HasText());
  EXPECT_EQ(page.Chapter(), 4U);
  EXPECT_EQ(page.Note(), BookNote::kBookNotOpened);
  EXPECT_EQ(page.Reason().notOpened, NotOpened::kNotABook);
  EXPECT_EQ(page.First(), ChapterPlace{});
}

TEST(BookPage, IsTheSameTextOnlyWithTheSameChapterAndTheSamePlaces) {
  const BookPage page = BookPage::OfText(4, Lines(3, 9));
  EXPECT_TRUE(page.SameText(BookPage::OfText(4, Lines(3, 9))));
  EXPECT_FALSE(page.SameText(BookPage::OfText(5, Lines(3, 9))));
  EXPECT_FALSE(page.SameText(BookPage::OfText(4, Lines(2, 9))));
  EXPECT_FALSE(page.SameText(BookPage::OfText(4, Lines(3, 8))));
  // Two notes at one place are not the same text, and neither are two pages
  // that do not exist.
  const BookPage note = BookPage::OfNote(4, BookNote::kRefused, {});
  EXPECT_FALSE(note.SameText(note));
  EXPECT_FALSE(BookPage().SameText(BookPage()));
}

}  // namespace
