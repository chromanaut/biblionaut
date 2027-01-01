#include "reader/book_viewer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "bundle_builder.h"
#include "core/input.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/import_reason.h"
#include "epub/segment.h"
#include "epub/style_values.h"
#include "font_image.h"
#include "storage_fakes.h"
#include "test_books.h"
#include "ui/glyph_panel.h"
#include "viewer_fixture.h"

// How the viewer turns pages, shows notes, opens books and chapters, makes a
// tour, and changes the size or typeface.

namespace {

using bn::core::Button;
using bn::core::InputEventKind;
using bn::core::RefreshMode;
using bn::epub::BlockStyle;
using bn::epub::ImportReason;
using bn::reader::BookViewer;
using bn::test::BookBlock;
using bn::test::BookChapter;
using bn::test::BookParagraph;
using bn::test::BookStyle;
using bn::test::BookText;
using bn::test::viewer::CutShort;
using bn::test::viewer::Ems;
using bn::test::viewer::Fixture;
using bn::test::viewer::HeightIn;
using bn::test::viewer::kMargin;
using bn::test::viewer::kMostSpace;
using bn::test::viewer::kRegular;
using bn::test::viewer::kSans;
using bn::test::viewer::kSerif;
using bn::test::viewer::LongChapter;
using bn::test::viewer::Refused;
using bn::test::viewer::RunOf;
using bn::test::viewer::Short;
using bn::test::viewer::TestFace;
using bn::test::viewer::WidthIn;
using State = BookViewer::State;

TEST(BookViewer, TurnsPagesForwardAndBackAcrossChaptersAndSkipsThoseWithNothingToShow) {
  Fixture fixture;
  // The first chapter has twelve lines, the next two have nothing to show, and
  // the last has two lines.
  fixture.Book("book", {Short(12), {.imported = true, .blocks = {}}, {.imported = true, .blocks = {}}, Short(2)});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Lines().size(), 9U);

  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 3U);
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 4 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 3U);
  // Nothing follows the last chapter, so the end of the book covers the page.
  // Up then returns to the page.
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 4 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 3U);
  EXPECT_TRUE(fixture.Said("book: nothing after chapter 4 to show"));
  fixture.Go(Button::kUp);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 4 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 4U);

  // Up shows the last page of the previous chapter that has something to show.
  // The page ends with that chapter's last line.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 3+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 9U);
  // Above that page are three lines. The first of them begins a page, so the
  // viewer fills that page from its top.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 9U);
  EXPECT_EQ(fixture.viewer->Shown(), 6U);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 6U);
  EXPECT_TRUE(fixture.Said("book: nothing before chapter 1 to show"));
  EXPECT_EQ(fixture.PagesSaid(),
            (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0", "chapter 4 at 0+0", "chapter 4 at 0+0",
                                      "chapter 1 at 3+0", "chapter 1 at 0+0"}));
  // The viewer shows another page of the same chapter with a fast refresh, and
  // a page of another chapter with a half refresh. It shows the end of the
  // book, and then the page again, with fast refreshes, as it shows the menu.
  EXPECT_EQ(fixture.Refreshes(),
            (std::vector<RefreshMode>{RefreshMode::kFull, RefreshMode::kFast, RefreshMode::kHalf, RefreshMode::kFast,
                                      RefreshMode::kFast, RefreshMode::kHalf, RefreshMode::kFast}));
}

TEST(BookViewer, ShowsARefusedChapterAsANoteThatExplainsWhyAndPagesPastItEitherWay) {
  Fixture fixture;
  fixture.Book("book", {Short(2), Refused(ImportReason::kNoMemory), Short(2)});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");

  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 2 of 3 cannot be shown");
  EXPECT_EQ(fixture.viewer->NoteText(), "This chapter is too large for this device to show.");
  // The page has the viewer's own words, and none of the book's lines.
  EXPECT_TRUE(fixture.viewer->Lines().empty());
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
  EXPECT_TRUE(fixture.Said("book: chapter 2: the note that it is refused (no memory), made in ")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), 2U);

  // Down leads past the note. Up leads back to it, and then past it to the
  // first chapter.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);

  // Right also leads to the note.
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  EXPECT_EQ(fixture.PagesSaid(),
            (std::vector<std::string>{"chapter 1 at 0+0", "chapter 3 at 0+0", "chapter 1 at 0+0", "chapter 3 at 0+0"}));
}

TEST(BookViewer, EndsACutShortChapterWithANoteThatExplainsWhyAfterItsLastPage) {
  Fixture fixture;
  fixture.Book("book", {CutShort(12, ImportReason::kNotXml), Short(2)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");

  // The note comes after the chapter's last line, as a page of the same
  // chapter.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kCutShort);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 12+0");
  EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 1 of 2 is incomplete");
  EXPECT_EQ(fixture.viewer->NoteText(),
            "This chapter is not formatted correctly in the book, so the rest of it cannot be shown.");
  EXPECT_TRUE(fixture.Said("book: chapter 1: the note that it is cut short (not XML), made in ")) << fixture.AllLines();
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast);

  // Down leads to the next chapter. Up leads back to the note, and then to the
  // chapter's last page as it was shown, which ends with its last line.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kCutShort);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 12+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 3U);
}

TEST(BookViewer, ShowsANoteAgainWhenTheMenuClosesAndAfterASizeChange) {
  Fixture fixture;
  fixture.Book("book", {CutShort(2, ImportReason::kNoMemory), Refused(ImportReason::kUnreadable)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kCutShort);

  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  fixture.Go(Button::kBack);
  ASSERT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kCutShort);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 2+0");
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  EXPECT_EQ(fixture.viewer->Size(), 20U);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kCutShort);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 2+0");

  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  EXPECT_EQ(fixture.viewer->NoteText(), "Part of the book's file is damaged, so this chapter cannot be shown.");
  ASSERT_TRUE(fixture.ChooseText("Size", "Large"));
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
}

