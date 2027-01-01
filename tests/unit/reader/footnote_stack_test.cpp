#include "books/footnote_stack.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "books/footnote.h"
#include "books/page_finder.h"
#include "bundle_builder.h"
#include "epub/segment.h"
#include "finder_fixture.h"
#include "layout/chapter_lines.h"
#include "storage_fakes.h"

namespace {

using bn::layout::ChapterPlace;
using bn::reader::Footnote;
using bn::reader::FootnoteStack;
using bn::test::BookChapter;
using bn::test::finder::Fixture;
using bn::test::finder::Paragraphs;
using Ending = FootnoteStack::Ending;
using Entry = bn::reader::PageFinder::Entry;
using Found = bn::reader::PageFinder::Found;
using Next = FootnoteStack::Next;

constexpr std::size_t kPageChapter = 3;

Footnote To(std::uint16_t chapter, std::string_view id, std::string_view marker) {
  Footnote footnote;
  footnote.chapter = chapter;
  footnote.id = id;
  footnote.marker.AppendCollapsed(marker);
  return footnote;
}

// Opens the note of `reference` over the page or the note that is open.
void OpenNote(FootnoteStack& stack, const Footnote& reference) {
  if (stack.IsOpen()) {
    stack.NoteRefersTo({reference}, kPageChapter);
  } else {
    stack.PageRefersTo({reference});
  }
  ASSERT_EQ(stack.References().size(), 1U);
  static_cast<void>(stack.Open(0));
}

void SetBreaking(BookChapter& chapter, std::size_t block, std::uint16_t bits) {
  bn::epub::BlockStyle& style = chapter.blocks[block].style;
  style.has |= bn::epub::kBlockBreaking;
  style.breaking |= bits;
}

// Returns a chapter of `count` paragraphs of one line each. Those from `first`
// up to `end` are a marked note with the id "note". Five paragraphs fill a
// page.
BookChapter WithNote(std::size_t count, std::size_t first, std::size_t end) {
  BookChapter chapter = Paragraphs(count);
  for (std::size_t i = first; i < end; ++i) {
    SetBreaking(chapter, i, bn::epub::kBreakNote);
  }
  SetBreaking(chapter, first, bn::epub::kBreakNoteStart);
  std::vector<bn::test::BookPiece>& pieces = chapter.blocks[first].pieces;
  pieces.insert(pieces.begin(), bn::test::BookAnchor("note"));
  return chapter;
}

// Steps the search for the end of the note on top until it finishes.
Ending FindEnd(FootnoteStack& stack, Fixture& fixture) {
  for (int step = 0; step < 1000; ++step) {
    if (const Ending ending = stack.EndStep(fixture.finder); ending != Ending::kMore) {
      return ending;
    }
  }
  ADD_FAILURE() << "the search for the end never finished";
  return Ending::kMore;
}

// Finds the page of `goal`, and does what PageFound() requires, as the viewer
// does, until there is a page to draw.
void FindPage(FootnoteStack& stack, Fixture& fixture, const FootnoteStack::Goal& goal, std::string_view id = {}) {
  fixture.finder.Go(goal, id);
  for (int turn = 0; turn < 10; ++turn) {
    ASSERT_EQ(fixture.Look(), Found::kPage);
    switch (stack.PageFound(fixture.finder)) {
      case Next::kDraw:
        return;
      case Next::kFindStart:
        fixture.finder.Go(stack.Start());
        break;
      case Next::kFindEnd:
        ASSERT_EQ(FindEnd(stack, fixture), Ending::kFound);
        break;
      case Next::kMissing:
        FAIL() << "the stack found no note";
    }
  }
  FAIL() << "the stack never had a page to draw";
}

// Opens the note "note" of chapter 0, and finds its first page.
void ShowNote(FootnoteStack& stack, Fixture& fixture) {
  stack.PageRefersTo({To(0, "note", "1")});
  const FootnoteStack::Search search = stack.Open(0);
  FindPage(stack, fixture, search.goal, search.id);
}

TEST(FootnoteStack, OpensTheChosenReferenceAndForgetsTheOthers) {
  FootnoteStack stack;
  stack.PageRefersTo({To(7, "a", "1"), To(8, "b", "2")});
  EXPECT_FALSE(stack.IsOpen());
  const FootnoteStack::Search search = stack.Open(1);
  EXPECT_EQ(search.goal.chapter, 8U);
  EXPECT_EQ(search.goal.entry, Entry::kDown);
  EXPECT_EQ(search.goal.direction, 0);
  EXPECT_EQ(search.id, "b");
  EXPECT_TRUE(stack.IsOpen());
  EXPECT_EQ(stack.Chapter(), 8U);
  EXPECT_EQ(stack.Title(), "Footnote 2");
  EXPECT_TRUE(stack.References().empty());
}

TEST(FootnoteStack, LeavesOutReferencesToNotesThatAreAlreadyOpen) {
  FootnoteStack stack;
  OpenNote(stack, To(7, "a", "1"));
  OpenNote(stack, To(7, "b", "2"));
  stack.NoteRefersTo({To(7, "a", "1"), To(7, "b", "2"), To(8, "a", "3"), To(7, "c", "4")}, kPageChapter);
  ASSERT_EQ(stack.References().size(), 2U);
  EXPECT_EQ(stack.References()[0].Title(), "Footnote 3");
  EXPECT_EQ(stack.References()[1].Title(), "Footnote 4");
}

TEST(FootnoteStack, LeavesOutTheReferenceBackToWhereTheNoteWasOpenedFrom) {
  FootnoteStack stack;
  Footnote toPage = To(kPageChapter, "ref", "1");
  toPage.startsNote = true;
  Footnote toNote = To(7, "ref", "2");
  toNote.startsNote = true;

  OpenNote(stack, To(7, "a", "1"));
  stack.NoteRefersTo({toPage, To(9, "b", "2")}, kPageChapter);
  ASSERT_EQ(stack.References().size(), 1U);
  EXPECT_EQ(stack.References()[0].id, "b");

  // The reader opens the second note from chapter 7, not from the page's
  // chapter.
  static_cast<void>(stack.Open(0));
  stack.NoteRefersTo({toNote}, kPageChapter);
  EXPECT_TRUE(stack.References().empty());
}

TEST(FootnoteStack, KeepsNoReferencesOnceAsManyNotesAreOpenAsItHolds) {
  FootnoteStack stack;
  for (std::size_t i = 0; i < FootnoteStack::kMostOpen; ++i) {
    OpenNote(stack, To(7, std::to_string(i), "1"));
  }
  stack.NoteRefersTo({To(8, "more", "2")}, kPageChapter);
  EXPECT_TRUE(stack.References().empty());
  stack.CloseTop();
  stack.NoteRefersTo({To(8, "more", "2")}, kPageChapter);
  EXPECT_EQ(stack.References().size(), 1U);
}

TEST(FootnoteStack, TellsTheReaderWhatAPressDoes) {
  FootnoteStack stack;
  OpenNote(stack, To(7, "a", "1"));
  EXPECT_EQ(stack.Hint(), "Back to book");
  stack.NoteRefersTo({To(7, "b", "2")}, kPageChapter);
  EXPECT_EQ(stack.Hint(), "Footnote 2");
  stack.NoteRefersTo({To(7, "b", "2"), To(7, "c", "3")}, kPageChapter);
  EXPECT_EQ(stack.Hint(), "Footnotes");
  static_cast<void>(stack.Open(0));
  EXPECT_EQ(stack.Hint(), "Back to note");
}

TEST(FootnoteStack, ClosesAMissingNoteAtAnyPress) {
  constexpr bn::layout::ChapterPage kPage{.found = true, .first = {.block = 4}, .next = {.block = 6}};
  FootnoteStack stack;
  OpenNote(stack, To(7, "a", "1"));
  stack.NoteRefersTo({To(7, "b", "2")}, kPageChapter);
  EXPECT_EQ(stack.Missing().text, "Press Back or tap to return to the book.");
  EXPECT_TRUE(stack.References().empty());
  EXPECT_FALSE(stack.Turn(1, kPage));
  EXPECT_FALSE(stack.Turn(-1, kPage));

  OpenNote(stack, To(7, "b", "2"));
  EXPECT_EQ(stack.Missing().text, "Press Back or tap to return to the note.");
  stack.CloseTop();
  EXPECT_TRUE(stack.IsOpen());
  stack.CloseTop();
  EXPECT_FALSE(stack.IsOpen());
}

TEST(FootnoteStack, StartsAtTheNoteWhereAPageFilledUpwardWouldBeginBeforeIt) {
  // Paragraph 5 starts a page, so a page filled upward from it has room for the
  // two paragraphs before the note.
  BookChapter chapter = WithNote(12, 2, 9);
  SetBreaking(chapter, 5, bn::epub::kBreakPageBefore);
  Fixture fixture;
  fixture.Open({chapter});
  FootnoteStack stack;
  ShowNote(stack, fixture);
  EXPECT_EQ(fixture.finder.Page().first, (ChapterPlace{.block = 2, .into = 0}));
  const auto second = stack.Turn(1, fixture.finder.Page());
  ASSERT_EQ(second.has_value(), true);
  FindPage(stack, fixture, second.value_or(FootnoteStack::Goal{}));
  ASSERT_EQ(fixture.finder.Page().first, (ChapterPlace{.block = 5, .into = 0}));

  const auto first = stack.Turn(-1, fixture.finder.Page());
  ASSERT_EQ(first.has_value(), true);
  fixture.finder.Go(first.value_or(FootnoteStack::Goal{}));
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_EQ(fixture.finder.Page().first, (ChapterPlace{.block = 0, .into = 0}));
  EXPECT_EQ(stack.PageFound(fixture.finder), Next::kFindStart);
  FindPage(stack, fixture, stack.Start());
  EXPECT_EQ(fixture.finder.Page().first, (ChapterPlace{.block = 2, .into = 0}));
}

TEST(FootnoteStack, ReturnsToAPageThatWasFilledUpward) {
  // Paragraphs 3 and 4 must be on the same page. The page before paragraph 9
  // has room for paragraph 4 but not for both, so it begins at paragraph 5. A
  // page filled down from there would also contain paragraph 9.
  BookChapter chapter = WithNote(20, 1, 18);
  SetBreaking(chapter, 3, bn::epub::kBreakKeepWithNext);
  Fixture fixture;
  fixture.Open({chapter});
  FootnoteStack stack;
  ShowNote(stack, fixture);
  FindPage(stack, fixture, {.chapter = 0, .entry = Entry::kDown, .place = {.block = 9, .into = 0}});
  const auto before = stack.Turn(-1, fixture.finder.Page());
  ASSERT_EQ(before.has_value(), true);
  FindPage(stack, fixture, before.value_or(FootnoteStack::Goal{}));
  const bn::layout::ChapterPage page = fixture.finder.Page();
  ASSERT_FALSE(page.filledDown);
  ASSERT_EQ(page.first, (ChapterPlace{.block = 5, .into = 0}));
  ASSERT_EQ(page.next, (ChapterPlace{.block = 9, .into = 0}));

  FindPage(stack, fixture, stack.Shown());
  EXPECT_EQ(fixture.finder.Page().first, page.first);
  EXPECT_EQ(fixture.finder.Page().next, page.next);
}

TEST(FootnoteStack, FindsTheEndAgainOnceTheRestOfTheChapterIsImported) {
  // The chapter's start has seven of the note's ten paragraphs.
  BookChapter start = WithNote(8, 1, 8);
  start.state = bn::epub::ChapterState::kStarted;
  Fixture fixture;
  fixture.Open({start});
  FootnoteStack stack;
  ShowNote(stack, fixture);
  const auto second = stack.Turn(1, fixture.finder.Page());
  ASSERT_EQ(second.has_value(), true);
  fixture.finder.Go(second.value_or(FootnoteStack::Goal{}));
  ASSERT_EQ(fixture.Look(), Found::kNotImported);

  fixture.file.Close();
  fixture.Open({WithNote(14, 1, 11)});
  fixture.finder.Again();
  ASSERT_EQ(fixture.Look(), Found::kPage);
  ASSERT_EQ(stack.PageFound(fixture.finder), Next::kFindEnd);
  ASSERT_EQ(FindEnd(stack, fixture), Ending::kFound);
  ASSERT_EQ(stack.PageFound(fixture.finder), Next::kDraw);
  EXPECT_EQ(stack.NoteLines(fixture.finder.Lines()).size(), 5U);
  EXPECT_FALSE(stack.Turn(1, fixture.finder.Page()));
}

TEST(FootnoteStack, ReportsAFailedReadWhileItFindsTheEnd) {
  Fixture fixture;
  fixture.Open({WithNote(3000, 1, 2990)});
  FootnoteStack stack;
  stack.PageRefersTo({To(0, "note", "1")});
  const FootnoteStack::Search search = stack.Open(0);
  fixture.finder.Go(search.goal, search.id);
  ASSERT_EQ(fixture.Look(), Found::kPage);
  ASSERT_EQ(stack.PageFound(fixture.finder), Next::kFindEnd);
  fixture.storage.failReads = true;
  EXPECT_EQ(FindEnd(stack, fixture), Ending::kNotRead);
}

}  // namespace
