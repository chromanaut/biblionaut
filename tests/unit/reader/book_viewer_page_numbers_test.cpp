#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "books/card_paths.h"
#include "books/trace_ids.h"
#include "bundle_builder.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "core/input.h"
#include "core/storage.h"
#include "core/trace.h"
#include "epub/bundle.h"
#include "epub/segment.h"
#include "font_image.h"
#include "picture_books.h"
#include "reader/book_viewer.h"
#include "reader/page_preparation.h"
#include "storage_fakes.h"
#include "test_books.h"
#include "trace_fakes.h"
#include "viewer_fixture.h"

namespace {

using bn::core::Button;
using bn::test::BookChapter;
using bn::test::BookParagraph;
using bn::test::viewer::Fixture;
using bn::test::viewer::ImageWithDigits;
using bn::test::viewer::kMargin;
using State = bn::reader::BookViewer::State;

// The footer glyphs in the test image begin seven pixels into the line.
constexpr int kFootTop = 400 - kMargin - 24 + 7;

// A chapter of `pages` pages of one line each, every one after a page break, so
// that the page with the number n begins at block n - 1. The page at block
// `part` holds the id "part".
BookChapter OneLineAPage(std::size_t pages, std::size_t part = 0) {
  bn::epub::BlockStyle breaking;
  breaking.has = bn::epub::kBlockBreaking;
  breaking.breaking = bn::epub::kBreakPageBefore;
  BookChapter chapter;
  for (std::size_t page = 0; page < pages; ++page) {
    chapter.blocks.push_back(BookParagraph("xx", breaking));
  }
  chapter.blocks[part].pieces.insert(chapter.blocks[part].pieces.begin(), bn::test::BookAnchor("part"));
  return chapter;
}

// Reads the number below the page that a fixture shows, whose image is
// ImageWithDigits(). It learns which picture each digit has from the ten pages
// of a chapter, from "2/10" to "9/10".
class NumberReader {
 public:
  explicit NumberReader(bool checksum = false) {
    Fixture fixture;
    fixture.pageChrome = true;
    fixture.drawAhead = true;
    fixture.image = checksum ? bn::test::WithLines(ImageWithDigits(), {}, 0) : ImageWithDigits();
    fixture.Book("book", {OneLineAPage(10)});
    fixture.Start();
    fixture.TickUntilShown();
    fixture.Settle();
    for (char digit = '2'; digit <= '9'; ++digit) {
      fixture.Press(Button::kDown);
      fixture.TickUntilShown();
      const std::vector<std::uint32_t> pictures = fixture.PicturesAt(kFootTop, 150);
      if (pictures.size() != 4) {
        ADD_FAILURE() << "page " << digit << " has " << pictures.size() << " glyphs below it";
        return;
      }
      characters_[pictures[0]] = digit;
      characters_[pictures[1]] = '/';
      characters_[pictures[2]] = '1';
      characters_[pictures[3]] = '0';
      fixture.Settle();
    }
  }

  // The number at the left of the line below the page last drawn, up to a
  // glyph that no number has, such as a title's letter.
  std::string Read(const Fixture& fixture) const {
    std::string number;
    for (const std::uint32_t picture : fixture.PicturesAt(kFootTop, 150)) {
      const auto found = characters_.find(picture);
      if (found == characters_.end()) {
        break;
      }
      number += found->second;
    }
    return number;
  }
  // Runs turns of the loop until the viewer settles, and returns the number of
  // the page last shown, or `before` if it shows none. It reads each page as it
  // is shown, before the viewer draws the page after into the same list.
  std::string Settle(Fixture& fixture, std::string before) const {
    std::size_t shown = fixture.viewer->Shown();
    int quiet = 0;
    for (int turn = 0; turn < 200000 && quiet < 10; ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
      if (fixture.viewer->Shown() != shown) {
        shown = fixture.viewer->Shown();
        before = Read(fixture);
      }
      quiet = fixture.viewer->WorkWaiting() || fixture.display.busy ? 0 : quiet + 1;
    }
    return before;
  }

 private:
  std::map<std::uint32_t, char> characters_;
};

void EnablePageIndex(Fixture& fixture) {
  fixture.pageChrome = true;
  fixture.drawAhead = true;
  fixture.image = bn::test::WithLines(ImageWithDigits(), {}, 0);
}

std::vector<std::string> IndexFiles(const Fixture& fixture) {
  std::vector<std::string> paths;
  for (const auto& [path, entry] : fixture.storage.entries) {
    if (!entry.isDirectory && path.starts_with(bn::reader::kPageIndexFolder)) {
      paths.push_back(path);
    }
  }
  return paths;
}

std::size_t Transfers(const std::vector<bn::test::FakeStorage::ReadCall>& calls) {
  return static_cast<std::size_t>(std::ranges::count_if(
      calls, [](const auto& call) { return call.path.starts_with(bn::reader::kPageIndexFolder); }));
}

// A TOC chapter spans the tail of one document and the whole of
// the next. The named entries also split the first document in two.
TEST(BookViewer, NumbersTheSectionAcrossAnAnchorAndADocumentBoundary) {
  const NumberReader reader(true);
  Fixture fixture;
  fixture.giveUpMemory = true;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(4, 2), OneLineAPage(3)}, 700, {}, {},
               {.title = "",
                .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"},
                             {.depth = 0, .document = 0, .id = "part", .label = "two"}}});
  fixture.Start();
  fixture.Settle();
  const auto turn = [&](Button button, std::string_view number) {
    const auto shown = fixture.viewer->Shown();
    fixture.Press(button);
    fixture.TickUntilShown();
    ASSERT_EQ(fixture.viewer->Shown(), shown + 1);
    EXPECT_EQ(reader.Read(fixture), number) << fixture.Where() << fixture.AllLines();
    fixture.Settle();
  };
  turn(Button::kDown, "2/2");
  turn(Button::kDown, "1/5");
  turn(Button::kDown, "2/5");
  turn(Button::kDown, "3/5");
  EXPECT_TRUE(fixture.Said("chapter 2: restored 3 pages"));
  turn(Button::kDown, "4/5");
  turn(Button::kDown, "5/5");
  turn(Button::kUp, "4/5");
  turn(Button::kUp, "3/5");
  turn(Button::kUp, "2/5");
  turn(Button::kUp, "1/5");
  turn(Button::kUp, "2/2");
  turn(Button::kUp, "1/2");
  // The same index still describes each document in full. A fresh
  // viewer can recover the starting offset from the preceding file.
  fixture.Go(Button::kRight);
  fixture.Wait(bn::reader::BookViewer::kSaveAfterUs + 20000);
  fixture.storage.written.clear();
  fixture.Start();
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_EQ(reader.Read(fixture), "3/5") << fixture.AllLines();
  fixture.Settle();
  turn(Button::kDown, "4/5");
  EXPECT_EQ(Transfers(fixture.storage.written), 0U);
}

TEST(BookViewer, GivesSavedSectionCountsThirtyMillisecondsBeforeTheFirstFooter) {
  const NumberReader reader(true);
  Fixture fixture;
  fixture.giveUpMemory = true;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(3), OneLineAPage(4, 2)}, 700, {}, {},
               {.title = "",
                .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"},
                             {.depth = 0, .document = 1, .id = "part", .label = "two"}}});
  fixture.Start();
  fixture.Settle();

  // Delay the index directory read. The neighboring document still needs
  // a record read after that, possibly on a later turn of the viewer.
  fixture.clock.step = 0;
  for (const auto delay : {25'000U, 30'000U}) {
    SCOPED_TRACE(delay);
    fixture.storage.onRead = [&fixture, delay](const bn::test::FakeStorage::ReadCall& call) {
      if (call.path.starts_with(bn::reader::kPageIndexFolder) && call.offset == 0) {
        fixture.clock.now += delay;
      }
    };
    fixture.Start();
    fixture.TickUntilShown();
    ASSERT_EQ(fixture.viewer->Shown(), 1U);
    EXPECT_EQ(reader.Read(fixture), delay < 30'000U ? "1/5" : "") << fixture.AllLines();
    fixture.Settle();
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    EXPECT_EQ(reader.Read(fixture), "2/5") << fixture.AllLines();
    fixture.Settle();
  }
}

