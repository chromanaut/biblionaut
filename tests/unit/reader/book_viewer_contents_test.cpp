#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "bundle_builder.h"
#include "core/input.h"
#include "epub/book_bundle.h"
#include "epub/bundle.h"
#include "reader/book_viewer.h"
#include "storage_fakes.h"
#include "test_books.h"
#include "viewer_fixture.h"

// The book's table of contents in the viewer's menu, and the pages to which its
// entries lead.

namespace {

using bn::core::Button;
using bn::epub::ChapterState;
using bn::reader::BookViewer;
using bn::test::BookChapter;
using bn::test::BookContentsEntry;
using bn::test::BookFile;
using bn::test::BookPiece;
using bn::test::viewer::Fixture;
using bn::test::viewer::ImageWithDigits;
using bn::test::viewer::LongChapter;
using bn::test::viewer::Short;

// Returns the contents of a book of four chapters. The first two chapters have
// an entry at their start, and the first also has a nested entry at the id
// "part" in its thirteenth paragraph. Then comes an entry that leads to no page
// and has none under it. Last is a heading without a page, with the third
// chapter's entry under it.
std::vector<BookContentsEntry> SomeContents() {
  return {{.depth = 0, .document = 0, .id = "", .label = "one"},
          {.depth = 1, .document = 0, .id = "part", .label = "one and a part"},
          {.depth = 0, .document = 1, .id = "", .label = "two"},
          {.depth = 0, .document = bn::epub::kBundleNoChapter, .id = "", .label = "nowhere"},
          {.depth = 0, .document = bn::epub::kBundleNoChapter, .id = "", .label = "heading"},
          {.depth = 1, .document = 2, .id = "", .label = "three"}};
}

// Returns a chapter as in Short(), with the id "part" in its thirteenth
// paragraph.
BookChapter ShortWithAPart(std::size_t count) {
  BookChapter chapter = Short(count);
  std::vector<BookPiece>& pieces = chapter.blocks[12].pieces;
  pieces.insert(pieces.begin(), bn::test::BookAnchor("part"));
  return chapter;
}

// Gives `id` to a paragraph of an EPUB's document. Of the paragraphs before it,
// `before` have no id.
void AddId(BookFile& document, int before, const std::string& id) {
  std::size_t at = document.contents.find("<p>");
  for (int paragraph = 0; paragraph < before; ++paragraph) {
    at = document.contents.find("<p>", at + 1);
  }
  ASSERT_NE(at, std::string::npos);
  document.contents.replace(at, 3, "<p id=\"" + id + "\">");
}

// Writes the book of SomeContents(). Its pages hold nine paragraphs.
void BookWithContents(Fixture& fixture) {
  fixture.Book("book", {ShortWithAPart(40), Short(20), Short(20), Short(20)}, 700, {}, {},
               {.title = "", .contents = SomeContents()});
}

TEST(BookViewer, ShowsThePageWhereAnEntryOfTheContentsBegins) {
  Fixture fixture;
  BookWithContents(fixture);
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Contents", "two"})) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_TRUE(fixture.Said("book: menu: Contents, 6 items, the mark on 1")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: entry 3 of the contents: chapter 2")) << fixture.AllLines();
  // An entry at an id: the page begins with the line of the id.
  ASSERT_TRUE(fixture.Choose({"Contents", "one and"})) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 12+0");
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 21+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 12+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 3+0");
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 3+0");
}

TEST(BookViewer, ShowsTheFirstPageUnderAHeadingAndStaysOnAnEntryThatLeadsNowhere) {
  Fixture fixture;
  BookWithContents(fixture);
  fixture.Start();
  fixture.Settle();
  const std::size_t shown = fixture.viewer->Shown();
  ASSERT_TRUE(fixture.Choose({"Contents", "nowhere"}, true)) << fixture.AllLines();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Contents");
  EXPECT_TRUE(fixture.Said("book: entry 4 of the contents: it leads to no chapter")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), shown);
  fixture.Go(Button::kBack);
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  ASSERT_TRUE(fixture.Choose({"Contents", "heading"})) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
}