TEST(BookViewer, SavesNoPlaceOnANoteAndKeepsThePlaceOfThePageBefore) {
  Fixture fixture;
  fixture.Book("book", {Short(2), Refused(ImportReason::kNotXml)});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), "chapter 1 at 0+0");
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  fixture.Wait(5'000'000);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 1U);
}

TEST(BookViewer, IsIdleOnlyOnceThePageShownIsAtRestAndItsPlaceIsSaved) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  EXPECT_FALSE(fixture.viewer->Idle()) << "the first page is on its way";
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->WorkWaiting()) << "the save is not due yet";
  EXPECT_FALSE(fixture.viewer->Idle()) << "the place of the page shown is not saved yet";
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.viewer->Idle());

  fixture.Press(Button::kDown);
  EXPECT_FALSE(fixture.viewer->Idle()) << "a press waits";
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_FALSE(fixture.viewer->Idle()) << "the place of the next page is not saved yet";
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.viewer->Idle());
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 2U);

  // When the panel shows the menu, the viewer waits for a press, as it does on
  // a page.
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_TRUE(fixture.viewer->Idle());
}

TEST(BookViewer, IsIdleOnceItHasFailed) {
  Fixture fixture;
  fixture.image.clear();  // No fonts image, so the viewer cannot start.
  fixture.Start();
  ASSERT_EQ(fixture.viewer->CurrentState(), State::kFailed);
  EXPECT_TRUE(fixture.viewer->Idle());
}

TEST(BookViewer, BreaksANotesWordsIntoLinesBetweenTheMargins) {
  Fixture fixture;
  fixture.Book("book", {Refused(ImportReason::kNotXml)});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  std::vector<int> tops;
  for (const BookViewer::Placed& glyph : fixture.viewer->Glyphs()) {
    if (glyph.kind != BookViewer::Placed::Kind::kGlyph) {
      continue;
    }
    EXPECT_GE(glyph.x, kMargin);
    EXPECT_LE(glyph.x + glyph.width, 240 - kMargin);
    // Find each line's top from the letters other than y, which is taller.
    if (glyph.height == HeightIn(kSans, 20) && std::ranges::find(tops, glyph.y) == tops.end()) {
      tops.push_back(glyph.y);
    }
  }
  // The title has more than one line, and the text has more lines below it. The
  // viewer cuts only a word that is too long for a line.
  EXPECT_GE(tops.size(), 5U);
  EXPECT_TRUE(std::ranges::is_sorted(tops));
}

TEST(BookViewer, FastBookSelectionAppliesOnlyToTheFirstPageAfterTheLibrary) {
  Fixture fixture;
  fixture.Book("a", {Short(2)});
  fixture.Book("b", {Short(2), Short(2)});
  fixture.Start();
  fixture.viewer->UseFastBookSelection(true);
  fixture.Settle();
  ASSERT_EQ(fixture.Refreshes().back(), RefreshMode::kFull);
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  ASSERT_EQ(fixture.BookPlace(), 1U);
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast);
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kHalf);
}

TEST(BookViewer, AnImportNoticeEndsFastBookSelection) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.Book("a", {Short(2)});
  fixture.EpubBook("b", "/books/b.epub", 2, 12);
  fixture.Start();
  fixture.viewer->UseFastBookSelection(true);
  fixture.Settle();
  // Each reading of the clock advances it, so that the import of the first
  // chapter takes long enough for the notice.
  fixture.clock.step = 100'000;
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  ASSERT_EQ(fixture.viewer->ImportTitle(), "Preparing chapter 1 of 2");
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kHalf);
}

TEST(BookViewer, FastBookSelectionStillClearsTheLibraryForARefusalNote) {
  Fixture fixture;
  fixture.Book("a", {Short(2)});
  fixture.Book("b", {Refused(ImportReason::kNoMemory)});
  fixture.Start();
  fixture.viewer->UseFastBookSelection(true);
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kHalf);
}

TEST(BookViewer, ShowsANoteAboutTheBookAsAPageTurnedWhereItsChapterWasOnThePanel) {
  const auto showSecondChapter = [](Fixture& fixture) {
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kRight);
    ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
    ASSERT_EQ(fixture.Refreshes().back(), RefreshMode::kHalf);
    fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  };
  {
    SCOPED_TRACE("the card fails as the viewer lays out the page again");
    Fixture fixture;
    fixture.Book("book", {LongChapter(), LongChapter()});
    showSecondChapter(fixture);
    fixture.storage.failReads = true;
    ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
    ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotOpened) << fixture.AllLines();
    EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast);
  }
  {
    SCOPED_TRACE("the reader chooses the book again, and the card fails");
    Fixture fixture;
    fixture.Book("book", {LongChapter(), LongChapter()});
    showSecondChapter(fixture);
    fixture.storage.failReads = true;
    ASSERT_TRUE(fixture.Choose({"Library", "book"}));
    ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotOpened) << fixture.AllLines();
    EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast);
  }
  {
    SCOPED_TRACE("the reader chooses the book again, and the viewer cannot import it");
    Fixture fixture;
    fixture.EpubBook("book", "/books/book.epub", 2, 5, {0, 1});
    showSecondChapter(fixture);
    // Someone replaces the EPUB with a ZIP file that has no package in it.
    fixture.storage.Put("/books/book.epub", bn::test::Epub({{.name = "a.txt", .contents = "xx"}}));
    ASSERT_TRUE(fixture.Choose({"Library", "book"}));
    ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotImported) << fixture.AllLines();
    EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast);
  }
}

