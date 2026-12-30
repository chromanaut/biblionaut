#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/input.h"
#include "font_image.h"
#include "layout/reading_choices.h"
#include "reader/book_viewer.h"
#include "test_books.h"
#include "viewer_fixture.h"

// The body class of a book that the book viewer is still importing: when the
// viewer takes it up, and what it lays out by it.

namespace {

using bn::core::Button;
using bn::reader::BookViewer;
using bn::test::viewer::Fixture;
using bn::test::viewer::HeightIn;
using bn::test::viewer::kSans;
using bn::test::viewer::kSerif;

using ImportReach = BookViewer::ImportReach;

const std::string kEpub = "/books/book.epub";
const std::string kSettled = "book: its body serif: the viewer lays its text out by that";

// A paragraph of fifty characters, in no face that the book names.
std::string Fifty() {
  std::string text;
  for (int word = 0; word < 17; ++word) {
    text += word == 0 ? "xx" : " xx";
  }
  return text;
}

// How many such paragraphs hold the text that settles a book's body class.
constexpr std::size_t kEnough = (bn::layout::kBodyClassCharacters / 50) + 1;

std::vector<std::uint8_t> BookWithBodies(const std::array<std::string, 3>& bodies) {
  auto files = bn::test::BookOfChapters(bodies.size(), 1);
  for (std::size_t chapter = 0; chapter < bodies.size(); ++chapter) {
    const std::string name = "OPS/text/c" + std::to_string(chapter) + ".xhtml";
    for (auto& file : files) {
      if (file.name == name) {
        const std::size_t from = file.contents.find("<p>");
        file.contents.replace(from, file.contents.find("</body>") - from, bodies.at(chapter));
      }
    }
  }
  return bn::test::Epub(files);
}

std::string Paragraphs(std::size_t count, bool sans = false) {
  std::string body;
  for (std::size_t i = 0; i < count; ++i) {
    body.append(sans ? "<p style=\"font-family:sans-serif\">" : "<p>").append(Fifty()).append("</p>\n");
  }
  return body;
}

// A book of three documents. Each begins with a paragraph "xx" that the book
// sets in a sans face, and document n then has `rest[n]` paragraphs of fifty
// characters in no named face. So the book's body is serif, and the face of a
// page's first glyph shows whether the viewer laid the page out knowing that.
std::vector<std::uint8_t> BookWithSansOpenings(const std::array<std::size_t, 3>& rest) {
  std::array<std::string, 3> bodies;
  for (std::size_t chapter = 0; chapter < rest.size(); ++chapter) {
    bodies.at(chapter) = "<p style=\"font-family: sans-serif\">xx</p>\n" + Paragraphs(rest.at(chapter));
  }
  return BookWithBodies(bodies);
}

// A viewer on the first page of that book, of which only the first document is
// imported.
void OpenAtTheFirstChapter(Fixture& fixture, const std::array<std::size_t, 3>& rest) {
  fixture.storage.Put(kEpub, BookWithSansOpenings(rest));
  fixture.EpubBook("book", kEpub, rest.size(), 1, {0});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  ASSERT_FALSE(fixture.viewer->Glyphs().empty());
}

// The height of the first glyph of the page shown: that of the serif's letters,
// which the reader reads in, or of the sans's, a pixel taller.
int FirstHeight(const Fixture& fixture) {
  return fixture.viewer->Glyphs().empty() ? 0 : fixture.viewer->Glyphs()[0].height;
}

TEST(BookViewer, LaysAChapterOutByTheBodyClassThatItsImportSettles) {
  Fixture fixture;
  OpenAtTheFirstChapter(fixture, {1, kEnough, 1});
  // Too little text is imported to tell: the sans paragraph is in the reader's
  // face.
  EXPECT_TRUE(fixture.Said("its body undetermined")) << fixture.AllLines();
  EXPECT_EQ(FirstHeight(fixture), HeightIn(kSerif, fixture.viewer->Size()));
  // The second chapter has the text that settles the class, with the third
  // still to import, and its own first page is laid out by it.
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_TRUE(fixture.Said(kSettled)) << fixture.AllLines();
  EXPECT_EQ(FirstHeight(fixture), HeightIn(kSans, fixture.viewer->Size()));
  // So is the page before, when the reader returns to it.
  fixture.Go(Button::kUp);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  EXPECT_EQ(FirstHeight(fixture), HeightIn(kSans, fixture.viewer->Size()));
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
}

TEST(BookViewer, KeepsToTheReadersFaceWhileTheChaptersImportedHoldTooLittleTextToTell) {
  Fixture fixture;
  OpenAtTheFirstChapter(fixture, {1, 3, 1});
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("the viewer lays its text out by that")) << fixture.AllLines();
  EXPECT_EQ(FirstHeight(fixture), HeightIn(kSerif, fixture.viewer->Size()));
}