// The number of a page can need the counts of other documents, which the viewer
// looks up through the file from which it then draws the page. A read that
// fails there must not cost the reader the page, or leave a wrong number.
TEST(BookViewer, ShowsThePageWholeWhereTheCardFailsAReadForItsSectionsCount) {
  const NumberReader reader(true);
  const auto text = [](const Fixture& fixture) {
    return std::ranges::count_if(fixture.viewer->Glyphs(), [](const auto& glyph) { return glyph.y < kFootTop; });
  };
  int withoutNumber = 0;
  int again = 0;
  int read = 0;
  for (bool failed = true; failed; ++read) {
    Fixture fixture;
    fixture.giveUpMemory = true;
    EnablePageIndex(fixture);
    fixture.Book("book", {OneLineAPage(4, 2), OneLineAPage(4)}, 700, {}, {},
                 {.title = "",
                  .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"},
                               {.depth = 0, .document = 0, .id = "part", .label = "two"}}});
    fixture.Start();
    fixture.Settle();
    // Counts both documents, and leaves the book in the second.
    fixture.Go(Button::kRight);
    fixture.Wait(bn::reader::BookViewer::kSaveAfterUs + 20000);
    fixture.Start();
    for (int turn = 0; turn < 100000 && !fixture.viewer->HasPage(); ++turn) {
      fixture.display.busy = false;
      fixture.switcher->Tick();
    }
    ASSERT_TRUE(fixture.viewer->HasPage());
    ASSERT_EQ(fixture.viewer->Shown(), 0U);
    // The page is found, and not drawn yet.
    fixture.storage.readsFailed = 0;
    fixture.storage.failReadAfter = read;
    fixture.TickUntilShown();
    failed = fixture.storage.readsFailed != 0;
    fixture.storage.failReadAfter = -1;
    ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0") << "read " << read << "\n" << fixture.AllLines();
    ASSERT_EQ(fixture.viewer->PageNote(), bn::reader::BookViewer::Note::kNone) << "read " << read;
    EXPECT_EQ(text(fixture), 2) << "read " << read;
    const std::string number = reader.Read(fixture);
    if (!failed) {
      EXPECT_EQ(number, "3/6") << fixture.AllLines();
    } else if (number != "3/6") {
      EXPECT_EQ(number, "") << "read " << read;
      ++withoutNumber;
    }
    again += fixture.Said("it searches for the page once more") ? 1 : 0;
    // The pages after it have their numbers again.
    fixture.Settle();
    fixture.Go(Button::kDown);
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    EXPECT_EQ(fixture.Where(), "chapter 2 at 2+0") << "read " << read;
    EXPECT_EQ(text(fixture), 2) << "read " << read;
    EXPECT_EQ(reader.Read(fixture), "5/6") << "read " << read << "\n" << fixture.AllLines();
  }
  // Some of the reads were those of the section's count, and none of those
  // failures reached the drawing of the page.
  EXPECT_GE(withoutNumber, 1);
  EXPECT_EQ(again, 0);
}

TEST(BookViewer, CountsAnUntitledContinuationAndOnlyThePrefixBeforeTheNextAnchor) {
  const NumberReader reader(true);
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(3), OneLineAPage(2), OneLineAPage(4, 2)}, 700, {}, {},
               {.title = "",
                .contents = {{.depth = 0, .document = 2, .id = "part", .label = "two"},
                             {.depth = 0, .document = 0, .id = "", .label = "one"}}});
  fixture.Start();
  fixture.Settle();
  for (const auto* expected : {"2/7", "3/7", "4/7", "5/7", "6/7", "7/7", "1/2", "2/2"}) {
    const auto shown = fixture.viewer->Shown();
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    ASSERT_EQ(fixture.viewer->Shown(), shown + 1);
    EXPECT_EQ(reader.Read(fixture), expected) << fixture.Where() << fixture.AllLines();
    fixture.Settle();
  }
}

TEST(BookViewer, CountsThroughNestedAndCoincidentHeadingsByTheFirstLineOfEachPage) {
  const NumberReader reader;
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  auto text = bn::test::viewer::Short(32);
  text.blocks[12].pieces.insert(text.blocks[12].pieces.begin(), bn::test::BookAnchor("part"));
  fixture.Book("book", {text}, 700, {}, {},
               {.title = "",
                .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"},
                             {.depth = 0, .document = 0, .id = "part", .label = "two"},
                             {.depth = 1, .document = 0, .id = "part", .label = "sub"}}});
  fixture.Start();
  fixture.Settle();
  // The second page begins at block 8. The new entry at 12 first
  // titles the third page, which begins at 16.
  for (const auto* expected : {"2/2", "1/2", "2/2"}) {
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    EXPECT_EQ(reader.Read(fixture), expected) << fixture.Where();
    fixture.Settle();
  }
}

TEST(BookViewer, NumbersAPageThatRunsPastTheNextHeadingAsTheLastOfItsOwnSection) {
  // Pages counted from paragraphs 0, 8 and 16. Section two runs from paragraph
  // 4 to 13, where one counted page begins, so it has one page.
  const NumberReader reader;
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  auto text = bn::test::viewer::Short(24);
  text.blocks[4].pieces.insert(text.blocks[4].pieces.begin(), bn::test::BookAnchor("two"));
  text.blocks[14].pieces.insert(text.blocks[14].pieces.begin(), bn::test::BookAnchor("three"));
  fixture.Book("book", {text}, 700, {}, {},
               {.title = "",
                .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"},
                             {.depth = 0, .document = 0, .id = "two", .label = "two"},
                             {.depth = 0, .document = 0, .id = "three", .label = "three"}}});
  fixture.Start();
  fixture.Settle();
  // The page of an entry begins with its heading, and the next at paragraph 12.
  // That page ends on the third page counted, which is section three's.
  ASSERT_TRUE(fixture.Choose({"Contents", "two"})) << fixture.AllLines();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 4+0");
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 12+0");
  EXPECT_EQ(reader.Read(fixture), "1/1") << fixture.AllLines();
}

// The first paragraph of each page of the chapter shown and the number below it,
// from the page shown to the chapter's last, as Down shows them.
using ShownPages = std::vector<std::pair<std::uint32_t, std::string>>;
ShownPages ReadOn(const NumberReader& reader, Fixture& fixture) {
  ShownPages pages;
  const std::size_t chapter = fixture.viewer->Chapter();
  for (int page = 0; page < 100; ++page) {
    const std::size_t shown = fixture.viewer->Shown();
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    if (fixture.viewer->Shown() == shown || fixture.viewer->Chapter() != chapter) {
      break;
    }
    pages.emplace_back(fixture.viewer->First().block, reader.Read(fixture));
    fixture.Settle();
  }
  return pages;
}

// Chooses a size, and stops once the page is shown again in it.
void ShowInSize(Fixture& fixture, const std::string& size) {
  ASSERT_TRUE(fixture.ChooseText("Size", size, true)) << fixture.AllLines();
  fixture.Go(Button::kBack);
  fixture.Press(Button::kBack);
  fixture.TickUntilShown();
  ASSERT_FALSE(fixture.viewer->MenuOpen());
}