TEST(BookViewer, OpensTheContentsAtTheEntryOfThePageShown) {
  // With the lines above and below a page, the mark is on the entry that
  // titles the page. Without them, it is on the one nearest to the start of
  // the page's chapter.
  for (const bool chrome : {true, false}) {
    Fixture fixture;
    fixture.pageChrome = chrome;
    fixture.image = ImageWithDigits();
    fixture.drawAhead = true;
    BookWithContents(fixture);
    fixture.Start();
    fixture.Settle();
    const auto mark = [&fixture] {
      EXPECT_TRUE(fixture.Choose({"Contents"}, true)) << fixture.AllLines();
      EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Contents");
      const std::size_t at = fixture.viewer->TheMenu().Mark();
      fixture.Go(Button::kBack);
      fixture.Go(Button::kBack);
      return at;
    };
    EXPECT_EQ(mark(), 0U) << chrome;
    // The mark follows the page shown after the part begins, and then on the
    // page before it. The viewer has drawn another page ahead each time, which
    // can have another title.
    fixture.Go(Button::kDown);
    fixture.Go(Button::kDown);
    ASSERT_GT(fixture.viewer->First().block, 12U);
    EXPECT_EQ(mark(), chrome ? 1U : 0U) << chrome;
    fixture.Go(Button::kUp);
    ASSERT_LT(fixture.viewer->First().block, 12U);
    EXPECT_EQ(mark(), 0U) << chrome;
    // The fourth chapter has no entry of its own, so the mark is on the last
    // entry before it.
    for (int chapter = 0; chapter < 3; ++chapter) {
      fixture.Go(Button::kRight);
    }
    ASSERT_EQ(fixture.Where(), "chapter 4 at 0+0");
    EXPECT_EQ(mark(), 5U) << chrome;
  }
}

TEST(BookViewer, TellsTheLibraryWhichPartOfTheBookThePageShownIsIn) {
  // With the lines above and below a page, the viewer knows which entry of the
  // contents titles the page. Without them, it does not.
  for (const bool chrome : {true, false}) {
    Fixture fixture;
    fixture.pageChrome = chrome;
    fixture.image = ImageWithDigits();
    fixture.drawAhead = true;
    BookWithContents(fixture);
    fixture.Start();
    fixture.Settle();
    const auto part = [&fixture] {
      EXPECT_TRUE(fixture.Choose({"Library"}, true)) << fixture.AllLines();
      if (fixture.switcher->Library() == nullptr) {
        return std::string("no library");
      }
      std::string shown = fixture.switcher->Library()->List().Source().MenuTextAt(0, 0).third;
      fixture.Go(Button::kBack);
      return shown;
    };
    EXPECT_EQ(part(), chrome ? "one" : "");
    // The viewer has drawn the next page ahead, which has another title.
    fixture.Go(Button::kDown);
    ASSERT_LT(fixture.viewer->First().block, 12U);
    EXPECT_EQ(part(), chrome ? "one" : "");
    fixture.Go(Button::kDown);
    ASSERT_GT(fixture.viewer->First().block, 12U);
    EXPECT_EQ(part(), chrome ? "one and a part" : "");
    // The fourth chapter has no entry of its own, so the last entry before it
    // titles the page.
    for (int chapter = 0; chapter < 3; ++chapter) {
      fixture.Go(Button::kRight);
    }
    ASSERT_EQ(fixture.Where(), "chapter 4 at 0+0");
    EXPECT_EQ(part(), chrome ? "three" : "");
  }
}

TEST(BookViewer, TellsTheLibraryThePartShownFromTheEndOfTheBookToo) {
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.image = ImageWithDigits();
  fixture.drawAhead = true;
  BookWithContents(fixture);
  fixture.Start();
  fixture.Settle();
  for (int chapter = 0; chapter < 3; ++chapter) {
    fixture.Go(Button::kRight);
  }
  ASSERT_EQ(fixture.Where(), "chapter 4 at 0+0");
  // The menu has not been open yet, so the viewer has not read the contents.
  fixture.Go(Button::kRight);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  fixture.Go(Button::kConfirm);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(fixture.switcher->Library()->List().Source().MenuTextAt(0, 0).third, "three");
}