TEST(BookViewer, ShowsAnotherChapterAsAPageTurnedWhereItsRefreshPolicySaysSo) {
  for (const bool ahead : {false, true}) {
    Fixture fixture;
    fixture.drawAhead = ahead;
    std::vector<BookChapter> chapters(20, Short(2));
    chapters.push_back(Refused(ImportReason::kNoMemory));
    chapters.push_back(Short(2));
    fixture.Book("a", chapters);
    fixture.Book("b", {Short(2)});
    fixture.Start();
    fixture.viewer->UseFastChapters(true);
    fixture.Settle();
    // Each chapter has one page. Down and Up turn pages across chapters, and
    // Right goes to the next chapter. The viewer counts all of these as pages
    // turned, and shows every kHalfEvery-th with a half refresh.
    std::vector<RefreshMode> wanted = {RefreshMode::kFull};
    for (std::uint32_t turned = 1; turned <= bn::ui::GlyphPanel::kHalfEvery + 3; ++turned) {
      fixture.Go(turned == 5 ? Button::kUp : turned % 4 == 0 ? Button::kRight : Button::kDown);
      wanted.push_back(turned == bn::ui::GlyphPanel::kHalfEvery ? RefreshMode::kHalf : RefreshMode::kFast);
    }
    EXPECT_EQ(fixture.Refreshes(), wanted);
    ASSERT_EQ(fixture.Where(), "chapter 17 at 0+0");

    // The viewer shows a note, and the page after it, with a half refresh.
    for (int turned = 0; turned < 3; ++turned) {
      fixture.Go(Button::kDown);
      EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast) << turned;
    }
    ASSERT_EQ(fixture.Where(), "chapter 20 at 0+0");
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
    EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kHalf);
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 22 at 0+0");
    EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kHalf);

    // It also shows the first page of another book with a half refresh.
    ASSERT_TRUE(fixture.Choose({"Library", "b"}));
    ASSERT_EQ(fixture.BookPlace(), 1U);
    EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kHalf);
  }
}

TEST(BookViewer, ANoticeThatAChapterIsPreparedEndsTheFastRefreshOfAnotherChapter) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 2, 5, {0});
  fixture.Start();
  fixture.viewer->UseFastChapters(true);
  fixture.Settle();
  // Each reading of the clock advances it, so that the import of the chapter
  // takes long enough for the notice.
  fixture.clock.step = 100'000;
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->ImportTitle(), "Preparing chapter 2 of 2");
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kHalf);
}

TEST(BookViewer, ShowsTheFirstPageOfAnotherBookByAHalfRefresh) {
  Fixture fixture;
  fixture.Book("a-first", {Short(12)});
  fixture.Book("b-second", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_TRUE(fixture.Choose({"Library", "b-second"}));
  EXPECT_EQ(fixture.BookPlace(), 1U);
  fixture.Go(Button::kDown);
  // The viewer shows the first page with a full refresh, and the next page and
  // the lists with fast ones. It shows the other book's first page with a half
  // refresh, and its next page with a fast one.
  const std::vector<RefreshMode> modes = fixture.Refreshes();
  ASSERT_GE(modes.size(), 5U);
  EXPECT_EQ(modes[0], RefreshMode::kFull);
  for (std::size_t at = 1; at + 2 < modes.size(); ++at) {
    EXPECT_EQ(modes[at], RefreshMode::kFast) << at;
  }
  EXPECT_EQ(modes[modes.size() - 2], RefreshMode::kHalf);
  EXPECT_EQ(modes.back(), RefreshMode::kFast);
  // A press requested each page after the first, including the press that chose
  // the book.
  EXPECT_EQ(fixture.LinesThatBegin("book: from the press").size(), 3U) << fixture.AllLines();
}

TEST(BookViewer, LogsEachPageInLinesShorterThanTheLogLineLimit) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  // Each reading of the clock advances it by a slice, so each time in the log
  // has several digits.
  fixture.clock.step = 30000;
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter ");
  const std::vector<std::string> panel = fixture.LinesThatBegin("book: the panel: ");
  ASSERT_EQ(pages.size(), 2U) << fixture.AllLines();
  ASSERT_EQ(panel.size(), 2U) << fixture.AllLines();
  // The viewer laid out the second page ahead, and its log line reports it.
  EXPECT_NE(pages[1].find(" (laid out ahead in "), std::string::npos) << pages[1];
  for (const std::string& line : fixture.Lines()) {
    EXPECT_LT(line.size(), bn::core::kMaxTextLength) << line;
  }
  // Each line is complete, up to its last figure.
  for (const std::string& line : pages) {
    EXPECT_TRUE(line.ends_with(" ms")) << line;
    EXPECT_EQ(line.find("planes"), std::string::npos) << line;
  }
  for (const std::string& line : panel) {
    EXPECT_TRUE(line.ends_with(" ms") || line.ends_with("requested")) << line;
    EXPECT_NE(line.find(" refresh "), std::string::npos) << line;
  }
}

