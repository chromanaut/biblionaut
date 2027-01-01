#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "bundle_builder.h"
#include "display_fakes.h"
#include "epub/import_reason.h"
#include "picture_books.h"
#include "png_builder.h"
#include "reader/book_viewer.h"
#include "settings/reader_settings.h"
#include "storage_fakes.h"
#include "test_books.h"
#include "viewer_fixture.h"

// The pages that the viewer shows while the device sleeps.

namespace {

using bn::core::Button;
using bn::core::RefreshMode;
using bn::epub::ImportReason;
using bn::reader::BookViewer;
using bn::reader::SleepScreen;
using bn::test::BookChapter;
using bn::test::BookParagraph;
using bn::test::FakeDisplay;
using bn::test::PictureFile;
using bn::test::viewer::ChooseSleepScreen;
using bn::test::viewer::Fixture;
using bn::test::viewer::kMargin;
using bn::test::viewer::LevelsPng;
using bn::test::viewer::LongChapter;
using bn::test::viewer::PictureTop;
using bn::test::viewer::Refused;
using bn::test::viewer::Short;
using Op = FakeDisplay::Op;
using State = BookViewer::State;

TEST(BookViewer, SleepsOnceThePendingPageIsShown) {
  Fixture fixture;
  fixture.Book("book", {Short(1)});
  fixture.Start();
  fixture.viewer->Sleep();
  EXPECT_FALSE(fixture.viewer->Resting());
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_TRUE(fixture.viewer->Resting());
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

TEST(BookViewer, ASecondSleepRequestWaitsForTheSameRefresh) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  const std::size_t refreshes = fixture.Refreshes().size();
  fixture.viewer->Sleep();
  fixture.TickUntilRefreshing();
  ASSERT_TRUE(fixture.display.busy);
  fixture.viewer->Sleep();
  fixture.TickWhileBusy();
  EXPECT_FALSE(fixture.viewer->Resting());
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 0U);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_EQ(fixture.Refreshes().size(), refreshes + 1);
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

// Returns whether `glyphs` contains a glyph equal to `glyph`, at the same
// position.
bool HasPlaced(std::span<const BookViewer::Placed> glyphs, const BookViewer::Placed& glyph) {
  return std::ranges::find(glyphs, glyph) != glyphs.end();
}

// Puts the viewer to sleep, runs it until it settles, and returns whether it is
// asleep.
bool SleepNow(Fixture& fixture) {
  fixture.viewer->Sleep();
  fixture.Settle();
  return fixture.viewer->CurrentState() == State::kAsleep;
}

TEST(BookViewer, ShowsAPlainPageAsItSleepsWhenTheBookHasNoPictures) {
  Fixture fixture;
  fixture.Book("book", {Short(30), Short(30)});
  fixture.Start();
  fixture.Settle();
  const std::size_t refreshes = fixture.Refreshes().size();
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: asleep: no book with pictures is open, so the screen shows a plain page"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a plain page")) << fixture.AllLines();
  // The plain page replaces the page shown, with a half refresh, before the
  // panel sleeps.
  ASSERT_EQ(fixture.Refreshes().size(), refreshes + 1);
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kHalf);
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  // The list of glyphs holds those of the plain page.
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
}

TEST(BookViewer, ShowsABandAcrossTheFootOfThePageAsItSleepsWhenTheMenuChoosesIt) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Sleep screen", "A band over the page"}));
  EXPECT_EQ(fixture.viewer->SleepScreenChosen(), SleepScreen::kBand);
  EXPECT_TRUE(fixture.Said("book: sleep screen chosen: a band over the page")) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("book: asleep")) << fixture.AllLines();
  const std::vector<BookViewer::Placed> page(fixture.viewer->Glyphs().begin(), fixture.viewer->Glyphs().end());
  ASSERT_FALSE(page.empty());
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast);
  // The glyphs above the band are unchanged. Those in the band are its own
  // line, in bold. No glyph of the page reaches into the band.
  const std::span<const BookViewer::Placed> asleep = fixture.viewer->Glyphs();
  int bandTop = 400;
  for (const BookViewer::Placed& glyph : asleep) {
    if (!HasPlaced(page, glyph)) {
      bandTop = std::min<int>(bandTop, glyph.y);
    }
  }
  ASSERT_LT(bandTop, 400 - kMargin);
  std::size_t kept = 0;
  for (const BookViewer::Placed& glyph : asleep) {
    if (HasPlaced(page, glyph)) {
      EXPECT_LT(glyph.y + glyph.height, bandTop);
      ++kept;
    }
  }
  EXPECT_GT(kept, 0U);
  EXPECT_LT(kept, page.size());
  // The band's line is centered across the page.
  int left = 240;
  int right = 0;
  for (const BookViewer::Placed& glyph : asleep) {
    if (!HasPlaced(page, glyph)) {
      left = std::min<int>(left, glyph.x);
      right = std::max<int>(right, glyph.x + glyph.width);
    }
  }
  EXPECT_NEAR(left, 240 - right, 12) << left << " " << right;
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