TEST(BookViewer, HasNoContentsInTheMenuOfABookWithoutThem) {
  Fixture fixture;
  fixture.Book("book", {Short(20)});
  fixture.Start();
  fixture.Settle();
  EXPECT_FALSE(fixture.Choose({"Contents"}, true));
  EXPECT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->ShownMenuCount(), 4U);
}

TEST(BookViewer, GoesToAnEntryOfTheContentsAtATap) {
  Fixture fixture;
  BookWithContents(fixture);
  fixture.Start();
  fixture.Settle();
  fixture.SwipeDown();
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  fixture.TouchItem(0);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Contents");
  fixture.TouchItem(2);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
}

TEST(BookViewer, SwipesTurnContentsPagesWithoutChoosingAnEntry) {
  using enum bn::core::InputEventKind;
  Fixture fixture;
  fixture.buttonRow = false;
  std::vector<BookContentsEntry> contents;
  contents.reserve(40);
  for (int i = 0; i < 40; ++i) {
    contents.push_back({.depth = 0, .document = 1, .id = "", .label = "entry " + std::to_string(i)});
  }
  fixture.Book("book", {Short(20), Short(20)}, 700, {}, {}, {.title = "", .contents = contents});
  fixture.Start();
  fixture.Settle();
  fixture.SwipeDown();
  fixture.Settle();
  fixture.TouchItem(0);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Contents");
  const auto& spots = fixture.viewer->ShownMenuSpots();
  ASSERT_TRUE(spots.parts.Has(bn::ui::PartSpots::Part::kLater));
  const auto next = spots.after;

  // On the first page of the list, a swipe down does nothing, even if it begins
  // on a row.
  fixture.Touch(500, 300);
  fixture.Touch(500, 600, kTouchLift);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(spots.first, 0U);

  // A move turns the page before the finger lifts. Further movement does not
  // turn it again.
  fixture.Touch(500, 600);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  fixture.Touch(520, 500, kTouchMove);
  fixture.Settle();
  ASSERT_EQ(spots.first, next);
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), next);
  fixture.Touch(530, 200, kTouchMove);
  fixture.Touch(530, 200, kTouchLift);
  fixture.Settle();
  EXPECT_EQ(spots.first, next);
  EXPECT_TRUE(fixture.Said("book: a swipe up from 500/600 in the menu: next items"));

  // A swipe can also become long enough only when the finger lifts.
  fixture.Touch(500, 200);
  fixture.Touch(500, 500, kTouchLift);
  // A second touch cannot choose an entry before the panel shows the earlier
  // entries.
  fixture.Touch(500, 300);
  fixture.Touch(500, 300, kTouchLift);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(spots.first, 0U);
  EXPECT_TRUE(fixture.Said("book: a swipe down from 500/200 in the menu: previous items"));
  fixture.Touch(900, 990);
  fixture.Touch(900, 990, kTouchLift);
  fixture.Settle();
  ASSERT_EQ(spots.first, next);
  fixture.Touch(500, 300);
  fixture.Touch(500, 0, kTouchCancel);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  fixture.Touch(500, 300);
  fixture.Touch(500, 301, kTouchLift);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
}