TEST(BookViewer, LogsHowLongAfterThePressItsPageReachedThePanel) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // No press requested the first page.
  EXPECT_TRUE(fixture.LinesThatBegin("book: from the press").empty());
  fixture.Go(Button::kDown);
  const std::vector<std::string> said = fixture.LinesThatBegin("book: from the press");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_NE(said[0].find(" ms to the refresh and "), std::string::npos) << said[0];
  EXPECT_NE(said[0].find(" ms to the page"), std::string::npos) << said[0];
  // No press requests the pages of a tour either.
  Fixture touring;
  touring.tour = true;
  touring.Book("book", {Short(30)});
  touring.Start();
  touring.Settle();
  EXPECT_GT(touring.viewer->Shown(), 1U);
  EXPECT_TRUE(touring.LinesThatBegin("book: from the press").empty());
}

TEST(BookViewer, TimesEachPageOfATourFromWhenTheTourRequestedIt) {
  Fixture touring;
  touring.tour = true;
  touring.Book("a", {Short(30)});
  touring.Book("b", {Short(30)});
  touring.Start();
  touring.Settle();
  ASSERT_TRUE(touring.viewer->TourDone()) << touring.AllLines();
  // The tour requested every page except the very first: the pages forward, the
  // pages back, and the second book's first page.
  const std::vector<std::string> said = touring.LinesThatBegin("book: from the tour's request, ");
  EXPECT_EQ(said.size(), touring.viewer->Shown() - 1) << touring.AllLines();
  for (const std::string& line : said) {
    EXPECT_NE(line.find(" ms to the refresh and "), std::string::npos) << line;
    EXPECT_TRUE(line.ends_with(" ms to the page")) << line;
  }
}

TEST(BookViewer, GoesToTheStartOfTheNextAndThePreviousChapter) {
  Fixture fixture;
  fixture.Book("book", {Short(12), {.imported = true, .blocks = {}}, Short(12), Short(1)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 9+0");
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 4 at 0+0");
  // No chapter follows, so the end of the book covers the page until the reader
  // goes back.
  fixture.Go(Button::kRight);
  EXPECT_TRUE(fixture.viewer->MenuOpen());
  fixture.Go(Button::kLeft);
  EXPECT_EQ(fixture.Where(), "chapter 4 at 0+0");
  fixture.Go(Button::kLeft);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  fixture.Go(Button::kLeft);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Go(Button::kLeft);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 7U);
}

TEST(BookViewer, ChangesTheSizeAndTypefaceFromThePageShown) {
  Fixture fixture;
  std::string text;
  for (int word = 0; word < 30; ++word) {
    text += "xxxx ";
  }
  text.pop_back();
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph(text)}}});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+90");

  // After a change of size, the viewer shows the page that contains the place
  // where the page shown began. A line holds four words of 40 pixels and three
  // spaces of 5, so the line with the nineteenth word begins with the
  // seventeenth.
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+80");
  ASSERT_FALSE(fixture.viewer->Glyphs().empty());
  EXPECT_EQ(fixture.viewer->Glyphs()[0].width, WidthIn(kRegular, 20));
  EXPECT_EQ(fixture.viewer->Glyphs()[0].height, HeightIn(kSerif, 20));
  EXPECT_TRUE(fixture.Said("book: laid out in the serif at 20 px"));

  // The other typeface, at the same size.
  ASSERT_TRUE(fixture.ChooseText("Typeface", "Sans"));
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+80");
  EXPECT_EQ(fixture.viewer->Glyphs()[0].height, HeightIn(kSans, 20));
  EXPECT_TRUE(fixture.Said("book: laid out in the sans at 20 px"));

  ASSERT_TRUE(fixture.ChooseText("Size", "Large"));
  EXPECT_EQ(fixture.viewer->Size(), 30);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
  EXPECT_EQ(fixture.viewer->Shown(), 5U);
}

TEST(BookViewer, GoesFromBookToBookAndBackToTheFirstWhereItWasLeft) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {{.imported = true, .blocks = {BookParagraph("yy")}}});
  // The file that a Mac writes beside each file it copies is not a book.
  fixture.storage.Put("/books/._b", {1, 2, 3});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.CardBooks().size(), 2U);
  fixture.Go(Button::kDown);
  ASSERT_TRUE(fixture.Choose({"Library", "b"}));
  EXPECT_EQ(fixture.BookPlace(), 1U);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  ASSERT_EQ(fixture.viewer->Glyphs().size(), 2U);
  EXPECT_EQ(fixture.viewer->Glyphs()[0].height, HeightIn(kSerif, 30) + 3);
  // These letters have two thirds of full ink, so the page has a gray pass.
  EXPECT_TRUE(fixture.viewer->GrayShown());
  // The reader left the first book at its second page, and it opens there
  // again. The viewer saved that place when it opened the library, before the
  // save was due.
  EXPECT_EQ(fixture.LeftAt("a"), "chapter 1 at 9+0");
  ASSERT_TRUE(fixture.Choose({"Library", "a"}));
  EXPECT_EQ(fixture.BookPlace(), 0U);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 6U);
  EXPECT_EQ(fixture.viewer->Shown(), 4U);
  EXPECT_TRUE(fixture.Said("book: where it was left: chapter 1 at 9+0")) << fixture.AllLines();
  // The reader left the second book at its first page.
  EXPECT_EQ(fixture.LeftAt("b"), "chapter 1 at 0+0");
}