TEST(BookViewer, TakesUpTheBodyClassThatAnImportAheadSettlesAndLeavesThePageShownAsItIs) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kNextChapter;
  OpenAtTheFirstChapter(fixture, {1, kEnough, 1});
  EXPECT_EQ(FirstHeight(fixture), HeightIn(kSerif, fixture.viewer->Size()));
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
  // The panel and the layout stay as they were until the next turn.
  EXPECT_FALSE(fixture.Said(kSettled)) << fixture.AllLines();
  EXPECT_EQ(fixture.Refreshes().size(), 1U);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(FirstHeight(fixture), HeightIn(kSerif, fixture.viewer->Size()));
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  // The next page is laid out by it, and so is this one once the reader
  // returns to it.
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_TRUE(fixture.Said(kSettled)) << fixture.AllLines();
  EXPECT_EQ(FirstHeight(fixture), HeightIn(kSans, fixture.viewer->Size()));
  fixture.Go(Button::kUp);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  EXPECT_EQ(FirstHeight(fixture), HeightIn(kSans, fixture.viewer->Size()));
}

TEST(BookViewer, LaysOutThePageOfAPressByABodyClassSettledSinceTheLastTurnAtRest) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kNextChapter;
  OpenAtTheFirstChapter(fixture, {1, kEnough, 1});
  // Turns of the loop, with the panel at rest, up to the one in which the
  // import ahead commits the second chapter.
  fixture.clock.now += BookViewer::kImportAheadAfterUs;
  for (int turn = 0; turn < 100000 && fixture.viewer->ChaptersImportedAhead() == 0; ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
  ASSERT_FALSE(fixture.Said(kSettled)) << fixture.AllLines();
  // A press arrives before the viewer has had a turn at rest: the page that it
  // requests is laid out by the class all the same.
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_TRUE(fixture.Said(kSettled)) << fixture.AllLines();
  EXPECT_EQ(FirstHeight(fixture), HeightIn(kSans, fixture.viewer->Size()));
}

TEST(BookViewer, TakesUpTheBodyClassOnATurnAfterAnImportReturnsItsMemory) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.giveUpMemory = true;
  OpenAtTheFirstChapter(fixture, {1, kEnough, 1});
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  // The run imports the rest of the book with the pages' memory on loan, and
  // the viewer waits for a turn even after it has its memory back.
  ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), 2U) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  EXPECT_FALSE(fixture.Said(kSettled)) << fixture.AllLines();
  EXPECT_EQ(fixture.Refreshes().size(), 1U);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_TRUE(fixture.Said(kSettled)) << fixture.AllLines();
  EXPECT_EQ(FirstHeight(fixture), HeightIn(kSans, fixture.viewer->Size()));
  fixture.Go(Button::kUp);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  EXPECT_EQ(FirstHeight(fixture), HeightIn(kSans, fixture.viewer->Size()));
}

// Different letter widths break the lines at different words. Chapter two
// makes the book's body sans, so the first chapter switches faces too.
const std::string kChanged = "book: its body sans: the viewer lays its text out by that";

