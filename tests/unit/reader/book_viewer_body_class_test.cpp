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

// The body class of a book that the viewer is still importing: when the viewer
// applies it, and which pages it lays out with it.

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

// Returns a paragraph of fifty characters that names no typeface.
std::string Fifty() {
  std::string text;
  for (int word = 0; word < 17; ++word) {
    text += word == 0 ? "xx" : " xx";
  }
  return text;
}

// How many such paragraphs have enough text to determine a book's body class.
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

// Returns a book of three documents. Each begins with a paragraph "xx" in a
// sans, and document n then has `rest[n]` paragraphs of fifty characters that
// name no typeface. So the body class is serif. The face of a page's first
// glyph shows whether the viewer used that class for the page.
std::vector<std::uint8_t> BookWithSansOpenings(const std::array<std::size_t, 3>& rest) {
  std::array<std::string, 3> bodies;
  for (std::size_t chapter = 0; chapter < rest.size(); ++chapter) {
    bodies.at(chapter) = "<p style=\"font-family: sans-serif\">xx</p>\n" + Paragraphs(rest.at(chapter));
  }
  return BookWithBodies(bodies);
}

// Opens that book at its first page, with only the first document imported.
void OpenAtTheFirstChapter(Fixture& fixture, const std::array<std::size_t, 3>& rest) {
  fixture.storage.Put(kEpub, BookWithSansOpenings(rest));
  fixture.EpubBook("book", kEpub, rest.size(), 1, {0});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  ASSERT_FALSE(fixture.viewer->Glyphs().empty());
}

// Returns the height of the first glyph on the page shown. It is the height of
// the serif, the reader's typeface, or of the sans, which is a pixel taller.
int FirstHeight(const Fixture& fixture) {
  return fixture.viewer->Glyphs().empty() ? 0 : fixture.viewer->Glyphs()[0].height;
}

TEST(BookViewer, LaysAChapterOutByTheBodyClassThatItsImportSettles) {
  Fixture fixture;
  OpenAtTheFirstChapter(fixture, {1, kEnough, 1});
  // The imported text is too short to determine the class, so the viewer sets
  // the sans paragraph in the reader's typeface.
  EXPECT_TRUE(fixture.Said("its body undetermined")) << fixture.AllLines();
  EXPECT_EQ(FirstHeight(fixture), HeightIn(kSerif, fixture.viewer->Size()));
  // The second chapter has enough text to determine the class, although the
  // third is not imported. The viewer lays out the second chapter's first page
  // with that class.
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_TRUE(fixture.Said(kSettled)) << fixture.AllLines();
  EXPECT_EQ(FirstHeight(fixture), HeightIn(kSans, fixture.viewer->Size()));
  // Up lays out the first chapter's page with the class too.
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
  // The viewer changes nothing until the next page turn.
  EXPECT_FALSE(fixture.Said(kSettled)) << fixture.AllLines();
  EXPECT_EQ(fixture.Refreshes().size(), 1U);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(FirstHeight(fixture), HeightIn(kSerif, fixture.viewer->Size()));
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  // The viewer lays out the next page with the class, and also this page when
  // the reader returns to it.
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
  // Runs the loop, with the panel at rest, until the import ahead commits the
  // second chapter.
  fixture.clock.now += BookViewer::kImportAheadAfterUs;
  for (int turn = 0; turn < 100000 && fixture.viewer->ChaptersImportedAhead() == 0; ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
  ASSERT_FALSE(fixture.Said(kSettled)) << fixture.AllLines();
  // The press comes before the viewer has had another turn at rest. The viewer
  // still uses the class for the requested page.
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
  // The run imports the rest of the book in the memory of the pages. After the
  // viewer gets the memory back, it still waits for a page turn.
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

// The sans gets letters of another width, so that it breaks lines at other
// words. Chapter 2 makes the book's body class sans, which also changes the
// face of chapter 1.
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
      // Start again with only chapter 1 imported. Both saved counts stay on the
      // card.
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
  OpenWithPageCounts(fixture);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  const auto boundary = fixture.viewer->First();
  ASSERT_EQ(boundary.into, 0U);
  fixture.Go(Button::kDown);
  const auto split = fixture.viewer->First();
  ASSERT_NE(split.into, 0U);
  // The import that determines the body class begins only now.
  fixture.viewer->ImportAhead(ImportReach::kNextChapter);
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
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
  // The second page begins inside a block, in the old faces, and ends at the
  // end of a block. Down from it changes the class.
  fixture.Go(Button::kDown);
  ASSERT_NE(fixture.viewer->First().into, 0U);
  const auto boundary = fixture.viewer->Next();
  ASSERT_EQ(boundary.into, 0U) << fixture.AllLines();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->First(), boundary);
  ASSERT_TRUE(fixture.Said(kChanged)) << fixture.AllLines();
  // In the new faces, the remembered second page would end elsewhere. So Up
  // shows the page that holds the line above the page shown. That page ends
  // where the page shown begins, or later if it is a counted page.
  fixture.sink.received.clear();
  fixture.Go(Button::kUp);
  EXPECT_LT(fixture.viewer->First(), boundary) << fixture.AllLines();
  EXPECT_GE(fixture.viewer->Next(), boundary) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("(as it was shown)")) << fixture.AllLines();
}

TEST(BookViewer, RetriesInTheOldBodyClassWhenTheNewFacesFitTheWholeTableRow) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kNextChapter;
  // In the original faces, the row is too tall for one page. Its first page
  // ends between two paragraphs, because each paragraph stays whole. In the
  // narrower letters the row fits, so the pager keeps all four blocks together.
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
  // Up comes after the viewer has laid out and drawn the new page, but before
  // the panel can show it.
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
  // In the new faces, the opening paragraph fills two pages. If the viewer kept
  // the old first page, the next block would be on page 2 instead of page 3.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 1+0");
  EXPECT_TRUE(fixture.Said("1052 pages, counted")) << fixture.AllLines();
  fixture.StartAgain();
  EXPECT_TRUE(fixture.Said("restored 1052 pages")) << fixture.AllLines();
}

}  // namespace