// Returns a black PNG, `width` by `height` pixels.
std::vector<std::uint8_t> BlackPng(std::uint32_t width, std::uint32_t height) {
  bn::test::PngPicture picture;
  picture.width = width;
  picture.height = height;
  picture.rows.assign(std::size_t{width} * height, 0);
  const std::vector<std::uint8_t> filters(height, 0);
  return bn::test::PngFor(picture, filters);
}

// Returns the smallest box that contains every pixel above row `below` that is
// not white: left, top, width, and height. All are 0 if there is no such pixel.
std::array<int, 4> InkedBox(const Fixture& fixture, int below) {
  int left = 240;
  int top = 400;
  int right = -1;
  int bottom = -1;
  for (int y = 0; y < below; ++y) {
    for (int x = 0; x < 240; ++x) {
      if (fixture.display.LevelAt(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)) != 3) {
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
      }
    }
  }
  return right < 0 ? std::array<int, 4>{} : std::array<int, 4>{left, top, right - left + 1, bottom - top + 1};
}

TEST(BookViewer, ShowsTheCoverAsLargeAsFitsAboveTheLineAsItSleepsAndFromTheCacheTheNextTime) {
  Fixture fixture;
  // The book has a wide cover that is smaller than the space for it, and a
  // picture that is not the cover. The viewer enlarges the cover until it is as
  // wide as the page's text.
  const std::vector<PictureFile> files = {{.name = "OEBPS/other.png", .bytes = LevelsPng(30, 20)},
                                          {.name = "OEBPS/cover.png", .bytes = BlackPng(80, 40), .cover = true}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookParagraph("xx")}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows the cover")) << fixture.AllLines();
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kHalf);
  // The cover keeps its proportions. It is 192 pixels wide, the space between
  // the margins, and so 96 high. That is less than the space above the line.
  EXPECT_TRUE(fixture.Said("book: picture 2 of 2, 192x96: made from a PNG")) << fixture.AllLines();
  int lineTop = 400;
  for (const BookViewer::Placed& glyph : fixture.viewer->Glyphs()) {
    lineTop = std::min<int>(lineTop, glyph.y);
  }
  // The cover is centered across the page, below the top margin and above the
  // line.
  const std::array<int, 4> box = InkedBox(fixture, lineTop);
  EXPECT_EQ(box[0], (240 - 192) / 2);
  EXPECT_EQ(box[2], 192);
  EXPECT_EQ(box[3], 96);
  EXPECT_GE(box[1], kMargin);
  EXPECT_LT(box[1] + box[3], lineTop);

  // After a new start, the viewer finds the cover in the cache.
  fixture.StartAgain();
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: picture 2 of 2, 192x96: from the cache")) << fixture.AllLines();
  EXPECT_EQ(InkedBox(fixture, lineTop), box);
}