TEST(BookViewer, AsksForAShorterNameWhenABooksFileNameIsTooLongForItsBundle) {
  Fixture fixture;
  // Its path is a byte longer than the card accepts.
  fixture.storage.Put("/books/" + std::string(244, 'n') + ".epub", bn::test::Epub(bn::test::BookOfChapters(2, 5)));
  fixture.Start();
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotOpened);
  EXPECT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kNameTooLong);
  EXPECT_EQ(fixture.viewer->NoteTitle(), std::string(244, 'n') + " cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(),
            "The name of its file on the memory card is too long. Give the file a shorter name to read this book.");
}

TEST(BookViewer, ReportsThatANonBookFileAndABookWithNothingInItCannotBeOpened) {
  Fixture fixture;
  // A file named as an EPUB that is not a ZIP file.
  fixture.storage.Put("/books/a-not-a-bundle.epub", std::vector<std::uint8_t>(10000, 0x5A));
  fixture.Book("b-nothing", {{.imported = true, .blocks = {}}, {.imported = true, .blocks = {}}});
  fixture.Book("c-book", {Short(1)});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_FALSE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotOpened);
  EXPECT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kNotABook);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "a-not-a-bundle cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(), "This file is not a book the device can read.");
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_TRUE(fixture.Said("book: a-not-a-bundle.epub: nothing to show ("));
  EXPECT_TRUE(
      fixture.Said("book: a-not-a-bundle.epub: the note that it cannot be opened (the importer cannot read "
                   "the EPUB as a ZIP file)"))
      << fixture.AllLines();
  // Down and Right do nothing. The menu can open another book.
  fixture.Go(Button::kDown);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  ASSERT_TRUE(fixture.Choose({"Library", "b-nothing"}));
  EXPECT_FALSE(fixture.viewer->HasPage());
  EXPECT_TRUE(fixture.Said("book: b-nothing.epub: nothing to show (no chapter of it has anything to show)"));
  EXPECT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kNothingToShow);
  EXPECT_EQ(fixture.viewer->NoteText(), "It has nothing in it the device can show.");
  ASSERT_TRUE(fixture.Choose({"Library", "c-book"}));
  EXPECT_TRUE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 2U);
  EXPECT_EQ(fixture.viewer->Shown(), 3U);
  // The viewer shows the same note in place of a page of another book.
  ASSERT_TRUE(fixture.Choose({"Library", "b-nothing"}));
  EXPECT_FALSE(fixture.viewer->HasPage()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kNothingToShow);
  EXPECT_EQ(fixture.viewer->Shown(), 4U);
}

TEST(BookViewer, ReportsWhenTheCardHasNoBooks) {
  Fixture fixture;
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_TRUE(fixture.Said("library: No books"));
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
  fixture.Go(Button::kDown);
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.viewer->HasPage());
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  // The reader can still open the settings.
  fixture.Go(Button::kRight);
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  fixture.Go(Button::kLeft);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  fixture.Go(Button::kConfirm);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  fixture.Book("book", {Short(1)});
  fixture.Go(Button::kConfirm);
  EXPECT_TRUE(fixture.viewer->HasPage()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 2U);
}

TEST(BookViewer, YieldsWhileListingAndCountsFilesItSkipsAgainstTheLimit) {
  Fixture fixture;
  fixture.Book("a", {Short(1)});
  for (int i = 0; i < 32; ++i) {
    fixture.storage.Put("/books/notes" + std::to_string(i) + ".txt", {1});
  }
  fixture.storage.failListingAfter = 40;
  fixture.Start();
  EXPECT_EQ(fixture.storage.failListingAfter, 24);
  EXPECT_TRUE(fixture.switcher->WorkWaiting());
  EXPECT_FALSE(fixture.switcher->Idle());
  EXPECT_TRUE(fixture.viewer->BookName().empty());

  // One slow read uses up the slice before the shelf reaches the limit on
  // entries.
  const auto step = fixture.clock.step;
  fixture.clock.step = BookViewer::kSliceUs;
  fixture.switcher->Tick();
  fixture.clock.step = step;
  EXPECT_EQ(fixture.storage.failListingAfter, 23);
  EXPECT_TRUE(fixture.viewer->BookName().empty());
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->BookName(), "a.epub");
  EXPECT_TRUE(fixture.viewer->HasPage()) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.directoryOpens, fixture.storage.directoryCloses);
}

TEST(BookViewer, AMenuPressDuringListingWaitsForTheCompleteList) {
  Fixture fixture;
  fixture.Book("a", {Short(1)});
  fixture.Book("b", {Short(1)});
  fixture.storage.listBackwards = true;
  const auto step = fixture.clock.step;
  fixture.clock.step = BookViewer::kSliceUs;
  fixture.Start();
  fixture.clock.step = step;
  ASSERT_TRUE(fixture.viewer->BookName().empty());
  fixture.Press(Button::kConfirm);
  fixture.Settle();
  EXPECT_TRUE(fixture.viewer->MenuOpen()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->BookName(), "a.epub");
}