TEST(BookViewer, ShowsTheLastCountedPageWhereUpEntersAChapterItHasCounted) {
  // Pages counted from paragraphs 0, 8 and 16, the last of them half empty.
  // Filled from the chapter's end, its last page would begin at paragraph 12.
  const NumberReader reader(true);
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("book", {bn::test::viewer::Short(20), bn::test::viewer::Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  ASSERT_EQ(fixture.viewer->Chapter(), 1U);
  const auto turn = [&](Button button, std::string_view where, std::string_view number) {
    fixture.Press(button);
    fixture.TickUntilShown();
    EXPECT_EQ(fixture.Where(), where);
    EXPECT_EQ(reader.Read(fixture), number) << fixture.AllLines();
    fixture.Settle();
  };
  turn(Button::kUp, "chapter 1 at 16+0", "3/3");
  turn(Button::kUp, "chapter 1 at 8+0", "2/3");
  turn(Button::kUp, "chapter 1 at 0+0", "1/3");
  turn(Button::kDown, "chapter 1 at 8+0", "2/3");
  turn(Button::kDown, "chapter 1 at 16+0", "3/3");
  turn(Button::kDown, "chapter 2 at 0+0", "1/2");
}

TEST(BookViewer, ShowsACountedPageInAnotherSizeAndKeepsTheLineThroughSeveralSizes) {
  const NumberReader reader;
  const auto start = [](Fixture& fixture) {
    fixture.pageChrome = true;
    fixture.drawAhead = true;
    fixture.image = ImageWithDigits();
    fixture.Book("book", {bn::test::viewer::Short(100), bn::test::viewer::Short(12)});
    fixture.Start();
    fixture.Settle();
  };
  // The chapter read from its start in the small size.
  Fixture whole;
  start(whole);
  ShowInSize(whole, "Small");
  ShownPages pages{{0, reader.Read(whole)}};
  whole.Settle();
  std::ranges::copy(ReadOn(reader, whole), std::back_inserter(pages));
  ASSERT_GE(pages.size(), 4U);
  for (std::size_t page = 0; page < pages.size(); ++page) {
    ASSERT_EQ(pages[page].second, std::to_string(page + 1) + "/" + std::to_string(pages.size()));
  }

  for (const std::uint32_t turns : {1U, 2U, 5U, 9U, 12U}) {
    SCOPED_TRACE(turns);
    Fixture fixture;
    start(fixture);
    for (std::uint32_t turn = 0; turn < turns; ++turn) {
      fixture.Go(Button::kDown);
    }
    const std::uint32_t line = turns * 8;
    ASSERT_EQ(fixture.viewer->First().block, line);
    // The page of those read above that holds the line.
    const auto holds = std::ranges::upper_bound(pages, line, {}, &ShownPages::value_type::first) - 1;
    ShowInSize(fixture, "Small");
    EXPECT_EQ(fixture.viewer->First().block, holds->first);
    EXPECT_EQ(reader.Read(fixture), holds->second);
    fixture.Settle();
    // Back in the first size, the page is the one it was, and so it is again.
    ShowInSize(fixture, "Large");
    EXPECT_EQ(fixture.viewer->First().block, line);
    fixture.Settle();
    ShowInSize(fixture, "Small");
    EXPECT_EQ(fixture.viewer->First().block, holds->first);
    fixture.Settle();
    // The pages after it are the rest of those, to the chapter's last.
    EXPECT_EQ(ReadOn(reader, fixture), ShownPages(holds + 1, pages.end()));
  }
}

TEST(BookViewer, KeepsNoLineInAnotherSizeOnceTheReaderHasTurnedThePage) {
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {bn::test::viewer::Short(100)});
  fixture.Start();
  fixture.Settle();
  for (int turn = 0; turn < 5; ++turn) {
    fixture.Go(Button::kDown);
  }
  ShowInSize(fixture, "Small");
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  // The page that holds the line at the top now, of those of eight paragraphs.
  const std::uint32_t line = fixture.viewer->First().block;
  ASSERT_GE(line, 48U);
  ShowInSize(fixture, "Large");
  EXPECT_EQ(fixture.viewer->First().block, line / 8 * 8);
}

TEST(BookViewer, NumbersThePageShownFirstInAnotherSizeWhereTheNextDocumentBeginsASection) {
  // The first section ends where the second document's heading is, which the
  // viewer has to find in that document.
  const NumberReader reader;
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  auto second = bn::test::viewer::Short(12);
  second.blocks[0].pieces.insert(second.blocks[0].pieces.begin(), bn::test::BookAnchor("two"));
  fixture.Book("book", {bn::test::viewer::Short(40), second}, 700, {}, {},
               {.title = "",
                .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"},
                             {.depth = 0, .document = 1, .id = "two", .label = "two"}}});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  ASSERT_EQ(reader.Read(fixture), "2/5") << fixture.AllLines();
  fixture.Settle();
  ShowInSize(fixture, "Small");
  const std::string number = reader.Read(fixture);
  EXPECT_TRUE(number.starts_with("1/")) << number << "\n" << fixture.AllLines();
}