void OpenWithPageCounts(Fixture& fixture, const std::string& first = Paragraphs(30), std::size_t last = 1,
                        std::uint16_t advance = 100) {
  fixture.drawAhead = true;
  fixture.pageChrome = true;
  auto faces = bn::test::viewer::TestFaces();
  for (auto& face : faces) {
    if (face.role == kSans) {
      face.glyphs['x'].advance = advance;
    }
  }
  fixture.image = bn::test::WithLines(bn::test::FontImageBytes(faces), {}, 1);
  fixture.storage.Put(kEpub, BookWithBodies({first, Paragraphs(150, true), Paragraphs(last)}));
  fixture.EpubBook("book", kEpub, 3, 1, {0});
  fixture.StartAgain();
}

TEST(BookViewer, ChangesBodyClassOnlyWhereTheNextPageStartsABlockAndReusesItsSavedCount) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kNextChapter;
  OpenWithPageCounts(fixture);
  for (int pass = 0; pass < 2; ++pass) {
    if (pass != 0) {
      // Start with just chapter one again, keeping both saved counts.
      fixture.Stop();
      fixture.EpubBook("book", kEpub, 3, 1, {0});
      fixture.StartAgain();
      ASSERT_TRUE(fixture.Said("restored 19 pages")) << fixture.AllLines();
    }
    const auto split = fixture.viewer->Next();
    ASSERT_NE(split.into, 0U);
    fixture.Wait(BookViewer::kImportAheadAfterUs);
    ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U);
    fixture.Go(Button::kDown);
    EXPECT_EQ(fixture.viewer->First(), split) << fixture.AllLines();
    EXPECT_TRUE(fixture.Said("(drawn ahead in ")) << fixture.AllLines();
    EXPECT_FALSE(fixture.Said(kChanged));
    EXPECT_FALSE(fixture.Said("26 pages"));
    const auto boundary = fixture.viewer->Next();
    ASSERT_EQ(boundary.into, 0U) << fixture.AllLines();
    fixture.Go(Button::kDown);
    EXPECT_EQ(fixture.viewer->First(), boundary);
    EXPECT_TRUE(fixture.Said(kChanged)) << fixture.AllLines();
    EXPECT_TRUE(fixture.Said(pass == 0 ? "26 pages, counted" : "restored 26 pages")) << fixture.AllLines();
    EXPECT_FALSE(fixture.Said("page boundaries changed"));
    if (pass != 0) {
      EXPECT_FALSE(fixture.Said("pages, counted"));
    }
  }
}

TEST(BookViewer, ChangesBodyClassOnUpAtABlockBoundaryWithoutReplayingTheOldPage) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kNextChapter;
  OpenWithPageCounts(fixture);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  const auto boundary = fixture.viewer->First();
  ASSERT_EQ(boundary.into, 0U);
  fixture.Go(Button::kDown);
  const auto split = fixture.viewer->First();
  ASSERT_NE(split.into, 0U);
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->Next(), split);
  EXPECT_EQ(fixture.viewer->First(), boundary);
  EXPECT_FALSE(fixture.Said(kChanged));
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->Next(), boundary);
  EXPECT_TRUE(fixture.Said(kChanged)) << fixture.AllLines();
}

TEST(BookViewer, FillsThePageBeforeAnewAfterDownHasChangedTheBodyClass) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kNextChapter;
  OpenWithPageCounts(fixture);
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U);
  // The second page begins inside a block, in the old faces, and ends where a
  // block does. Down from it changes the class.
  fixture.Go(Button::kDown);
  ASSERT_NE(fixture.viewer->First().into, 0U);
  const auto boundary = fixture.viewer->Next();
  ASSERT_EQ(boundary.into, 0U) << fixture.AllLines();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->First(), boundary);
  ASSERT_TRUE(fixture.Said(kChanged)) << fixture.AllLines();
  // The second page as the viewer remembers it would end elsewhere in the new
  // faces. Up shows the page that holds the line above the page shown: it ends
  // where that page begins, or further on where the counted pages do.
  fixture.sink.received.clear();
  fixture.Go(Button::kUp);
  EXPECT_LT(fixture.viewer->First(), boundary) << fixture.AllLines();
  EXPECT_GE(fixture.viewer->Next(), boundary) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("(as it was shown)")) << fixture.AllLines();
}