TEST(BookViewer, ScalesACoverDownToTheRoomAboveTheLineKeepingItsProportions) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "OEBPS/cover.png", .bytes = LevelsPng(400, 1000), .cover = true}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookParagraph("xx")}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(SleepNow(fixture));
  // The cover is about as high as the space between the top margin and the line
  // below it, whose glyphs begin a little below the line's top. It is two
  // fifths as wide as it is high.
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture 1 of 1, ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  const std::size_t by = said[0].find('x');
  const int width = std::stoi(said[0].substr(std::string("book: picture 1 of 1, ").size()));
  const int height = std::stoi(said[0].substr(by + 1));
  int lineTop = 400;
  for (const BookViewer::Placed& glyph : fixture.viewer->Glyphs()) {
    lineTop = std::min<int>(lineTop, glyph.y);
  }
  EXPECT_LE(height, lineTop - kMargin);
  EXPECT_GT(height, (lineTop - kMargin) * 4 / 5);
  EXPECT_NEAR(width * 5, height * 2, 5);
}

TEST(BookViewer, ShowsAPlainPageAsItSleepsWhenTheBooksPicturesHaveNoCover) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(40, 30)}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookParagraph("xx")}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: asleep: the book has no cover, so the screen shows a plain page"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a plain page")) << fixture.AllLines();
}