TEST(BookViewer, SleepCancelsAnUnfinishedListingWithoutOpeningABook) {
  Fixture fixture;
  fixture.Book("a", {Short(1)});
  fixture.clock.step = BookViewer::kSliceUs;
  fixture.Start();
  ASSERT_EQ(fixture.storage.directoryOpens, 1);
  ASSERT_EQ(fixture.storage.directoryCloses, 0);
  fixture.switcher->Sleep();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_EQ(fixture.storage.directoryCloses, 1);
  EXPECT_TRUE(fixture.viewer->BookName().empty());
  EXPECT_FALSE(fixture.viewer->HasPage());
}

TEST(BookViewer, ReportsAFailedFolderReadAndRetriesOnConfirm) {
  Fixture fixture;
  fixture.Book("a", {Short(1)});
  fixture.Book("b", {Short(1)});
  fixture.storage.failListingAfter = 1;
  fixture.clock.step = BookViewer::kSliceUs;
  fixture.Start();
  ASSERT_EQ(fixture.storage.directoryCloses, 0);
  fixture.Settle();
  EXPECT_TRUE(fixture.CardBooks().empty());
  EXPECT_FALSE(fixture.viewer->HasPage());
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_TRUE(fixture.Said("library: Cannot read books folder")) << fixture.AllLines();
  fixture.storage.failListingAfter = -1;
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(fixture.CardBooks().size(), 2U);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_TRUE(fixture.viewer->HasPage()) << fixture.AllLines();
}

TEST(BookViewer, ReportsWhenThereIsNoCardAndFindsOnePutInLater) {
  Fixture fixture;
  fixture.Book("book", {Short(1)});
  fixture.storage.TakeOut();
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_TRUE(fixture.Said("library: No memory card"));
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
  fixture.Touch(500, 500);
  fixture.Touch(500, 500, InputEventKind::kTouchLift);
  fixture.Settle();
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_TRUE(fixture.Said("book: found no memory card (absent)"));
  EXPECT_FALSE(fixture.viewer->HasPage());
  fixture.storage.PutBack();
  fixture.Go(Button::kConfirm);
  EXPECT_TRUE(fixture.viewer->HasPage()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 2U);
}

TEST(BookViewer, FindsTheBooksCopiedToTheCardWhileItWasOut) {
  Fixture fixture;
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  // Someone takes the card out, copies a book to it, and puts it back. Until
  // storage starts again, the card answers nothing.
  fixture.Book("book", {Short(1)});
  fixture.storage.TakeOut();
  fixture.storage.PutBack();
  fixture.Go(Button::kConfirm);
  EXPECT_TRUE(fixture.viewer->HasPage()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 2U);
}

TEST(BookViewer, RebuildsThePageAfterTheLibraryOnBothSidesOfTheMenuFaceLimit) {
  for (const int styles : {2, 3}) {
    Fixture fixture;
    BookBlock large;
    BookBlock small;
    small.style.has = bn::epub::kBlockSize;
    small.style.size = 667;
    for (std::uint16_t bits = 0; bits < 4; ++bits) {
      large.pieces.push_back(BookStyle(RunOf(bits)));
      large.pieces.push_back(BookText("x "));
      if (bits < styles) {
        small.pieces.push_back(BookStyle(RunOf(bits)));
        small.pieces.push_back(BookText("x "));
      }
    }
    fixture.Book("book", {{.imported = true, .blocks = {large, small}}});
    fixture.Start();
    fixture.Settle();
    ASSERT_TRUE(fixture.Said(styles == 2 ? "book: 8 faces held" : "book: 9 faces held")) << fixture.AllLines();
    const auto glyphs = fixture.viewer->Glyphs().size();
    ASSERT_TRUE(fixture.Choose({"Library"}, true));
    ASSERT_NE(fixture.switcher->Library(), nullptr);
    fixture.Go(Button::kBack);
    EXPECT_EQ(fixture.viewer->Glyphs().size(), glyphs);
    EXPECT_EQ(fixture.viewer->Setting().RunsNotHeld(), 0U);
  }
}

TEST(BookViewer, ReleasesTheFacesHeldWhenAPageBeginsWithMoreThanItKeeps) {
  Fixture fixture;
  // A page in the serif's four styles at both sizes, which needs eight faces
  // and the two fallback faces. The next page is plain.
  BookBlock large;
  BookBlock small;
  small.style.has = bn::epub::kBlockSize;
  small.style.size = 667;
  for (std::uint16_t bits = 0; bits < 4; ++bits) {
    large.pieces.push_back(BookStyle(RunOf(bits)));
    large.pieces.push_back(BookText("x "));
    small.pieces.push_back(BookStyle(RunOf(bits)));
    small.pieces.push_back(BookText("x "));
  }
  fixture.Book("book", {{.imported = true, .blocks = {large, small}}, Short(1)});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 8U);
  EXPECT_TRUE(fixture.Said("book: 10 faces held"));
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_TRUE(fixture.Said("book: 2 faces held"));
  // On the page with many faces, the viewer holds them again and draws the page
  // as before.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 8U);
  EXPECT_EQ(fixture.viewer->Setting().RunsNotHeld(), 0U);
  EXPECT_EQ(fixture.viewer->Setting().RunsGivenUp(), 0U);
}