TEST(BookViewer, SkipsTenPagesOfTheContentsWhileRightIsHeldButOnlyOneChapterOnAPage) {
  using enum bn::core::InputEventKind;
  Fixture fixture;
  std::vector<BookContentsEntry> contents;
  contents.reserve(400);
  for (int i = 0; i < 400; ++i) {
    contents.push_back({.depth = 0, .document = 1, .id = "", .label = "entry " + std::to_string(i)});
  }
  fixture.Book("book", {Short(20), Short(20), Short(20)}, 700, {}, {}, {.title = "", .contents = contents});
  fixture.Start();
  fixture.Settle();
  const auto hold = [&fixture](Button button) {
    fixture.Send(button, kPress);
    fixture.Settle();
    fixture.Send(button, kHold);
    fixture.Settle();
    fixture.Send(button, kRelease);
    fixture.Settle();
  };
  hold(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  hold(Button::kLeft);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");

  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Contents");
  ASSERT_GT(fixture.viewer->TheMenu().ShownPage().pages, 20U);
  const std::size_t rows = fixture.viewer->TheMenu().ShownPage().count;
  hold(Button::kRight);
  EXPECT_EQ(fixture.viewer->TheMenu().ShownPage().number, 10U);
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 10 * rows);
  hold(Button::kLeft);
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 0U);

  // Both the press and its hold wait in the queue while the panel refreshes.
  fixture.Send(Button::kRight, kPress);
  fixture.Send(Button::kRight, kHold);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 10 * rows);

  // Confirm comes between the press of Right and its hold, which cancels the
  // hold. The hold must not act on the page that Confirm shows either.
  fixture.Send(Button::kRight, kPress);
  fixture.Send(Button::kConfirm, kPress);
  fixture.Send(Button::kRight, kHold);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
}

TEST(BookViewer, SkipsTenPagesOfTheContentsWhileDownIsHeldOnADeviceWithoutARowOfButtons) {
  Fixture fixture;
  fixture.buttonRow = false;
  std::vector<BookContentsEntry> contents;
  contents.reserve(400);
  for (int i = 0; i < 400; ++i) {
    contents.push_back({.depth = 0, .document = 1, .id = "", .label = "entry " + std::to_string(i)});
  }
  fixture.Book("book", {Short(20), Short(20)}, 700, {}, {}, {.title = "", .contents = contents});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Contents"}, true)) << fixture.AllLines();
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Contents");
  ASSERT_GT(fixture.viewer->TheMenu().ShownPage().pages, 20U);
  fixture.Hold(Button::kDown);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->TheMenu().ShownPage().number, 10U);
  fixture.Hold(Button::kUp);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->TheMenu().ShownPage().number, 0U);
}

TEST(BookViewer, ReadsTheContentsWhileThePanelShowsTheMenuAndTakesNoPressBefore) {
  // The list has more entries than the viewer can read during the refresh that
  // shows the menu, because each turn does only one step. The presses that open
  // Contents and choose its first entry wait.
  Fixture fixture;
  std::vector<BookContentsEntry> contents;
  contents.reserve(5000);
  for (std::size_t i = 0; i < 5000; ++i) {
    contents.push_back({.depth = 0, .document = 1, .id = "", .label = "entry " + std::to_string(i)});
  }
  fixture.Book("book", {Short(20), Short(20)}, 700, {}, {}, {.title = "", .contents = contents});
  fixture.Start();
  fixture.Settle();
  fixture.clock.step = 30000;
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kConfirm);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_TRUE(fixture.Said("book: entry 1 of the contents: chapter 2")) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
}

TEST(BookViewer, HasReadTheContentsByTheEndOfTheRefreshThatShowsTheMenu) {
  // Each turn reads 16 of the 500 entries. The panel is busy for more turns
  // than all the entries need.
  Fixture fixture;
  const std::vector<BookContentsEntry> contents(500, {.depth = 0, .document = 1, .id = "", .label = "entry"});
  fixture.Book("book", {Short(20), Short(20)}, 700, {}, {}, {.title = "", .contents = contents});
  fixture.Start();
  fixture.Settle();
  fixture.clock.step = 30000;
  fixture.Press(Button::kConfirm);
  fixture.TickUntilRefreshing();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_TRUE(fixture.viewer->WorkWaiting());
  fixture.TickWhileBusy();
  ASSERT_TRUE(fixture.display.busy);
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
}