TEST(BookViewer, KeepsTheSleepScreenChosenInItsSettings) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->SleepScreenChosen(), SleepScreen::kCover);
  ASSERT_TRUE(fixture.Choose({"Sleep screen", "A plain page"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->SleepScreenChosen(), SleepScreen::kPlain);
  EXPECT_TRUE(fixture.Said("; asleep, a plain page")) << fixture.AllLines();
}

// Returns how many of `glyphs` are also in `in`, at the same position.
std::size_t CountPlaced(std::span<const BookViewer::Placed> glyphs, std::span<const BookViewer::Placed> in) {
  return static_cast<std::size_t>(std::count_if(
      glyphs.begin(), glyphs.end(), [in](const BookViewer::Placed& glyph) { return HasPlaced(in, glyph); }));
}

TEST(BookViewer, PutsTheBandOverThePageShownAndNotOverThePageDrawnAheadOfIt) {
  // Two pages of paragraphs of one line: "xx" on the first page and "xxx" on
  // the second. The first page has no third letters.
  BookChapter chapter;
  for (std::size_t i = 0; i < 18; ++i) {
    chapter.blocks.push_back(BookParagraph(i < 9 ? "xx" : "xxx"));
  }
  std::vector<BookViewer::Placed> first;
  std::vector<BookViewer::Placed> onlySecond;
  {
    Fixture pages;
    pages.Book("book", {chapter});
    pages.Start();
    pages.Settle();
    first.assign(pages.viewer->Glyphs().begin(), pages.viewer->Glyphs().end());
    pages.Go(Button::kDown);
    for (const BookViewer::Placed& glyph : pages.viewer->Glyphs()) {
      if (!HasPlaced(first, glyph)) {
        onlySecond.push_back(glyph);
      }
    }
  }
  ASSERT_EQ(onlySecond.size(), 9U);

  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {chapter});
  ChooseSleepScreen(fixture, SleepScreen::kBand);
  fixture.Start();
  fixture.Settle();
  // The viewer has drawn the second page ahead into the list of glyphs.
  ASSERT_EQ(CountPlaced(fixture.viewer->Glyphs(), onlySecond), 9U) << fixture.AllLines();
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a band over the page")) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  // The glyphs above the band are those of the first page, and none are of the
  // second.
  EXPECT_EQ(CountPlaced(fixture.viewer->Glyphs(), onlySecond), 0U) << fixture.AllLines();
  EXPECT_GT(CountPlaced(fixture.viewer->Glyphs(), first), 0U) << fixture.AllLines();
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

TEST(BookViewer, PutsTheBandOverThePageShownWhenItSleepsWithTheMenuOpen) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  ChooseSleepScreen(fixture, SleepScreen::kBand);
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> page(fixture.viewer->Glyphs().begin(), fixture.viewer->Glyphs().end());
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  const std::vector<BookViewer::Placed> menu(fixture.viewer->Glyphs().begin(), fixture.viewer->Glyphs().end());
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a band over the page")) << fixture.AllLines();
  EXPECT_EQ(CountPlaced(fixture.viewer->Glyphs(), menu), 0U) << fixture.AllLines();
  EXPECT_GT(CountPlaced(fixture.viewer->Glyphs(), page), 0U) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

// The viewer's work when the device goes to sleep: none, or the import of the
// next chapter, which Right or an entry of the contents requested.
enum class Meanwhile : std::uint8_t { kNothing, kImportForRight, kImportForEntry };

// Returns the glyphs on the panel after the device goes to sleep with the band,
// at the first page of a book whose second chapter is not imported. With
// `note`, the import has taken so long that the panel shows its note.
std::vector<BookViewer::Placed> SleepFromTheFirstPage(Meanwhile meanwhile, bool note) {
  std::vector<bn::test::BookFile> files = bn::test::BookOfChapters(2, 5);
  bn::test::AddContents(files, {{.label = "second", .target = "text/c1.xhtml"}});
  Fixture fixture;
  fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
  fixture.EpubBook("book", "/books/book.epub", 2, 5, {0});
  ChooseSleepScreen(fixture, SleepScreen::kBand);
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  if (meanwhile != Meanwhile::kNothing) {
    if (meanwhile == Meanwhile::kImportForEntry) {
      EXPECT_TRUE(fixture.Choose({"Contents"}, true));
    }
    fixture.clock.step = note ? 100'000 : 10'000;
    fixture.Press(meanwhile == Meanwhile::kImportForEntry ? Button::kConfirm : Button::kRight);
    for (int turn = 0; turn < 1000 && (!fixture.viewer->Importing() || (note && fixture.viewer->ImportTitle().empty()));
         ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    EXPECT_TRUE(fixture.viewer->Importing());
    EXPECT_EQ(fixture.viewer->ImportTitle().empty(), !note);
  }
  EXPECT_TRUE(SleepNow(fixture));
  EXPECT_EQ(fixture.Said("book: sleep cancels the chapter's import"), meanwhile != Meanwhile::kNothing);
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a band over the page")) << fixture.AllLines();
  return {fixture.viewer->Glyphs().begin(), fixture.viewer->Glyphs().end()};
}

TEST(BookViewer, PutsTheBandOverThePageShownWhenSleepCancelsAnImport) {
  // The panel shows the page, the menu in which the reader chose the entry, or
  // the note of the import. In each case, the band must be over the page.
  const std::vector<BookViewer::Placed> wanted = SleepFromTheFirstPage(Meanwhile::kNothing, false);
  ASSERT_FALSE(wanted.empty());
  for (const Meanwhile meanwhile : {Meanwhile::kImportForRight, Meanwhile::kImportForEntry}) {
    for (const bool note : {false, true}) {
      const std::vector<BookViewer::Placed> asleep = SleepFromTheFirstPage(meanwhile, note);
      EXPECT_EQ(asleep.size(), wanted.size()) << static_cast<int>(meanwhile) << ", " << note;
      EXPECT_EQ(CountPlaced(asleep, wanted), wanted.size()) << static_cast<int>(meanwhile) << ", " << note;
    }
  }
}

// Runs the viewer until `done` returns true, and returns whether it did. Each
// refresh ends at once.
bool TurnsUntil(Fixture& fixture, const std::function<bool()>& done) {
  for (int turn = 0; turn < 100000; ++turn) {
    if (done()) {
      return true;
    }
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  return false;
}

// Returns what the panel shows after the device goes to sleep with the band.
// Before that, `leave` leaves the first page of a book. The book has three
// chapters of a few pages each, and only the first is imported. With
// `emptySecond`, the second has nothing to show.
std::vector<std::uint8_t> AsleepAfter(const std::function<void(Fixture&)>& leave, bool drawAhead = false,
                                      bool emptySecond = false) {
  std::vector<bn::test::BookFile> files = bn::test::BookOfChapters(3, 12);
  if (emptySecond) {
    bn::test::EmptyChapter(files, 1);
  }
  Fixture fixture;
  fixture.drawAhead = drawAhead;
  fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
  fixture.EpubBook("book", "/books/book.epub", 3, 12, {0});
  ChooseSleepScreen(fixture, SleepScreen::kBand);
  fixture.Start();
  fixture.Settle();
  leave(fixture);
  EXPECT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a band over the page")) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  return fixture.display.shownLevels;
}

// Presses Right, and runs the viewer until it imports the second chapter.
void RightIntoTheImport(Fixture& fixture) {
  fixture.clock.step = 10'000;
  fixture.Press(Button::kRight);
  ASSERT_TRUE(TurnsUntil(fixture, [&fixture] { return fixture.viewer->Importing(); })) << fixture.AllLines();
  ASSERT_TRUE(fixture.viewer->ImportTitle().empty());
}

// Presses Right, and runs the viewer until it has drawn the note of the second
// chapter's import.
void RightUntilTheNote(Fixture& fixture) {
  fixture.clock.step = 100'000;
  fixture.Press(Button::kRight);
  ASSERT_TRUE(TurnsUntil(fixture, [&fixture] { return !fixture.viewer->ImportTitle().empty(); })) << fixture.AllLines();
  // The next import ends before the viewer shows a note for it.
  fixture.clock.step = 10;
}

// Runs the viewer until it imports the third chapter.
void UntilTheThirdsImport(Fixture& fixture) {
  ASSERT_TRUE(TurnsUntil(fixture, [&fixture] { return fixture.Said("book: chapter 3 has not been imported"); }))
      << fixture.AllLines();
  ASSERT_TRUE(fixture.viewer->Importing());
}

TEST(BookViewer, PutsTheBandOverThePageShownWhateverItDrewSince) {
  const std::vector<std::uint8_t> wanted = AsleepAfter([](Fixture&) {});
  // Sleep cancels an import, after the viewer drew the next page ahead, which
  // the press did not request.
  EXPECT_TRUE(AsleepAfter(RightIntoTheImport, true) == wanted);
  // Left has no chapter to go to, and the press ends the work on the next page.
  EXPECT_TRUE(AsleepAfter(
                  [](Fixture& fixture) {
                    fixture.Press(Button::kLeft);
                    fixture.viewer->Tick();
                  },
                  true) == wanted);
  // Up abandons the page that Down requested while the viewer draws it.
  EXPECT_TRUE(AsleepAfter([](Fixture& fixture) {
                fixture.clock.step = 30'000;
                fixture.Press(Button::kDown);
                fixture.viewer->Tick();
                fixture.Press(Button::kUp);
                fixture.clock.step = 10;
                ASSERT_TRUE(TurnsUntil(fixture, [&fixture] {
                  return fixture.Said("book: a press the other way abandons the pending page");
                }));
              }) == wanted);
  // Right skips the page that Down requested, and sleep cancels the import that
  // Right began.
  EXPECT_TRUE(AsleepAfter([](Fixture& fixture) {
                fixture.clock.step = 30'000;
                fixture.Press(Button::kDown);
                fixture.viewer->Tick();
                RightIntoTheImport(fixture);
              }) == wanted);
  // Press Right twice. The panel shows the note of the first import, and sleep
  // cancels the second import before it has a note.
  EXPECT_TRUE(AsleepAfter([](Fixture& fixture) {
                RightUntilTheNote(fixture);
                fixture.Press(Button::kRight);
                UntilTheThirdsImport(fixture);
              }) == wanted);
  // One press of Right has the same effect if the second chapter has nothing to
  // show.
  EXPECT_TRUE(AsleepAfter(
                  [](Fixture& fixture) {
                    RightUntilTheNote(fixture);
                    UntilTheThirdsImport(fixture);
                  },
                  false, true) == wanted);
}

TEST(BookViewer, PutsTheBandOverThePageShownAndDropsThePressesThatStillWait) {
  const std::vector<std::uint8_t> wanted = AsleepAfter([](Fixture&) {});
  for (const Button press : {Button::kDown, Button::kRight}) {
    // A press during an import that sleep cancels.
    EXPECT_TRUE(AsleepAfter([press](Fixture& fixture) {
                  RightIntoTheImport(fixture);
                  fixture.Press(press);
                }) == wanted);
    // A press in the menu, which sleep closes before the menu handles the
    // press.
    EXPECT_TRUE(AsleepAfter([press](Fixture& fixture) {
                  fixture.Go(Button::kConfirm);
                  ASSERT_TRUE(fixture.viewer->MenuOpen());
                  fixture.Press(press);
                }) == wanted);
  }
}

TEST(BookViewer, PutsTheBandOverThePageAtOnceWhereItHasDrawnNothingSince) {
  // Up abandons the page that Down requested, and the next Down shows it.
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  ChooseSleepScreen(fixture, SleepScreen::kBand);
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.viewer->Tick();
  fixture.Press(Button::kUp);
  fixture.Settle();
  ASSERT_TRUE(fixture.Said("book: a press the other way abandons the pending page")) << fixture.AllLines();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  // The viewer does not draw the page again for the band, so one turn is
  // enough.
  fixture.viewer->Sleep();
  fixture.viewer->Tick();
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a band over the page")) << fixture.AllLines();
}

TEST(BookViewer, KeepsThePicturesOfThePageShownUnderTheBandAfterItAbandonsAnother) {
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(40, 30)}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {bn::test::BookPictureBlock(0, 40, 30)}},
                                             Short(1)};
  Fixture fixture;
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  ChooseSleepScreen(fixture, SleepScreen::kBand);
  fixture.Start();
  fixture.Settle();
  const int top = PictureTop(fixture, kMargin, 40, 30);
  ASSERT_GE(top, 0);
  fixture.Press(Button::kDown);
  fixture.viewer->Tick();
  fixture.Press(Button::kUp);
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: a press the other way abandons the pending page")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a band over the page")) << fixture.AllLines();
  EXPECT_EQ(PictureTop(fixture, kMargin, 40, 30), top);
}