TEST(BookViewer, RetriesInTheOldBodyClassWhenTheNewFacesFitTheWholeTableRow) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kNextChapter;
  // The row is too tall for one page in the original faces, and its first page
  // ends between two paragraphs, since each stays whole. With the narrower
  // letters it fits, so the pager keeps all four blocks together.
  std::string first = "<table><tr><td>";
  for (int i = 0; i < 4; ++i) {
    first += "<p style=\"page-break-inside:avoid\">xx xx xx xx xx xx</p>";
  }
  first += "</td></tr></table><p style=\"page-break-before:always\">xx</p>";
  OpenWithPageCounts(fixture, first, 1, 18);
  const auto middle = fixture.viewer->Next();
  ASSERT_EQ(middle.block, 2U);
  ASSERT_EQ(middle.into, 0U);
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->First(), middle);
  EXPECT_FALSE(fixture.Said(kChanged)) << fixture.AllLines();
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->Next(), middle);
  EXPECT_FALSE(fixture.Said(kChanged)) << fixture.AllLines();
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 4+0");
  EXPECT_TRUE(fixture.Said(kChanged)) << fixture.AllLines();
}

TEST(BookViewer, KeepsTheDisplayedBodyClassWhenTheTurnLeadsNowhereOrIsReversed) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kNextChapter;
  OpenWithPageCounts(fixture);
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  fixture.Go(Button::kUp);
  ASSERT_FALSE(fixture.Said(kChanged)) << fixture.AllLines();
  fixture.Go(Button::kDown);
  const auto first = fixture.viewer->First();
  const auto boundary = fixture.viewer->Next();
  ASSERT_NE(first.into, 0U);
  ASSERT_EQ(boundary.into, 0U);
  // Reverse after the viewer has laid out and drawn the new page, but
  // before the panel can show it.
  fixture.Press(Button::kDown);
  fixture.TickUntilWritten();
  fixture.Go(Button::kUp);
  ASSERT_TRUE(fixture.Said("abandons the pending page")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->First(), first);
  EXPECT_EQ(fixture.viewer->Next(), boundary);
  EXPECT_FALSE(fixture.Said("page boundaries changed"));
  EXPECT_FALSE(fixture.Said("26 pages, counted"));
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->First(), boundary);
  EXPECT_TRUE(fixture.Said("26 pages, counted")) << fixture.AllLines();
}

TEST(BookViewer, TakesThePendingBodyClassWhenTheReaderChangesSize) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kNextChapter;
  OpenWithPageCounts(fixture);
  fixture.Go(Button::kDown);
  ASSERT_NE(fixture.viewer->First().into, 0U);
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  ASSERT_FALSE(fixture.Said(kChanged));
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  EXPECT_TRUE(fixture.Said(kChanged)) << fixture.AllLines();
}

TEST(BookViewer, KeepsTheCountWhenImportsChangeTheBodyClassAndChangeItBack) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  OpenWithPageCounts(fixture, Paragraphs(kEnough), kEnough);
  ASSERT_TRUE(fixture.Said("pages, counted"));
  fixture.sink.received.clear();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), 2U);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  EXPECT_FALSE(fixture.Said("the viewer lays its text out by that")) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("pages, counted"));
  EXPECT_FALSE(fixture.Said("restored"));
}

TEST(BookViewer, FillsSparsePageNumbersOnlyFromPagesInTheNewBodyClass) {
  Fixture fixture;
  fixture.clock.step = 1;
  fixture.importAhead = ImportReach::kNextChapter;
  std::string first = Paragraphs(1);
  for (int i = 0; i < 1050; ++i) {
    first += "<p style=\"page-break-before:always\">xx xx</p>\n";
  }
  OpenWithPageCounts(fixture, first, 1, 160);
  ASSERT_TRUE(fixture.Said("1051 pages, counted")) << fixture.AllLines();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  // The opening paragraph takes two pages in the new faces. The old first
  // page would put the next block at page two instead of page three.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 1+0");
  EXPECT_TRUE(fixture.Said("1052 pages, counted")) << fixture.AllLines();
  fixture.StartAgain();
  EXPECT_TRUE(fixture.Said("restored 1052 pages")) << fixture.AllLines();
}

}  // namespace