TEST(BookViewer, GoesToAnEntryOfTheContentsInTheSizeChosenInTheSameMenu) {
  Fixture fixture;
  BookWithContents(fixture);
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.ChooseText("Size", "Small", true));
  ASSERT_EQ(fixture.viewer->Size(), 20);
  while (fixture.viewer->ShownMenuTitle() != "Menu") {
    fixture.Go(Button::kBack);
  }
  for (const std::string wanted : {"Contents", "one and"}) {
    for (std::size_t tries = 0; tries < fixture.viewer->ShownMenuCount() &&
                                !fixture.viewer->ShownMenuLabel(fixture.viewer->TheMenu().Mark()).starts_with(wanted);
         ++tries) {
      fixture.Go(Button::kDown);
    }
    fixture.Go(Button::kConfirm);
  }
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 12+0");
  EXPECT_GT(fixture.viewer->Lines().size(), 9U);
}

TEST(BookViewer, ImportsTheChapterOfAChosenEntryAndFindsItsIdThere) {
  // The book has three chapters. Its only entry points to an id on the
  // thirty-first paragraph of the second chapter. Only the first chapter is
  // imported.
  std::vector<BookFile> files = bn::test::BookOfChapters(3, 60);
  bn::test::AddContents(files, {{.label = "a part", .target = "text/c1.xhtml#part"}});
  const auto chapter = std::ranges::find(files, "OPS/text/c1.xhtml", &BookFile::name);
  ASSERT_NE(chapter, files.end());
  AddId(*chapter, 30, "part");
  Fixture fixture;
  fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 3, 60, {0});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
  ASSERT_TRUE(fixture.Choose({"Contents", "a part"})) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 30+0") << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kNotImported);
  const auto hints = Fixture::BundleOf("book") + ".toc";
  ASSERT_EQ(fixture.storage.Contents(hints).size(), 512U);
  for (const bool damaged : {false, true}) {
    if (damaged) {
      fixture.storage.entries.at(hints).data[17] ^= 1U;
    }
    fixture.StartAgain();
    fixture.storage.reads.clear();
    ASSERT_TRUE(fixture.Choose({"Contents", "a part"}));
    EXPECT_EQ(fixture.Where(), "chapter 2 at 30+0");
    EXPECT_TRUE(std::ranges::any_of(fixture.storage.reads, [&](const auto& r) { return r.path == hints; }));
  }
}

TEST(BookViewer, ShowsTheEntryChosenInALongChapterBeforeItHasImportedAllOfIt) {
  // The id is near the chapter's beginning, or past its middle. For the later
  // one, the viewer imports the whole chapter at once.
  for (const int before : {30, 2500}) {
    std::vector<BookFile> files = bn::test::BookOfChapters(2, 4000, "xx xx xx xx");
    bn::test::AddContents(files, {{.label = "a part", .target = "text/c1.xhtml#part"},
                                  {.label = "a later part", .target = "text/c1.xhtml#later"}});
    const auto chapter = std::ranges::find(files, "OPS/text/c1.xhtml", &BookFile::name);
    ASSERT_NE(chapter, files.end());
    // Add the later id first, because AddId() counts only paragraphs without an
    // id.
    AddId(*chapter, 3800, "later");
    AddId(*chapter, before, "part");
    Fixture fixture;
    fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
    fixture.EpubBook("book", "/books/book.epub", 2, 4000, {0});
    fixture.Start();
    fixture.Settle();
    ASSERT_TRUE(fixture.Choose({"Contents", "a part"})) << fixture.AllLines();
    EXPECT_EQ(fixture.Where(), "chapter 2 at " + std::to_string(before) + "+0") << fixture.AllLines();
    EXPECT_EQ(fixture.StateOf("book", 1), before == 30 ? ChapterState::kStarted : ChapterState::kWhole);
    // An entry near the end needs the whole chapter.
    ASSERT_TRUE(fixture.Choose({"Contents", "a later part"})) << fixture.AllLines();
    EXPECT_EQ(fixture.Where(), "chapter 2 at 3800+0") << fixture.AllLines();
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
    EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  }
}