// Opens a book of one chapter at its entry "part", and closes the menu in the
// small size with a clock that moves on by `step` at each reading. Returns how
// long it took to show the page.
std::uint64_t ShowPartInSmall(Fixture& fixture, const bn::test::BookChapter& chapter, std::uint64_t step) {
  fixture.pageChrome = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {chapter}, 700, {}, {},
               {.title = "", .contents = {{.depth = 0, .document = 0, .id = "part", .label = "part"}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_TRUE(fixture.Choose({"Contents", "part"})) << fixture.AllLines();
  EXPECT_TRUE(fixture.ChooseText("Size", "Small", true));
  fixture.Go(Button::kBack);
  fixture.sink.received.clear();
  fixture.clock.step = step;
  const std::uint64_t began = fixture.clock.now;
  fixture.Press(Button::kBack);
  fixture.TickUntilShown();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  return fixture.clock.now - began;
}

TEST(BookViewer, WaitsInAnotherSizeOnlyForACountThatWillFinishInTime) {
  // A chapter of 500 pages, entered on its third page, its twelfth, which the
  // count reaches after more than kJudgeCountUs, or its 301st.
  struct Case {
    std::uint32_t part;
    std::uint64_t step;
    bool counted;
    bool whole;
  };
  constexpr std::uint32_t kNear = (2 * 8) + 3;
  constexpr std::uint32_t kLater = (11 * 8) + 3;
  constexpr std::uint32_t kFar = (300 * 8) + 3;
  for (const Case& one : {Case{.part = kFar, .step = 0, .counted = true, .whole = true},
                          Case{.part = kNear, .step = 500, .counted = true, .whole = false},
                          Case{.part = kLater, .step = 500, .counted = true, .whole = false},
                          Case{.part = kFar, .step = 500, .counted = false, .whole = false}}) {
    SCOPED_TRACE(std::to_string(one.part) + " at " + std::to_string(one.step));
    Fixture fixture;
    auto text = bn::test::viewer::Short(std::size_t{500} * 8);
    text.blocks[one.part].pieces.insert(text.blocks[one.part].pieces.begin(), bn::test::BookAnchor("part"));
    const std::uint64_t took = ShowPartInSmall(fixture, text, one.step);
    if (one.counted) {
      EXPECT_LT(fixture.viewer->First().block, one.part);
    } else {
      // The page begins with the line, as if it had not waited.
      EXPECT_EQ(fixture.viewer->First().block, one.part);
    }
    EXPECT_EQ(fixture.Said("pages, counted in"), one.whole);
    EXPECT_LT(took, bn::reader::PagePreparation::kCountFirstUs);
  }
}

TEST(BookViewer, StopsWaitingInALongParagraphThatGivesNoSignOfHowFarTheCountIs) {
  // One paragraph of many pages, nearly as long as a block may be: no block
  // says how much of it is left.
  std::string half;
  for (int word = 0; word < 800; ++word) {
    half += "abcd ";
  }
  bn::test::BookChapter chapter;
  chapter.blocks.push_back(bn::test::BookParagraph(half));
  chapter.blocks[0].pieces.push_back(bn::test::BookAnchor("part"));
  chapter.blocks[0].pieces.push_back(bn::test::BookText(half));
  Fixture fixture;
  static_cast<void>(ShowPartInSmall(fixture, chapter, 20'000));
  // The page begins with the line that holds the place.
  EXPECT_LE(fixture.viewer->First().into, half.size());
  EXPECT_GT(fixture.viewer->First().into + 60, half.size());
  EXPECT_FALSE(fixture.Said("pages, counted in"));
}

TEST(BookViewer, ReturnsToTheCountedPagesFromAPageThatBeginsBetweenThem) {
  // The entry's page begins with its heading, at paragraph 11, between the pages
  // counted from 8 and 16.
  const NumberReader reader(true);
  Fixture fixture;
  EnablePageIndex(fixture);
  auto text = bn::test::viewer::Short(28);
  text.blocks[11].pieces.insert(text.blocks[11].pieces.begin(), bn::test::BookAnchor("part"));
  fixture.Book("book", {text}, 700, {}, {},
               {.title = "",
                .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"},
                             {.depth = 0, .document = 0, .id = "part", .label = "two"}}});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Contents", "two"})) << fixture.AllLines();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 11+0");
  // Up shows the counted page that holds the paragraph above.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 8+0");
  // So does opening the book again where it was left between counted pages.
  ASSERT_TRUE(fixture.Choose({"Contents", "two"})) << fixture.AllLines();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 11+0");
  fixture.Wait(bn::reader::BookViewer::kSaveAfterUs + 20000);
  fixture.Start();
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 8+0") << fixture.AllLines();
  EXPECT_EQ(reader.Read(fixture), "2/2");
}

TEST(BookViewer, UsesTheLastHeadingInReadingOrderAcrossAnUntitledFile) {
  const NumberReader reader(true);
  Fixture fixture;
  EnablePageIndex(fixture);
  // The TOC lists the later anchor first. A missing anchor cannot
  // displace a placed entry at the start of the document.
  fixture.Book("book", {OneLineAPage(4, 2), OneLineAPage(2)}, 700, {}, {},
               {.title = "",
                .contents = {{.depth = 0, .document = 0, .id = "part", .label = "two"},
                             {.depth = 0, .document = 0, .id = "", .label = "first"},
                             {.depth = 0, .document = 0, .id = "missing", .label = "missing"}}});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_EQ(reader.Read(fixture), "3/4");
  // The three glyphs of "3/4" followed by "two".
  EXPECT_EQ(fixture.PicturesAt(kFootTop, 150).size(), 6U);
}

TEST(BookViewer, CountsOnlyReadablePagesAcrossEmptyFilesAndARefusedDocument) {
  const NumberReader reader(true);
  Fixture fixture;
  EnablePageIndex(fixture);
  BookChapter refused;
  refused.state = bn::epub::ChapterState::kRefused;
  fixture.Book("book", {OneLineAPage(3), BookChapter{}, refused, OneLineAPage(2), OneLineAPage(4)}, 700, {}, {},
               {.title = "",
                .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"},
                             {.depth = 0, .document = 4, .id = "", .label = "two"}}});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(reader.Read(fixture), "2/5") << fixture.AllLines();
}

TEST(BookViewer, WaitsForAnUnimportedContinuationBeforeShowingASectionTotal) {
  const NumberReader reader(true);
  for (const bool settled : {false, true}) {
    for (const bool lend : {false, true}) {
      Fixture fixture;
      EnablePageIndex(fixture);
      fixture.giveUpMemory = lend;
      fixture.importAhead = bn::reader::BookViewer::ImportReach::kRestOfBook;
      // Four paragraphs per page. 600 of the longer paragraphs also
      // settle the body class before the remaining document arrives.
      const std::size_t paragraphs = settled ? 600 : 24;
      auto files = bn::test::BookOfChapters(2, paragraphs, settled ? "xx xx xx xx" : "xx");
      bn::test::AddContents(files, {{.label = "one", .target = "text/c0.xhtml"}});
      fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
      fixture.EpubBook("book", "/books/book.epub", 2, paragraphs, {0});
      fixture.Start();
      fixture.Settle();
      ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), 0U);
      fixture.Press(Button::kDown);
      fixture.TickUntilShown();
      EXPECT_TRUE(reader.Read(fixture).empty()) << fixture.AllLines();
      fixture.Settle();
      fixture.Wait(bn::reader::BookViewer::kImportAheadAfterUs);
      ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
      EXPECT_EQ(fixture.Refreshes().size(), 2U);
      fixture.Press(Button::kDown);
      fixture.TickUntilShown();
      if (settled) {
        EXPECT_EQ(reader.Read(fixture), "3/300") << fixture.AllLines();
      } else {
        // Changing from an undetermined body class to serif invalidates
        // both counts. Neither number may come from the old layout.
        EXPECT_TRUE(reader.Read(fixture).empty());
        fixture.Settle();
        fixture.Press(Button::kDown);
        fixture.TickUntilShown();
        EXPECT_EQ(reader.Read(fixture), "4/12") << fixture.AllLines();
      }
    }
  }
}

TEST(BookViewer, ShowsNoSectionTotalWhereOnlyTheStartOfTheNextDocumentIsImported) {
  const NumberReader reader(true);
  Fixture fixture;
  EnablePageIndex(fixture);
  // The section has a document of 600 paragraphs, which settles the body class,
  // and a long one.
  auto files = bn::test::BookOfChapters(2, 600, "xx xx xx xx");
  bn::test::AddContents(files, {{.label = "one", .target = "text/c0.xhtml"}});
  for (auto& file : files) {
    if (file.name == "OPS/text/c1.xhtml") {
      std::string more;
      for (int i = 0; i < 4000; ++i) {
        more += "<p>xx xx xx xx</p>\n";
      }
      file.contents.insert(file.contents.find("<p>"), more);
    }
  }
  fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
  fixture.EpubBook("book", "/books/book.epub", 2, 600, {0});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  ASSERT_EQ(fixture.StateOf("book", 1), bn::epub::ChapterState::kStarted) << fixture.AllLines();
  fixture.Go(Button::kLeft);
  ASSERT_EQ(fixture.viewer->Chapter(), 0U);
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(reader.Read(fixture), "") << fixture.AllLines();
}

