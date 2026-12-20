#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "bundle_builder.h"
#include "core/input.h"
#include "epub/segment.h"
#include "reader/book_viewer.h"
#include "storage_fakes.h"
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
  NumberReader() {
    Fixture fixture;
    fixture.pageLines = true;
    fixture.drawAhead = true;
    fixture.image = ImageWithDigits();
    fixture.Book("book", {OneLineAPage(10)});
    fixture.Start();
    fixture.TickUntilShown();
    fixture.Settle();
    for (char digit = '2'; digit <= '9'; ++digit) {
      fixture.Press(Button::kDown);
      fixture.TickUntilShown();
      const std::vector<std::uint32_t> pictures = fixture.PicturesAt(kFootTop);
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
    for (const std::uint32_t picture : fixture.PicturesAt(kFootTop)) {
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

TEST(BookViewer, NumbersThePagesOfAChapterOfMoreThanItKeepsTheBeginningOf) {
  // A chapter of 2,000 pages, of which the count keeps where every fourth
  // begins, and an entry of the contents that leads to its page 1,502, which is
  // not one of those.
  const NumberReader reader;
  Fixture fixture;
  fixture.pageLines = true;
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
    ASSERT_EQ(reader.Read(fixture), std::to_string(page + 1) + "/2000");
    fixture.Settle();
  }
  for (std::uint32_t page = 28; page > 10; --page) {
    fixture.Press(Button::kUp);
    fixture.TickUntilShown();
    ASSERT_EQ(fixture.viewer->First().block, page);
    ASSERT_EQ(reader.Read(fixture), std::to_string(page + 1) + "/2000");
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
    ASSERT_EQ(reader.Read(fixture), std::to_string(page + 1) + "/2000");
    fixture.Settle();
  }
  EXPECT_EQ(fixture.Refreshes().size(), before + 6);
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
    fixture.pageLines = true;
    fixture.drawAhead = true;
    fixture.image = ImageWithDigits();
    fixture.Book("book", {OneLineAPage(pages, pages - 12)}, 700, {}, {},
                 {.title = "", .contents = {{.depth = 0, .document = 0, .id = "part", .label = "part"}}});
    fixture.Start();
    const std::string of = "/" + std::to_string(pages);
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
        ASSERT_EQ(number, std::to_string(fixture.viewer->First().block + 1) + of) << "round " << round;
      }
    }
    EXPECT_GT(numbered, 0);
  }
}

TEST(BookViewer, KeepsTheCountWhenTheCardFailsWhileItLaysPagesOutAgain) {
  // On the way back the count must recover earlier page starts. Fail only
  // its reads so a press can still reach the next page.
  const NumberReader reader;
  Fixture fixture;
  fixture.pageLines = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  fixture.clock.step = 0;
  fixture.Book("book", {OneLineAPage(15360, 12015)}, 700, {}, {},
               {.title = "", .contents = {{.depth = 0, .document = 0, .id = "part", .label = "part"}}});
  fixture.Start();
  fixture.Settle();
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
  EXPECT_EQ(reader.Read(fixture), std::to_string(block + 3) + "/15360");
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1: 15360 pages, counted in").size(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin(failed).size(), 1U);
}

TEST(BookViewer, ReusesTheEndsOfPagesFilledDownThroughLongParagraphs) {
  const NumberReader reader;
  Fixture fixture;
  fixture.pageLines = true;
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
  fixture.pageLines = true;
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