TEST(BookViewer, TitlesThePagesAfterAChaptersStartOnceItHasImportedTheRest) {
  // Neither id is in the start of the chapter, so the pages of the start have
  // no title. The titles differ in length, so the number of glyphs below a page
  // shows which title it has.
  constexpr int kFootTop = 400 - bn::test::viewer::kMargin - 24 + 17 - 10;
  std::vector<BookFile> files = bn::test::BookOfChapters(1, 4000, "xx xx xx xx");
  bn::test::AddContents(
      files, {{.label = "ab", .target = "text/c0.xhtml#part"}, {.label = "abcd", .target = "text/c0.xhtml#later"}});
  const auto chapter = std::ranges::find(files, "OPS/text/c0.xhtml", &BookFile::name);
  ASSERT_NE(chapter, files.end());
  AddId(*chapter, 3800, "later");
  AddId(*chapter, 1000, "part");
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.image = bn::test::viewer::ImageWithDigits();
  fixture.importAhead = bn::reader::BookViewer::ImportReach::kRestOfBook;
  fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
  fixture.EpubBook("book", "/books/book.epub", 1, 4000, {});
  fixture.Start();
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.StateOf("book", 0), ChapterState::kStarted);
  EXPECT_EQ(fixture.LeftsAt(kFootTop, 160).size(), 0U);
  fixture.Settle();
  ASSERT_EQ(fixture.StateOf("book", 0), ChapterState::kWhole);
  ASSERT_TRUE(fixture.Choose({"Contents", "ab"})) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 1000+0") << fixture.AllLines();
  EXPECT_EQ(fixture.LeftsAt(kFootTop, 160).size(), 2U);
}

TEST(BookViewer, GoesToThePlaceSavedForTheEntryChosenAndNotForTheOneBesideIt) {
  // Two entries point to ids in the second chapter. The import of that chapter
  // saves both places in the same sector.
  std::vector<BookFile> files = bn::test::BookOfChapters(2, 60);
  bn::test::AddContents(files, {{.label = "a part", .target = "text/c1.xhtml#part"},
                                {.label = "the end", .target = "text/c1.xhtml#end"}});
  const auto chapter = std::ranges::find(files, "OPS/text/c1.xhtml", &BookFile::name);
  ASSERT_NE(chapter, files.end());
  AddId(*chapter, 50, "end");
  AddId(*chapter, 30, "part");
  Fixture fixture;
  fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 2, 60, {0});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Contents", "a part"})) << fixture.AllLines();
  ASSERT_EQ(fixture.storage.Contents(Fixture::BundleOf("book") + ".toc").size(), 512U);
  fixture.StartAgain();
  ASSERT_TRUE(fixture.Choose({"Contents", "the end"})) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 50+0") << fixture.AllLines();
  ASSERT_TRUE(fixture.Choose({"Contents", "a part"})) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 30+0") << fixture.AllLines();
}