TEST(BookViewer, ALongSectionReleasesTheWorkspaceForAnIllustratedPage) {
  const NumberReader reader(true);
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.giveUpMemory = true;
  const auto path = Fixture::EpubOf("book");
  const std::vector<bn::test::PictureFile> files = {
      {.name = "image.png", .bytes = bn::test::viewer::LevelsPng(40, 30)}};
  fixture.storage.Put(path, bn::test::PictureEpub(files));
  bn::epub::BundleBook book;
  std::vector<bn::epub::BundleFile> records;
  ASSERT_TRUE(bn::test::DescribeEpub(fixture.storage, path, files, book, records));
  auto first = OneLineAPage(5);
  first.blocks[2] = bn::test::BookPictureBlock(0, 40, 30, first.blocks[2].style);
  ASSERT_TRUE(
      bn::test::WriteBundle(fixture.storage, Fixture::BundleOf("book"), {first, OneLineAPage(2000)}, 700, book, records,
                            {}, {.title = "", .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"}}}));
  fixture.Start();
  fixture.TickUntilShown();
  fixture.clock.step = 10'000;
  fixture.Settle();
  ASSERT_NE(fixture.switcher->WorkspaceBytes(), 0U);
  fixture.clock.step = 0;
  fixture.Go(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  fixture.Settle();
  EXPECT_GE(bn::test::viewer::PictureTop(fixture, kMargin, 40, 30), 0) << fixture.AllLines();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(reader.Read(fixture), "4/2005") << fixture.AllLines();
}

TEST(BookViewer, PausesALongContinuationAndResumesAfterTurningThePage) {
  const NumberReader reader(true);
  Fixture fixture;
  fixture.giveUpMemory = true;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(4), OneLineAPage(2000)}, 700, {}, {},
               {.title = "", .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"}}});
  fixture.Start();
  fixture.TickUntilShown();
  fixture.clock.step = 10'000;
  fixture.Settle();
  EXPECT_TRUE(fixture.viewer->Idle());
  EXPECT_EQ(fixture.Refreshes().size(), 1U);
  fixture.clock.step = 0;
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_TRUE(reader.Read(fixture).empty());
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(reader.Read(fixture), "3/2004") << fixture.AllLines();
}

TEST(BookViewer, CountsASectionLongerThanTheCacheOfDocumentTotals) {
  const NumberReader reader(true);
  Fixture fixture;
  fixture.giveUpMemory = true;
  EnablePageIndex(fixture);
  std::vector<BookChapter> documents(21, OneLineAPage(1));
  documents.front() = OneLineAPage(3);
  fixture.Book("book", documents, 700, {}, {},
               {.title = "", .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"}}});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(reader.Read(fixture), "2/23") << fixture.AllLines();
}

TEST(BookViewer, KeepsBothSectionBoundariesWhenSparseStartsUseTheSameSlot) {
  const NumberReader reader;
  Fixture fixture;
  fixture.image = ImageWithDigits();
  fixture.pageChrome = true;
  fixture.drawAhead = true;
  fixture.clock.step = 0;
  auto chapter = OneLineAPage(1100, 5);
  chapter.blocks[1021].pieces.insert(chapter.blocks[1021].pieces.begin(), bn::test::BookAnchor("end"));
  fixture.Book("book", {chapter}, 700, {}, {},
               {.title = "",
                .contents = {{.depth = 0, .document = 0, .id = "part", .label = "one"},
                             {.depth = 0, .document = 0, .id = "end", .label = "two"}}});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Contents", "one"})) << fixture.AllLines();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(reader.Read(fixture), "2/1016") << fixture.AllLines();
}

TEST(BookViewer, SavesSparseHeadingRanksAndRecoversFromDamagedHints) {
  const NumberReader reader(true);
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.giveUpMemory = true;
  fixture.clock.step = 0;
  fixture.Book("book", {OneLineAPage(1100, 501)}, 700, {}, {},
               {.title = "", .contents = {{.depth = 0, .document = 0, .id = "part", .label = "two"}}});
  fixture.Start();
  fixture.Settle();
  const auto path = Fixture::BundleOf("book") + ".toc";
  ASSERT_EQ(fixture.storage.Contents(path).size(), 512U) << fixture.AllLines();
  fixture.storage.written.clear();
  fixture.Start();
  fixture.TickUntilShown();
  EXPECT_EQ(reader.Read(fixture), "1/501");
  fixture.Settle();
  EXPECT_TRUE(std::ranges::none_of(fixture.storage.written, [&](const auto& r) { return r.path == path; }));
  fixture.storage.entries.at(path).data[10] ^= 1U;
  fixture.Start();
  fixture.TickUntilShown();
  EXPECT_TRUE(reader.Read(fixture).empty());
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(reader.Read(fixture), "2/501");
}

TEST(BookViewer, PageIndexRestoresTheFirstFooterOnReturnAndRestartWithoutRewriting) {
  const NumberReader reader(true);
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(10), OneLineAPage(3)});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(IndexFiles(fixture).size(), 1U) << fixture.AllLines();
  fixture.Go(Button::kRight);
  fixture.storage.written.clear();
  fixture.storage.reads.clear();
  fixture.Press(Button::kLeft);
  fixture.TickUntilShown();
  EXPECT_EQ(reader.Read(fixture), "1/10") << fixture.AllLines();
  fixture.Settle();
  EXPECT_EQ(Transfers(fixture.storage.reads), 2U);
  EXPECT_EQ(Transfers(fixture.storage.written), 0U);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1: 10 pages, counted in").size(), 1U);
  fixture.Go(Button::kDown);
  fixture.Wait(bn::reader::BookViewer::kSaveAfterUs + 1000);
  fixture.Stop();
  fixture.storage.PowerOff();
  fixture.storage.PowerOn();
  fixture.sink.received.clear();
  fixture.Start();
  fixture.TickUntilShown();
  EXPECT_EQ(reader.Read(fixture), "2/10") << fixture.AllLines();
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("restored 10 pages"));
  EXPECT_FALSE(fixture.Said("counted in"));
  EXPECT_EQ(Transfers(fixture.storage.written), 0U);
}

TEST(BookViewer, PageIndexKeepsBothSizesAndChecksFontIdentity) {
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(7)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  ASSERT_EQ(IndexFiles(fixture).size(), 2U) << fixture.AllLines();
  fixture.storage.written.clear();
  ASSERT_TRUE(fixture.ChooseText("Size", "Large"));
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1: restored 7 pages").size(), 2U);
  EXPECT_EQ(Transfers(fixture.storage.written), 0U);
  fixture.Stop();
  fixture.image = bn::test::WithLines(ImageWithDigits(), {}, 17);
  fixture.StartAgain();
  EXPECT_TRUE(fixture.Said("7 pages, counted in"));
  EXPECT_EQ(IndexFiles(fixture).size(), 3U);
}

TEST(BookViewer, PageIndexSkipsUnidentifiedFontsAndTours) {
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(7)});
  fixture.image = ImageWithDigits();
  fixture.Start();
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("7 pages, counted in"));
  EXPECT_TRUE(IndexFiles(fixture).empty());
  fixture.Stop();
  EnablePageIndex(fixture);
  fixture.tour = true;
  fixture.StartAgain();
  EXPECT_TRUE(IndexFiles(fixture).empty());
}

TEST(BookViewer, PageIndexRequiresTheSameContentEvenAtTheSamePathAndBlockCount) {
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(10)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Said("10 pages, counted in"));
  fixture.Stop();
  fixture.Book("book", {bn::test::viewer::Short(10)});
  fixture.StartAgain();
  EXPECT_FALSE(fixture.Said("restored"));
  EXPECT_FALSE(fixture.Said("page boundaries changed"));
  EXPECT_TRUE(fixture.Said("2 pages, counted in")) << fixture.AllLines();
  fixture.StartAgain();
  EXPECT_TRUE(fixture.Said("restored 2 pages"));
}

TEST(BookViewer, PageIndexRejectsContradictoryBoundariesAndReplacesOnlyTheBadCount) {
  const NumberReader reader(true);
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(10), OneLineAPage(3)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.Stop();
  const auto paths = IndexFiles(fixture);
  ASSERT_EQ(paths.size(), 1U);
  auto& bytes = fixture.storage.entries.at(paths.front()).data;
  // Keep a valid checksum and increasing starts but move the start of
  // page two a character forward. The first Down page exposes the error.
  constexpr std::size_t kRecord = 1024;
  ASSERT_GE(bytes.size(), kRecord + 512);
  bytes[kRecord + 32] += 1;
  bn::core::StoreLe32(bytes, kRecord + 508, bn::core::Crc32(std::span(bytes).subspan(kRecord, 508)));
  fixture.sink.received.clear();
  fixture.Start();
  fixture.TickUntilShown();
  EXPECT_EQ(reader.Read(fixture), "");
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("page boundaries changed")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("10 pages, counted in"));
  fixture.Go(Button::kRight);
  EXPECT_TRUE(fixture.Said("restored 3 pages"));
  fixture.StartAgain();
  EXPECT_TRUE(fixture.Said("restored 10 pages"));
}