TEST(BookViewer, ShowsAPlainPageAsItSleepsWhenItCannotDrawThePageAgainForTheBand) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  ChooseSleepScreen(fixture, SleepScreen::kBand);
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  // The reader chooses another size while the menu is open, so the viewer must
  // lay out the page shown again for the band. The card fails every read.
  ASSERT_TRUE(fixture.ChooseText("Size", "Small", true));
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  fixture.storage.failReads = true;
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: asleep: the page shown could not be drawn again, so the screen shows a plain page"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a plain page")) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("book: asleep, the screen shows a band over the page")) << fixture.AllLines();
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

TEST(BookViewer, SleepsWhereverTheCardFailsAsItFindsAndDrawsThePageAgainForTheBand) {
  std::size_t notDrawn = 0;
  for (int after = 0; after < 200; ++after) {
    Fixture fixture;
    fixture.Book("book", {LongChapter(), LongChapter()});
    ChooseSleepScreen(fixture, SleepScreen::kBand);
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kDown);
    ASSERT_TRUE(fixture.ChooseText("Size", "Small", true));
    // The card fails every read after the first `after` reads.
    fixture.storage.failReadAfter = after;
    fixture.storage.failReadCount = 1000;
    ASSERT_TRUE(SleepNow(fixture)) << "after " << after << " reads\n" << fixture.AllLines();
    const bool failed = fixture.storage.readsFailed != 0;
    EXPECT_EQ(fixture.Said("book: asleep, the screen shows a plain page"), failed) << fixture.AllLines();
    EXPECT_EQ(fixture.Said("book: asleep, the screen shows a band over the page"), !failed) << fixture.AllLines();
    notDrawn += fixture.LinesThatBegin("book: the drawer could not read chapter ").size();
    if (!failed) {
      EXPECT_GE(notDrawn, 1U);
      return;
    }
  }
  ADD_FAILURE() << "the viewer never drew the page again";
}

TEST(BookViewer, ShowsAPlainPageAndNoBandAsItSleepsWithANoteInPlaceOfAPage) {
  Fixture fixture;
  fixture.Book("book", {Short(2), Refused(ImportReason::kNoMemory), Short(2)});
  ChooseSleepScreen(fixture, SleepScreen::kBand);
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(
      fixture.Said("book: asleep: no page of the book is shown to put the band over, so the screen shows a plain page"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a plain page")) << fixture.AllLines();
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

TEST(BookViewer, ShowsAPlainPageAsItSleepsWhenTheCoverCannotBeMade) {
  Fixture fixture;
  // A cover whose file is not a picture.
  const std::vector<PictureFile> files = {
      {.name = "OEBPS/cover.png", .bytes = {'n', 'o', 't', ' ', 'a', ' ', 'P', 'N', 'G'}, .cover = true}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookParagraph("xx")}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: asleep: the cover cannot be shown, so the screen shows a plain page"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a plain page")) << fixture.AllLines();
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

}  // namespace