TEST(BookViewer, ShowsThePageAgainWhereAChosenEntrysChapterHasNothingToShow) {
  // The last chapter is empty. The panel already shows the menu, so the viewer
  // shows the previous page again, in the new size if the menu changed the size
  // first. The page begins 30 characters into the third paragraph. In the new
  // size, a line holds 20 characters, so that place is on the paragraph's
  // second line, and the page begins with that line.
  constexpr int kPagesDown = 7;
  for (const bool resized : {false, true}) {
    Fixture fixture;
    fixture.Book("book", {LongChapter(), BookChapter{}}, 700, {}, {},
                 {.title = "", .contents = {{.depth = 0, .document = 1, .id = "", .label = "empty"}}});
    fixture.Start();
    fixture.Settle();
    for (int page = 0; page < kPagesDown; ++page) {
      fixture.Go(Button::kDown);
    }
    const std::string where = fixture.Where();
    ASSERT_EQ(where, "chapter 1 at 2+30");
    const std::size_t shown = fixture.viewer->Shown();
    if (resized) {
      ASSERT_TRUE(fixture.ChooseText("Size", "Small", true));
      while (fixture.viewer->ShownMenuTitle() != "Menu") {
        fixture.Go(Button::kBack);
      }
      // The mark is on Text, and Contents is above it.
      fixture.Go(Button::kUp);
      fixture.Go(Button::kConfirm);
      fixture.Go(Button::kConfirm);
    } else {
      ASSERT_TRUE(fixture.Choose({"Contents", "empty"}));
    }
    EXPECT_TRUE(fixture.Said("book: nothing after chapter 1 to show")) << fixture.AllLines();
    EXPECT_FALSE(fixture.viewer->MenuOpen());
    EXPECT_EQ(fixture.viewer->Shown(), shown + 1);
    EXPECT_FALSE(fixture.viewer->Glyphs().empty());
    if (resized) {
      // The viewer shows the same page as after any other change of size.
      Fixture reference;
      reference.Book("book", {LongChapter(), BookChapter{}});
      reference.Start();
      reference.Settle();
      for (int page = 0; page < kPagesDown; ++page) {
        reference.Go(Button::kDown);
      }
      ASSERT_TRUE(reference.ChooseText("Size", "Small"));
      EXPECT_EQ(reference.Where(), "chapter 1 at 2+20");
      EXPECT_EQ(fixture.Where(), reference.Where());
    } else {
      EXPECT_EQ(fixture.Where(), where);
    }
  }
}

TEST(BookViewer, ShowsThePageAgainWhateverTurnsComeWhereAChosenEntryHasNothingToShow) {
  // The turns come while the viewer lays out the page again, as above. The panel
  // still shows the menu, so the viewer ignores them.
  Fixture fixture;
  fixture.Book("book", {LongChapter(), BookChapter{}}, 700, {}, {},
               {.title = "", .contents = {{.depth = 0, .document = 1, .id = "", .label = "empty"}}});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  const std::string where = fixture.Where();
  const std::size_t shown = fixture.viewer->Shown();
  ASSERT_TRUE(fixture.Choose({"Contents"}, true));
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kUp);
  fixture.Press(Button::kUp);
  fixture.Press(Button::kDown);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), where);
  EXPECT_EQ(fixture.viewer->Shown(), shown + 1) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
}

TEST(BookViewer, ShowsThePageAgainAfterAPressAndAnotherTheOtherWayAsTheMenuCloses) {
  // Back closes the menu and requests the page again. Up skips that page, and
  // Down then abandons the previous page. The panel still shows the menu, so the
  // viewer shows the page again.
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  const std::string where = fixture.Where();
  const std::size_t shown = fixture.viewer->Shown();
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  fixture.Press(Button::kBack);
  fixture.Press(Button::kUp);
  fixture.Press(Button::kDown);
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: a press the other way abandons the pending page")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), where);
  EXPECT_EQ(fixture.viewer->Shown(), shown + 1) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
}

TEST(BookViewer, ShowsThePageAgainAfterACanceledImportAsTheMenuCloses) {
  // The second chapter is not imported. As the menu closes, the viewer lays out
  // the third chapter's page again. Meanwhile, Left skips that page and begins
  // to import the second chapter, and Right cancels the import. The panel still
  // shows the menu, so the viewer shows the page again.
  std::vector<BookFile> files = bn::test::BookOfChapters(3, 5);
  bn::test::AddContents(files, {{.label = "third", .target = "text/c2.xhtml"}});
  Fixture fixture;
  fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0, 2});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Contents", "third"})) << fixture.AllLines();
  ASSERT_EQ(fixture.Where(), "chapter 3 at 0+0");
  const std::vector<std::uint8_t> levels = fixture.display.shownLevels;
  const std::size_t shown = fixture.viewer->Shown();
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  // With this step, too little time passes for the viewer to show its note
  // about the import before Right cancels it.
  fixture.clock.step = 10'000;
  fixture.Press(Button::kBack);
  fixture.Press(Button::kLeft);
  for (int turn = 0; turn < 3000 && !fixture.viewer->Importing(); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Importing()) << fixture.AllLines();
  ASSERT_TRUE(fixture.viewer->ImportTitle().empty());
  fixture.Press(Button::kRight);
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: a press the other way cancels the chapter's import")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), shown + 1) << fixture.AllLines();
  EXPECT_TRUE(fixture.display.shownLevels == levels);
}