TEST(BookViewer, PageIndexRestoresSparseStartsWithoutCountingOrCheckingEveryBlock) {
  const NumberReader reader(true);
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(5762)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Said("5762 pages, counted in")) << fixture.AllLines();
  fixture.storage.reads.clear();
  fixture.storage.written.clear();
  fixture.StartAgain();
  ASSERT_TRUE(fixture.Said("restored 5762 pages")) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("counted in"));
  EXPECT_EQ(Transfers(fixture.storage.reads), 8U);
  EXPECT_LT(fixture.storage.reads.size(), 100U);
  EXPECT_EQ(Transfers(fixture.storage.written), 0U);
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(reader.Read(fixture), "2/5762");
}

TEST(BookViewer, PageIndexReadFailureFallsBackAndSaveFailureKeepsTheLiveCount) {
  const NumberReader reader(true);
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(10)});
  fixture.Start();
  fixture.Settle();
  fixture.storage.reads.clear();
  fixture.storage.written.clear();
  fixture.Start();
  for (int i = 0; i < 2000 && Transfers(fixture.storage.reads) == 0; ++i) {
    fixture.display.busy = false;
    fixture.switcher->Tick();
  }
  ASSERT_EQ(Transfers(fixture.storage.reads), 1U);
  fixture.storage.failReadAfter = 0;
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("could not load page count"));
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1: 10 pages, counted in").size(), 2U);
  EXPECT_EQ(Transfers(fixture.storage.written), 0U);
  fixture.Stop();
  fixture.storage.failWrites = bn::core::StorageStatus::kNoSpace;
  fixture.image = bn::test::WithLines(ImageWithDigits(), {}, 1);
  fixture.StartAgain();
  ASSERT_TRUE(fixture.Said("could not save page count")) << fixture.AllLines();
  EXPECT_EQ(Transfers(fixture.storage.written), 1U);
  fixture.storage.failWrites = bn::core::StorageStatus::kOk;
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(reader.Read(fixture), "2/10");
  fixture.Settle();
  EXPECT_EQ(Transfers(fixture.storage.written), 1U);
}

TEST(BookViewer, PageIndexLetsAPressAndADuePlaceSaveGoFirst) {
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(10), OneLineAPage(3)});
  fixture.Start();
  for (int i = 0; i < 2000 && Transfers(fixture.storage.written) == 0; ++i) {
    fixture.display.busy = false;
    fixture.switcher->Tick();
  }
  ASSERT_EQ(Transfers(fixture.storage.written), 1U);
  fixture.Press(Button::kRight);
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_EQ(Transfers(fixture.storage.written), 1U);
  fixture.clock.now += bn::reader::BookViewer::kSaveAfterUs + 1000;
  fixture.display.busy = false;
  fixture.switcher->Tick();
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 1U);
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("3 pages, counted in"));
  fixture.Go(Button::kLeft);
  EXPECT_TRUE(fixture.Said("restored 10 pages")) << fixture.AllLines();
}

void StartWithPendingCount(Fixture& fixture) {
  fixture.Start();
  for (int i = 0; i < 2000 && !fixture.Said("10 pages, counted in"); ++i) {
    fixture.display.busy = false;
    fixture.switcher->Tick();
  }
  ASSERT_TRUE(fixture.Said("10 pages, counted in"));
  ASSERT_EQ(Transfers(fixture.storage.written), 0U);
}

void AskForBooks(Fixture& fixture) {
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kUp);
  fixture.Press(Button::kConfirm);
}

TEST(BookViewer, PageIndexSavesUnderTheOriginalBookWhileOpeningAnotherAtTheSameChapter) {
  const NumberReader reader(true);
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("a", {OneLineAPage(10)});
  fixture.Book("b", {OneLineAPage(3)});
  StartWithPendingCount(fixture);
  AskForBooks(fixture);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kConfirm);
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.BookPlace(), 1U) << fixture.AllLines();
  EXPECT_TRUE(reader.Read(fixture).empty());
  EXPECT_EQ(Transfers(fixture.storage.written), 0U);
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("3 pages, counted in"));
  EXPECT_EQ(IndexFiles(fixture).size(), 2U);
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(reader.Read(fixture), "2/3");
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Books", "a"}));
  EXPECT_TRUE(fixture.Said("restored 10 pages")) << fixture.AllLines();
}

TEST(BookViewer, PageIndexReleasesTheBufferWhenThePreviousBooksSaveFails) {
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("a", {OneLineAPage(10)});
  fixture.Book("b", {OneLineAPage(3)});
  StartWithPendingCount(fixture);
  fixture.viewer->BeginReading("b.epub");
  fixture.TickUntilShown();
  fixture.storage.failWriteAfter = 0;
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: could not save page count").size(), 1U);
  EXPECT_TRUE(fixture.Said("3 pages, counted in")) << fixture.AllLines();
  fixture.Stop();
  fixture.StartAgain();
  ASSERT_TRUE(fixture.Choose({"Books", "b"}));
  EXPECT_TRUE(fixture.Said("restored 3 pages")) << fixture.AllLines();
}

TEST(BookViewer, PageIndexDropsThePreviousCardsSaveWhenRetryingABook) {
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("a", {OneLineAPage(10)});
  StartWithPendingCount(fixture);
  fixture.storage.TakeOut();
  fixture.viewer->BeginReading("b.epub");
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.viewer->PageNote(), bn::reader::BookViewer::Note::kBookNotOpened);
  Fixture replacement;
  replacement.Book("b", {OneLineAPage(3)});
  fixture.storage.entries.swap(replacement.storage.entries);
  fixture.storage.PutBack();
  // Close the menu on the note before the next idle turn to retry the card.
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kBack);
  fixture.Settle();
  ASSERT_TRUE(fixture.Said("3 pages, counted in")) << fixture.AllLines();
  EXPECT_EQ(IndexFiles(fixture).size(), 1U);
}

TEST(BookViewer, PageIndexFinishesAnOpenSaveAcrossASizeChange) {
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(10)});
  StartWithPendingCount(fixture);
  for (int turn = 0; turn < 100 && Transfers(fixture.storage.written) == 0; ++turn) {
    fixture.switcher->Tick();
  }
  ASSERT_EQ(Transfers(fixture.storage.written), 1U);
  // Open Text, move to Size and choose Small before the next idle turn.
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kLeft);
  fixture.Press(Button::kBack);
  fixture.Press(Button::kBack);
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.viewer->Size(), 20U) << fixture.AllLines();
  // The page waits for the save, to count in the memory that the save holds.
  EXPECT_GT(Transfers(fixture.storage.written), 1U);
  EXPECT_EQ(IndexFiles(fixture).size(), 1U);
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1: 10 pages, counted in").size(), 2U);
  ASSERT_TRUE(fixture.ChooseText("Size", "Large"));
  EXPECT_TRUE(fixture.Said("restored 10 pages")) << fixture.AllLines();
}

TEST(BookViewer, ShowsThePageBeforeAChapterWithoutWaitingForASave) {
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(3), OneLineAPage(10)});
  fixture.Start();
  fixture.Settle();
  fixture.storage.written.clear();
  fixture.Press(Button::kRight);
  for (int turn = 0; turn < 2000 && Transfers(fixture.storage.written) == 0; ++turn) {
    fixture.display.busy = false;
    fixture.switcher->Tick();
  }
  ASSERT_TRUE(fixture.Said("10 pages, counted in")) << fixture.AllLines();
  ASSERT_EQ(Transfers(fixture.storage.written), 1U);
  fixture.Press(Button::kUp);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 2+0") << fixture.AllLines();
  EXPECT_EQ(Transfers(fixture.storage.written), 1U);
  // The save goes on once the page is shown.
  fixture.Settle();
  fixture.Go(Button::kRight);
  EXPECT_TRUE(fixture.Said("restored 10 pages")) << fixture.AllLines();
}