TEST(BookViewer, SetsARunInItsBlocksOwnFaceWhereThereIsNoRoomForTheRunsFace) {
  Fixture fixture;
  // There is room for the table of faces, the serif at 30, and its fallback,
  // but not for the italic.
  BookBlock block;
  block.pieces = {BookText("x "), BookStyle(RunOf(bn::epub::kTextItalic)), BookText("x")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  // The whole image is 14 faces, so this many pages hold three faces, not four.
  fixture.pages = (fixture.image.size() * 7 / 28 / Fixture::kPageBytes) + 1;
  fixture.Start();
  ASSERT_EQ(fixture.viewer->CurrentState(), State::kReady);
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 2U);
  EXPECT_GT(fixture.viewer->Setting().RunsNotHeld(), 0U);
  EXPECT_EQ(glyphs[1].width, WidthIn(kRegular, 30));
}

TEST(BookViewer, WorksASliceAtATimeHoweverLongABlockIs) {
  Fixture fixture;
  // The longest block a segment allows, less the line end it leaves room for.
  std::string text;
  for (std::uint32_t word = 0; word < (bn::epub::kSegmentMostBlockCharacters - 1) / 5; ++word) {
    text += "xxxx ";
  }
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph(text)}}});
  fixture.clock.step = 500;
  fixture.Start();
  // No turn takes much longer than a slice by the clock, which advances only
  // when the code reads it.
  std::uint64_t longest = 0;
  for (int turn = 0; turn < 100000 && fixture.viewer->Shown() == 0; ++turn) {
    fixture.display.busy = false;
    const std::uint64_t before = fixture.clock.now;
    fixture.viewer->Tick();
    longest = std::max(longest, fixture.clock.now - before);
  }
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_LT(longest, BookViewer::kSliceUs + 5000);
  // The last page is far down the block. The viewer fills it up from the
  // chapter's end.
  fixture.Go(Button::kRight);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->Lines().size(), 9U);
}

TEST(BookViewer, LaysOutTextInTheSansWhereTheImageHasNoSerif) {
  Fixture fixture;
  fixture.Book("book", {Short(1)});
  fixture.image = bn::test::FontImageBytes({TestFace(kSans, kRegular, 20)});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 2U) << fixture.AllLines();
  // The image has no other size and no other typeface. The Text page tells the
  // reader that there is no other typeface.
  EXPECT_TRUE(fixture.ChooseText("Size", "Medium"));
  ASSERT_TRUE(fixture.ChooseText("Typeface", "Sans", true));
  EXPECT_EQ(fixture.viewer->ShownMenuText(0).second, "The only one on this device");
  fixture.Go(Button::kRight);
  fixture.Go(Button::kLeft);
  EXPECT_EQ(fixture.viewer->ShownMenuText(0).value, "Sans");
  fixture.Go(Button::kBack);
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.ChooseText("Typeface", "Serif"));
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
  EXPECT_EQ(fixture.viewer->Size(), 20);
  // Nothing changed, so the viewer does not log the size and typeface again.
  EXPECT_EQ(fixture.LinesThatBegin("book: laid out in the ").size(), 0U) << fixture.AllLines();
}

TEST(BookViewer, GoesThroughSomePagesOfEachBookByItselfOnATour) {
  Fixture fixture;
  fixture.Book("a", {Short(30), Short(30)});
  fixture.Book("b", {Short(2)});
  fixture.tour = true;
  fixture.Start();
  // Nobody presses a button on a tour, so the device must not sleep by itself
  // until the tour is done.
  EXPECT_EQ(fixture.viewer->SleepAfterUs(), 0U);
  fixture.Settle();
  EXPECT_TRUE(fixture.viewer->TourDone());
  EXPECT_EQ(fixture.viewer->SleepAfterUs(), BookViewer::kSleepAfterUs);
  EXPECT_EQ(fixture.LinesThatBegin("book: the tour is done.").size(), 1U);
  // In the first book, the tour goes through six pages forward and two back.
  // The second book has one page, so the tour's other requests there lead to no
  // page.
  EXPECT_EQ(fixture.PagesSaid(),
            (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0", "chapter 1 at 18+0", "chapter 1 at 27+0",
                                      "chapter 2 at 0+0", "chapter 2 at 9+0", "chapter 2 at 0+0", "chapter 1 at 27+0",
                                      "chapter 1 at 0+0"}));
  // After the tour, the buttons and the menu work as usual.
  ASSERT_TRUE(fixture.Choose({"Library", "a"}));
  EXPECT_EQ(fixture.BookPlace(), 0U);
}

TEST(BookViewer, GoesPastABookThatItCannotOpenOnATour) {
  Fixture fixture;
  fixture.storage.Put(Fixture::EpubOf("a"), std::vector<std::uint8_t>(64, 0x33));
  fixture.Book("b", {Short(2)});
  fixture.tour = true;
  fixture.Start();
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kNotABook);
  // The note counts as the first page, and no request leads to a page of this
  // book. The tour then opens the next book.
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->BookName(), "b.epub");
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0"}));
  EXPECT_TRUE(fixture.viewer->TourDone());
}

TEST(BookViewer, GoesOnWithATourWhenTheCardFailsToReadAPage) {
  Fixture fixture;
  fixture.Book("a", {Short(18), Short(30)});
  fixture.tour = true;
  fixture.Start();
  fixture.TickUntilShown();
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.PagesSaid().back(), "chapter 1 at 9+0");
  // The tour requests the next chapter, and the card fails to read it, twice.
  fixture.storage.failReadAfter = 0;
  fixture.storage.failReadCount = 2;
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: the viewer could not read the card: it keeps the page shown")) << fixture.AllLines();
  // The page that the viewer kept counts as the third. The tour then goes on to
  // the sixth page, and two pages back.
  EXPECT_EQ(fixture.PagesSaid(),
            (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0", "chapter 2 at 0+0", "chapter 2 at 9+0",
                                      "chapter 2 at 18+0", "chapter 2 at 9+0", "chapter 2 at 0+0"}));
  EXPECT_TRUE(fixture.viewer->TourDone());
}