TEST(BookViewer, ShowsANoteWhereTheCardFailsOnTheWayToAChosenEntry) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()}, 700, {}, {},
               {.title = "", .contents = {{.depth = 0, .document = 1, .id = "", .label = "two"}}});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const std::string where = fixture.Where();
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  ASSERT_TRUE(fixture.Choose({"Contents"}, true));
  // The card fails every read from the turn after the one that reads the entry.
  fixture.Press(Button::kConfirm);
  for (int turn = 0; turn < 1000 && fixture.viewer->MenuOpen(); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  fixture.storage.failReads = true;
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotOpened) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kPageNotRead);
  // The viewer opens the book again where the reader left it.
  fixture.storage.failReads = false;
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.Where(), where);
}

TEST(BookViewer, ShowsTheContentsAndGoesToAnEntryAfterTheCardFailedARead) {
  Fixture fixture;
  BookWithContents(fixture);
  fixture.Start();
  fixture.Settle();
  // The card fails the reads for the next chapter, so the viewer keeps the page
  // shown.
  fixture.storage.failReads = true;
  fixture.Go(Button::kRight);
  ASSERT_TRUE(fixture.Said("it keeps the page shown")) << fixture.AllLines();
  fixture.storage.failReads = false;
  ASSERT_TRUE(fixture.Choose({"Contents", "two"})) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
}

TEST(BookViewer, ShowsTheContentsAndGoesToAnEntryAfterTheCardRejectedAWrite) {
  // The card rejects a write to another file, so the bundle's file stays open.
  Fixture fixture;
  BookWithContents(fixture);
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.storage.failWriteAfter = 0;
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  ASSERT_EQ(fixture.storage.writesFailed, 1);
  ASSERT_TRUE(fixture.Choose({"Contents", "two"})) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("it searches for the page once more")) << fixture.AllLines();
}

TEST(BookViewer, GoesToAnEntryOfTheContentsAfterTheCardFailedARead) {
  // The contents are longer than the file's buffer, so the viewer reads the
  // card as the reader moves through the list. The card fails one of those
  // reads.
  Fixture fixture;
  std::vector<BookContentsEntry> contents;
  contents.reserve(1000);
  for (std::size_t i = 0; i < 1000; ++i) {
    contents.push_back({.depth = 0, .document = 1, .id = "", .label = "entry " + std::to_string(i)});
  }
  fixture.Book("book", {Short(20), Short(20)}, 700, {}, {}, {.title = "", .contents = contents});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Contents");
  fixture.storage.failReadAfter = 0;
  for (int moves = 0; moves < 1000 && fixture.storage.readsFailed == 0; ++moves) {
    fixture.Go(Button::kDown);
  }
  ASSERT_EQ(fixture.storage.readsFailed, 1);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  fixture.Go(Button::kConfirm);
  EXPECT_FALSE(fixture.viewer->MenuOpen()) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
}

TEST(BookViewer, ShowsAChosenEntrysPageOnceThePanelStartsAgain) {
  Fixture fixture;
  BookWithContents(fixture);
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Contents"}, true));
  fixture.Go(Button::kDown);
  fixture.display.failWrites = true;
  fixture.Go(Button::kConfirm);
  EXPECT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  fixture.display.failWrites = false;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 12+0") << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
}

TEST(BookViewer, CountsThePressesInTheContentsAndNoTurnBeforeTheChosenEntrysPage) {
  Fixture fixture;
  BookWithContents(fixture);
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Contents"}, true));
  // The reader chooses the part's entry, and then presses Down twice and Up
  // once, all before the viewer handles the first press.
  fixture.Press(Button::kDown);
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kUp);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 12+0") << fixture.AllLines();
}

}  // namespace