TEST(BookViewer, PageIndexFinishesInTheLibraryAndItsSettingsBeforeSleep) {
  for (const bool settings : {false, true}) {
    SCOPED_TRACE(settings ? "in the settings" : "in the library");
    Fixture fixture;
    EnablePageIndex(fixture);
    fixture.Book("book", {OneLineAPage(10)});
    StartWithPendingCount(fixture);
    AskForBooks(fixture);
    if (settings) {
      fixture.Press(Button::kRight);
    }
    const auto there = [&fixture, settings] {
      return settings ? fixture.switcher->Settings() != nullptr : fixture.switcher->Library() != nullptr;
    };
    for (int turn = 0; turn < 2000 && !there(); ++turn) {
      fixture.display.busy = false;
      fixture.switcher->Tick();
    }
    ASSERT_TRUE(there());
    ASSERT_EQ(Transfers(fixture.storage.written), 0U);
    for (int turn = 0; turn < 2000 && Transfers(fixture.storage.written) == 0; ++turn) {
      fixture.display.busy = false;
      fixture.switcher->Tick();
    }
    ASSERT_EQ(Transfers(fixture.storage.written), 1U);
    EXPECT_TRUE(there());
    EXPECT_TRUE(fixture.switcher->WorkWaiting());
    EXPECT_FALSE(fixture.switcher->Idle());
    fixture.switcher->Sleep();
    fixture.Settle();
    ASSERT_TRUE(fixture.switcher->Resting());
    fixture.Stop();
    fixture.storage.PowerOff();
    fixture.storage.PowerOn();
    fixture.StartAgain();
    EXPECT_TRUE(fixture.Said("restored 10 pages")) << fixture.AllLines();
  }
}

TEST(BookViewer, PageIndexFinishesAPendingSaveBeforeSleepAfterSavingThePlace) {
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(10)});
  StartWithPendingCount(fixture);
  fixture.storage.written.clear();
  fixture.viewer->Sleep();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  ASSERT_FALSE(fixture.storage.written.empty());
  EXPECT_EQ(fixture.storage.written.front().path, Fixture::PlaceOf("book"));
  EXPECT_GT(Transfers(fixture.storage.written), 0U);
  fixture.Stop();
  fixture.storage.PowerOff();
  fixture.storage.PowerOn();
  fixture.StartAgain();
  EXPECT_TRUE(fixture.Said("restored 10 pages")) << fixture.AllLines();
}

TEST(BookViewer, PageIndexDropsAPartialLookupOnAChapterChange) {
  const NumberReader reader(true);
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(121), OneLineAPage(3)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.storage.reads.clear();
  fixture.storage.written.clear();
  fixture.sink.received.clear();
  fixture.Press(Button::kLeft);
  for (int i = 0; i < 2000 && Transfers(fixture.storage.reads) < 2; ++i) {
    fixture.display.busy = false;
    fixture.switcher->Tick();
  }
  ASSERT_EQ(Transfers(fixture.storage.reads), 2U);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_FALSE(fixture.Said("restored 121 pages")) << fixture.AllLines();
  fixture.Press(Button::kLeft);
  fixture.TickUntilShown();
  EXPECT_EQ(reader.Read(fixture), "1/121");
  fixture.Settle();
  EXPECT_EQ(Transfers(fixture.storage.written), 0U);
}

TEST(BookViewer, PageIndexProfilesTheLookupAndSaveSeparatelyFromCounting) {
  Fixture fixture;
  EnablePageIndex(fixture);
  fixture.Book("book", {OneLineAPage(10)});
  fixture.Start();
  bn::test::TraceFixture<1024> captured;
  std::array<bn::core::TraceRecord, 1024> records{};
  const auto drain = [&] { return std::span{records}.first(captured.tracer.Drain(records)); };
  fixture.Settle();
  const auto cold = drain();
  EXPECT_EQ(std::ranges::count(cold, bn::reader::kSpanViewerSaveCount, &bn::core::TraceRecord::id) > 0,
            BN_TRACE_LEVEL >= 3);
  EXPECT_EQ(std::ranges::count(cold, bn::reader::kSpanViewerCount, &bn::core::TraceRecord::id) > 0,
            BN_TRACE_LEVEL >= 3);
  fixture.StartAgain();
  const auto warm = drain();
  // Open, directory, record. No further visits for the next page.
  EXPECT_EQ(std::ranges::count(warm, bn::reader::kSpanViewerLoadCount, &bn::core::TraceRecord::id),
            BN_TRACE_LEVEL >= 3 ? 3 : 0);
  EXPECT_EQ(std::ranges::count(warm, bn::reader::kSpanViewerSaveCount, &bn::core::TraceRecord::id), 0);
  EXPECT_EQ(std::ranges::count(warm, bn::reader::kSpanViewerCount, &bn::core::TraceRecord::id), 0);
}

TEST(BookViewer, NumbersThePagesOfAChapterOfMoreThanItKeepsTheBeginningOf) {
  // A chapter of 2,000 pages, of which the count keeps where every fourth
  // begins, and an entry of the contents that leads to its page 1,502, which is
  // not one of those.
  const NumberReader reader;
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {OneLineAPage(2000, 1501)}, 700, {}, {},
               {.title = "", .contents = {{.depth = 0, .document = 0, .id = "part", .label = "part"}}});
  fixture.Start();
  EXPECT_EQ(reader.Settle(fixture, "none"), "");
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1: 2000 pages, counted in").size(), 1U);
  EXPECT_EQ(fixture.Refreshes().size(), 1U);
  // Each page turned has its number when it is first shown, over several of the
  // stretches whose pages the viewer lays out again.
  for (std::uint32_t page = 1; page < 30; ++page) {
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    ASSERT_EQ(fixture.viewer->First().block, page);
    ASSERT_EQ(reader.Read(fixture), std::to_string(page + 1) + "/1501");
    fixture.Settle();
  }
  for (std::uint32_t page = 28; page > 10; --page) {
    fixture.Press(Button::kUp);
    fixture.TickUntilShown();
    ASSERT_EQ(fixture.viewer->First().block, page);
    ASSERT_EQ(reader.Read(fixture), std::to_string(page + 1) + "/1501");
    fixture.Settle();
  }
  EXPECT_EQ(fixture.Refreshes().size(), 48U);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1: 2000 pages").size(), 1U);
  // The jump lands between kept starts. Only the menu and the requested
  // page refresh the panel. The page after it is ready with its number.
  const std::size_t before = fixture.Refreshes().size();
  ASSERT_TRUE(fixture.Choose({"Contents", "part"})) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->First().block, 1501U);
  EXPECT_EQ(fixture.Refreshes().size(), before + 3);
  EXPECT_TRUE(fixture.Said("found nearby page numbers in"));
  for (const std::uint32_t page : {1502U, 1503U, 1504U}) {
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    ASSERT_EQ(fixture.viewer->First().block, page);
    ASSERT_EQ(reader.Read(fixture), std::to_string(page + 1 - 1501) + "/499");
    fixture.Settle();
  }
  EXPECT_EQ(fixture.Refreshes().size(), before + 6);
}