TEST(BookViewer, SortsTheBooksByNameInWhicheverOrderTheCardListsThem) {
  Fixture fixture;
  fixture.Book("b", {Short(1)});
  fixture.Book("c", {Short(1)});
  fixture.Book("a", {Short(1)});
  fixture.storage.listBackwards = true;
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.CardBooks(), (std::vector<std::string>{"a.epub", "b.epub", "c.epub"}));
  EXPECT_TRUE(fixture.Said("book: a.epub: 1 chapter"));
}

TEST(BookViewer, ReleasesTheFacesOfThePreviousSize) {
  Fixture fixture;
  fixture.Book("book", {Short(1)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  ASSERT_EQ(fixture.viewer->Size(), 20);
  ASSERT_EQ(fixture.viewer->Glyphs().size(), 2U);
  // At the first size, the viewer holds the serif and the fallback face. At the
  // other size, it holds those and the bold of the menu's title, and no face of
  // the previous size. The viewer logs the faces that it holds when they
  // change.
  std::vector<std::string> held;
  for (const std::string& line : fixture.LinesThatBegin("book: ")) {
    if (line.find(" held, ") != std::string::npos) {
      held.push_back(line.substr(0, line.find(" held, ")));
    }
  }
  EXPECT_EQ(held, (std::vector<std::string>{"book: 2 faces", "book: 3 faces"}));
}

TEST(BookViewer, FindsThePageAboveAfterASizeChangeWithNothingKeptFromThePreviousSize) {
  Fixture fixture;
  // Ten paragraphs of one line each, with a space of twice the reader's size
  // after each. Then one paragraph of 150 words, which is more than a page at
  // either size. At 30, a short paragraph is a line of 36 and a space of 60, so
  // four fit on a page.
  BlockStyle style;
  style.has = bn::epub::kBlockSpaceAfter;
  style.spaceAfter = Ems(128);
  ASSERT_LE(60, kMostSpace);
  BookChapter chapter;
  for (int i = 0; i < 10; ++i) {
    chapter.blocks.push_back(BookParagraph("xx", style));
  }
  std::string text;
  for (int word = 0; word < 150; ++word) {
    text += "xx ";
  }
  text.pop_back();
  chapter.blocks.push_back(BookParagraph(text));
  fixture.Book("book", {chapter});
  fixture.Start();
  fixture.Settle();
  // The third page has the last two short paragraphs and four lines of the long
  // one, five words each. The fourth page begins with the fifth line of the
  // long one.
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 10+60");
  // At 20, a line has seven words, and the third line contains that place.
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  ASSERT_EQ(fixture.viewer->Size(), 20);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 10+42");
  // The previous page has the long paragraph's first two lines, which are 48 of
  // the 352 pixels. Above them are as many short paragraphs as fit, at 24 each
  // with 40 after it, which is four. With the spacing at 30, it would be three.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 6+0");
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 36U);
  for (std::size_t block = 0; block < 5; ++block) {
    EXPECT_EQ(glyphs[block * 2].y - glyphs[0].y, static_cast<int>(block) * 64) << block;
  }
}

TEST(BookViewer, BeginsThePageAfterASizeChangeAboveItsPlaceWhereThatLineIsKeptWithTheLinesBefore) {
  Fixture fixture;
  // A block of 56 words that must be kept together. At 30, it has twelve lines
  // of five words, more than a page holds, so the second page begins partway
  // down it. At 20, it has eight lines of seven words, which fit on a page, so
  // the page with that place is the whole block.
  BlockStyle style;
  style.has = bn::epub::kBlockBreaking;
  style.breaking = bn::epub::kBreakKeepTogether;
  std::string text;
  for (int word = 0; word < 56; ++word) {
    text += "xx ";
  }
  text.pop_back();
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph(text, style)}}});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+135");
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  ASSERT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 112U);
}

TEST(BookViewer, TurnsPagesInTheOpenChapterWithoutOpeningItAgain) {
  Fixture fixture;
  fixture.Book("book", {Short(600)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  // To open a chapter, the viewer reads its directory, which is the last page
  // of its segment, and here of the file. The viewer reads it for the first
  // page, and not again when it turns a page near the chapter's start.
  const std::vector<bn::test::FakeStorage::ReadCall>& reads = fixture.storage.reads;
  const std::size_t lastPage =
      fixture.storage.entries.at(Fixture::BundleOf("book")).data.size() - bn::epub::kBundlePageBytes;
  const auto reachesIt = [lastPage](const bn::test::FakeStorage::ReadCall& read) {
    return read.offset + read.size > lastPage;
  };
  ASSERT_TRUE(std::ranges::any_of(reads, reachesIt));
  const auto before = static_cast<std::ptrdiff_t>(reads.size());
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 18+0");
  fixture.Go(Button::kUp);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_GT(reads.size(), static_cast<std::size_t>(before));
  EXPECT_TRUE(std::none_of(reads.begin() + before, reads.end(), reachesIt));
}

}  // namespace