TEST(BookViewer, NumbersThePagesOfALongChapterThatBeginBetweenCountedPages) {
  // 1,500 counted pages of eight paragraphs, of which the count keeps every
  // second start. The entry leads to the fourth paragraph of page 1,201, and
  // every page from there on begins between two counted pages.
  const NumberReader reader;
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  constexpr std::uint32_t kPart = (1200 * 8) + 3;
  auto text = bn::test::viewer::Short(std::size_t{1500} * 8);
  text.blocks[kPart].pieces.insert(text.blocks[kPart].pieces.begin(), bn::test::BookAnchor("part"));
  fixture.Book("book", {text}, 700, {}, {},
               {.title = "", .contents = {{.depth = 0, .document = 0, .id = "part", .label = "part"}}});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Said("1500 pages, counted in")) << fixture.AllLines();
  ASSERT_TRUE(fixture.Choose({"Contents", "part"})) << fixture.AllLines();
  ASSERT_EQ(fixture.viewer->First().block, kPart);
  // Each page has its number when it is first shown.
  for (std::uint32_t page = 2; page <= 20; ++page) {
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    ASSERT_EQ(fixture.viewer->First().block, kPart + ((page - 1) * 8));
    ASSERT_EQ(reader.Read(fixture), std::to_string(page) + "/299");
    fixture.Settle();
  }
  for (std::uint32_t page = 19; page > 1; --page) {
    fixture.Press(Button::kUp);
    fixture.TickUntilShown();
    ASSERT_EQ(fixture.viewer->First().block, kPart + ((page - 1) * 8));
    ASSERT_EQ(reader.Read(fixture), std::to_string(page) + "/299");
    fixture.Settle();
  }
}

TEST(BookViewer, NeverShowsAWrongNumberHoweverFastThePagesTurn) {
  // Presses with any number of the loop's turns between them, so that they
  // come while the viewer is at each part of its work ahead: the pages around
  // the page shown laid out again in part, or the page after drawn without its
  // number. A press can outrun the count and leave the number blank. The
  // chapters are short enough to reach their ends, and the longer keeps where
  // every fourth page begins.
  const NumberReader reader;
  // NOLINTNEXTLINE(bugprone-random-generator-seed): the same presses every run, so that a failure can be found again.
  std::mt19937 random(4);
  const auto draw = [&random](std::size_t below) { return static_cast<std::size_t>(random()) % below; };
  for (const std::size_t pages : {std::size_t{1027}, std::size_t{1930}}) {
    SCOPED_TRACE(pages);
    Fixture fixture;
    fixture.pageChrome = true;
    fixture.drawAhead = true;
    fixture.image = ImageWithDigits();
    fixture.Book("book", {OneLineAPage(pages, pages - 12)}, 700, {}, {},
                 {.title = "", .contents = {{.depth = 0, .document = 0, .id = "part", .label = "part"}}});
    fixture.Start();
    const auto split = pages - 12;
    std::string number = reader.Settle(fixture, "none");
    ASSERT_TRUE(number.empty());
    int numbered = 0;
    for (int round = 0; round < 120; ++round) {
      if (round == 60) {
        // From the chapter's start to its end.
        ASSERT_TRUE(fixture.Choose({"Contents", "part"})) << fixture.AllLines();
        number.clear();
      }
      const std::size_t presses = 1 + draw(6);
      const Button button = draw(5) < 3 ? Button::kDown : Button::kUp;
      for (std::size_t press = 0; press < presses; ++press) {
        fixture.Press(button);
        const std::size_t turns = draw(40);
        for (std::size_t turn = 0; turn < turns; ++turn) {
          const std::size_t shown = fixture.viewer->Shown();
          // A refresh lasts a few turns.
          fixture.display.busy = fixture.display.busy && draw(4) != 0;
          fixture.viewer->Tick();
          if (fixture.viewer->Shown() != shown) {
            number = reader.Read(fixture);
          }
        }
      }
      number = reader.Settle(fixture, number);
      if (!number.empty()) {
        ++numbered;
        const auto block = fixture.viewer->First().block;
        const auto expected = block < split ? std::to_string(block + 1) + "/" + std::to_string(split)
                                            : std::to_string(block + 1 - split) + "/12";
        ASSERT_EQ(number, expected) << "round " << round;
      }
    }
    EXPECT_GT(numbered, 0);
  }
}

void CheckRecoveryAfterReadFailure(bool restore) {
  // On the way back the count must recover earlier page starts. Fail only
  // its reads so a press can still reach the next page.
  const NumberReader reader(restore);
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.drawAhead = true;
  fixture.image = restore ? bn::test::WithLines(ImageWithDigits(), {}, 0) : ImageWithDigits();
  fixture.clock.step = 0;
  fixture.Book("book", {OneLineAPage(15360, 12015)}, 700, {}, {},
               {.title = "", .contents = {{.depth = 0, .document = 0, .id = "part", .label = "part"}}});
  fixture.Start();
  fixture.Settle();
  if (restore) {
    fixture.Start();
    fixture.Settle();
    ASSERT_TRUE(fixture.Said("restored 15360 pages")) << fixture.AllLines();
    fixture.storage.written.clear();
  }
  const std::string failed = "book: chapter 1: paused finding nearby page numbers at page ";
  ASSERT_TRUE(fixture.Choose({"Contents", "part"})) << fixture.AllLines();
  for (int page = 0; page < 300 && !fixture.Said(failed); ++page) {
    fixture.Press(Button::kUp);
    for (int quiet = 0, turn = 0; quiet < 10 && turn < 200000; ++turn) {
      fixture.storage.failReads = fixture.viewer->Counting();
      fixture.display.busy = false;
      fixture.viewer->Tick();
      quiet = fixture.viewer->WorkWaiting() || fixture.display.busy ? 0 : quiet + 1;
    }
  }
  fixture.storage.failReads = false;
  ASSERT_TRUE(fixture.Said(failed)) << fixture.AllLines();
  ASSERT_EQ(fixture.viewer->CurrentState(), State::kReady);
  // Even with a stopped clock, the failed lookup lets the viewer rest.
  EXPECT_FALSE(fixture.viewer->Counting());
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  EXPECT_EQ(fixture.LinesThatBegin(failed).size(), 1U);
  EXPECT_FALSE(fixture.Said("its pages are not counted"));
  // A turn lets the viewer fill gaps again, without counting from the start.
  const std::uint32_t block = fixture.viewer->First().block;
  fixture.Go(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->First().block, block + 2);
  const auto expected =
      block + 2 < 12015 ? std::to_string(block + 3) + "/12015" : std::to_string(block + 3 - 12015) + "/3345";
  EXPECT_EQ(reader.Read(fixture), expected);
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1: 15360 pages, counted in").size(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin(failed).size(), 1U);
  EXPECT_EQ(Transfers(fixture.storage.written), 0U);
}

TEST(BookViewer, KeepsTheCountWhenTheCardFailsWhileItLaysPagesOutAgain) { CheckRecoveryAfterReadFailure(false); }

TEST(BookViewer, PageIndexKeepsTheRestoredCountWhenALookupFails) { CheckRecoveryAfterReadFailure(true); }

TEST(BookViewer, ReusesTheEndsOfPagesFilledDownThroughLongParagraphs) {
  const NumberReader reader;
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  BookChapter chapter;
  std::string paragraph;
  for (int word = 0; word < 60; ++word) {
    paragraph += "xxxx ";
  }
  for (int i = 0; i < 1200; ++i) {
    chapter.blocks.push_back(BookParagraph(paragraph));
  }
  fixture.Book("book", {chapter});
  fixture.clock.step = 0;
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Said("4500 pages, counted in"));
  for (int page = 2; page <= 65; ++page) {
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    ASSERT_EQ(reader.Read(fixture), std::to_string(page) + "/4500");
    fixture.Settle();
  }
  EXPECT_EQ(fixture.Refreshes().size(), 65U);
  EXPECT_FALSE(fixture.Said("found nearby page numbers in"));
}

TEST(BookViewer, PausesALongCountUntilAnotherPageIsShown) {
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {OneLineAPage(2000)});
  fixture.Start();
  fixture.TickUntilShown();
  fixture.clock.step = 10'000;
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->Counting());
  EXPECT_TRUE(fixture.viewer->Idle());
  EXPECT_FALSE(fixture.Said("2000 pages, counted in"));
  EXPECT_EQ(fixture.Refreshes().size(), 1U);
  fixture.clock.step = 0;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("2000 pages, counted in"));
  EXPECT_EQ(fixture.Refreshes().size(), 2U);
}

}  // namespace
