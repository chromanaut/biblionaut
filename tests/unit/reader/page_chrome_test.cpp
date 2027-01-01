#include "reader/page_chrome.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "books/book_progress.h"
#include "books/book_shelf.h"
#include "books/chapter_titles.h"
#include "bundle_builder.h"
#include "core/byte_map.h"
#include "core/power.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "layout/reading_choices.h"
#include "settings/battery_level.h"
#include "ui/desk.h"
#include "ui/glyph_panel.h"
#include "viewer_fixture.h"

// PageChrome without the viewer: the height that its lines take, what they
// show, and when it reads the card. The BookViewer tests in
// book_viewer_page_chrome_test.cpp check the lines on the viewer's pages.

namespace {

using bn::reader::BatteryLevel;
using bn::reader::BookProgress;
using bn::reader::PageChrome;
using bn::test::BookChapter;
using bn::test::viewer::kMargin;
using bn::test::viewer::Short;

constexpr std::int32_t kPanelHeight = 400;
// The two lines use the smaller of the image's two sizes, 20, whose lines are
// 24 pixels high. Each takes that height and a third of it from the page's
// text.
constexpr std::int32_t kRoom = 32;
// The height at which the two lines leave the text exactly half of the panel.
constexpr std::int32_t kLeastHeight = (kPanelHeight / 2) + (2 * kRoom);

constexpr bn::core::BatteryModel kBatteryModel = {
    .capacityMah = 1000,
    .millivoltsAtTenths = {4000, 4010, 4020, 4030, 4040, 4050, 4060, 4070, 4080, 4090, 4100},
};
// Returns a battery whose voltage reads as 55% left. It has no percentage while
// it charges.
BatteryLevel Battery(bool charging) {
  BatteryLevel level(&kBatteryModel);
  level.Update({.countedOutMah = 0, .millivolts = 4055, .charging = charging, .chargeDone = false});
  return level;
}

// A PageChrome over a shelf, a desk, and the device of the viewer's tests.
struct Fixture {
  Fixture() {
    EXPECT_TRUE(desk.Start(device.stream, "test"));
    bn::layout::ReadingChoices choices;
    choices.size = 30;
    choices.pageWidth = 240 - (2 * kMargin);
    choices.pageHeight = kPanelHeight - (2 * kMargin);
    choices.pageMargin = kMargin;
    EXPECT_TRUE(desk.setting.Choose(choices));
  }

  // Writes the book `name`, whose contents have one entry, `part`, for its
  // first chapter.
  void Write(const std::string& name, const std::vector<BookChapter>& chapters, const std::string& title,
             const std::string& part) {
    device.Book(name, chapters, 700, {}, {},
                {.title = title, .contents = {{.depth = 0, .document = 0, .id = "", .label = part}}});
  }
  // Opens the book `name` on the shelf.
  void OnShelf(const std::string& name) {
    ASSERT_TRUE(shelf.BeginOpen(name + ".epub").empty());
    while (shelf.OpenStep()) {
    }
    ASSERT_TRUE(shelf.Opened());
  }
  void Open(const std::string& name) {
    OnShelf(name);
    chrome.BookOpened();
  }

  // Runs PageChrome's steps for the page of `chapter` that begins at `block`.
  // Returns the number of reads of the card.
  std::size_t WorkOut(std::size_t chapter, std::uint32_t block = 0) {
    const std::expected<bn::epub::BundleChapter, bn::epub::BundleStatus> record = shelf.Bundle().ReadChapter(chapter);
    if (!record) {
      ADD_FAILURE() << "the chapter's record could not be read";
      return 0;
    }
    const std::size_t before = device.storage.reads.size();
    chrome.Begin(chapter, *record, {.block = block});
    while (chrome.Step()) {
    }
    return device.storage.reads.size() - before;
  }

  void Draw(const PageChrome::Page& page) {
    desk.panel.Clear();
    chrome.Draw(page, desk.panel, kMargin);
  }

  // Returns the characters in the upper or lower half of the page, from left to
  // right, without spaces.
  std::string Text(bool upper) const {
    std::vector<bn::ui::GlyphPanel::Placed> placed;
    for (const auto& glyph : desk.panel.Glyphs()) {
      if ((glyph.y < kPanelHeight / 2) == upper) {
        placed.push_back(glyph);
      }
    }
    std::ranges::sort(placed, {}, &bn::ui::GlyphPanel::Placed::x);
    std::string text;
    for (const auto& glyph : placed) {
      text += LetterOf(glyph.picture);
    }
    return text;
  }
  std::string Head() const { return Text(true); }
  std::string Foot() const { return Text(false); }

  // Returns the character whose bitmap is at `picture` in the face of the two
  // lines.
  static constexpr std::string_view kLetters = "abcdefghijklmnopqrstuvwxyz0123456789~%/";
  char LetterOf(std::uint32_t picture) const {
    for (const char letter : kLetters) {
      bn::draw::Glyph glyph;
      if (desk.fonts.FaceAt(0).Find(static_cast<std::uint32_t>(letter), glyph) && glyph.pictureAt == picture) {
        return letter;
      }
    }
    return '?';
  }

  // Gives `device` an image whose faces have digits, and returns the image.
  static std::span<const std::uint8_t> WithDigits(bn::test::viewer::Fixture& device) {
    device.image = bn::test::viewer::ImageWithDigits();
    return device.image;
  }

  bn::test::viewer::Fixture device;
  bn::core::MemoryByteMap map{WithDigits(device)};
  bn::ui::Desk desk{device.planes, device.clock, map};
  bn::reader::BookShelf shelf{device.storage, device.clock, device.stream};
  PageChrome chrome{shelf, device.storage, desk.drawer};
};

TEST(PageChrome, TakesRoomUnlessTheTextWouldHaveLessThanHalfThePanel) {
  Fixture fixture;
  EXPECT_EQ(fixture.chrome.Room(), 0U);
  EXPECT_EQ(fixture.chrome.TakeRoom(kLeastHeight, kPanelHeight), kRoom);
  EXPECT_EQ(fixture.chrome.Room(), kRoom);
  EXPECT_EQ(fixture.chrome.TakeRoom(kLeastHeight - 1, kPanelHeight), 0U);
  EXPECT_EQ(fixture.chrome.Room(), 0U);
  fixture.chrome.Show(false);
  EXPECT_EQ(fixture.chrome.TakeRoom(kPanelHeight, kPanelHeight), 0U);
  fixture.chrome.Show(true);
  EXPECT_EQ(fixture.chrome.TakeRoom(kPanelHeight, kPanelHeight), kRoom);
}

TEST(PageChrome, ShowsTheBookAndTheBatteryAboveAndThePageItsPartAndTheShareBelow) {
  Fixture fixture;
  fixture.Write("book", {Short(10), Short(10)}, "a book", "one");
  fixture.Open("book");
  const BatteryLevel battery = Battery(false);
  fixture.chrome.UseBattery(&battery);
  fixture.chrome.TakeRoom(kLeastHeight, kPanelHeight);
  // The second chapter has no entry of its own, so its pages are in the first
  // chapter's part. 20 of the book's 40 characters come before it.
  fixture.WorkOut(1);
  fixture.Draw({.first = {}, .through = 10, .left = 10, .number = {{.page = 2, .pages = 3}}});
  EXPECT_EQ(fixture.Head(), "abook55%");
  EXPECT_EQ(fixture.Foot(), "2/3one75%");
  EXPECT_EQ(fixture.chrome.DrawnEntry(), 0U);
  EXPECT_EQ(fixture.chrome.DrawnProgress().chapterLeft, 10U);
  EXPECT_EQ(fixture.chrome.DrawnProgress().bookLeft, 10U);
  EXPECT_EQ(fixture.chrome.DrawnProgress().share, (BookProgress::Share{.percent = 75, .exact = true}));
}

TEST(PageChrome, LeavesOutWhatIsNotKnown) {
  Fixture fixture;
  fixture.Write("book", {Short(10)}, "a book", "one");
  fixture.Open("book");
  const BatteryLevel battery = Battery(true);
  fixture.chrome.UseBattery(&battery);
  fixture.chrome.TakeRoom(kLeastHeight, kPanelHeight);
  fixture.WorkOut(0);
  // Draw() does not keep values from the previous page.
  fixture.Draw({.first = {}, .through = 10, .left = 10, .number = {{.page = 1, .pages = 2}}});
  EXPECT_EQ(fixture.Foot(), "1/2one50%");
  fixture.Draw({.first = {}});
  EXPECT_EQ(fixture.Head(), "abook");
  EXPECT_EQ(fixture.Foot(), "one");
  EXPECT_FALSE(fixture.chrome.DrawnProgress().chapterLeft);
  EXPECT_FALSE(fixture.chrome.DrawnProgress().share);
}

TEST(PageChrome, MarksAShareOfABookWithAChapterToImportAsAnEstimate) {
  Fixture fixture;
  BookChapter waiting;
  waiting.imported = false;
  fixture.Write("book", {Short(10), waiting}, "a book", "one");
  fixture.Open("book");
  fixture.chrome.TakeRoom(kLeastHeight, kPanelHeight);
  fixture.WorkOut(0);
  fixture.Draw({.first = {}, .through = 10, .left = 10});
  const auto share = fixture.chrome.DrawnProgress().share;
  if (!share) {
    FAIL() << "no share";
  }
  EXPECT_FALSE(share->exact);
  EXPECT_EQ(fixture.Foot(), "one~" + std::to_string(share->percent) + "%");
}

TEST(PageChrome, WithoutRoomReadsAndDrawsNothingButRecordsWhatIsKnownOfThePage) {
  Fixture fixture;
  fixture.Write("book", {Short(10)}, "a book", "one");
  fixture.Open("book");
  EXPECT_EQ(fixture.WorkOut(0), 0U);
  fixture.Draw({.first = {}, .through = 12, .left = 8});
  EXPECT_FALSE(fixture.chrome.DrawnEntry());
  EXPECT_EQ(fixture.chrome.DrawnProgress().chapterLeft, 8U);

  // Once the titles are known, PageChrome records the page's entry even without
  // room for the lines.
  fixture.chrome.TakeRoom(kLeastHeight, kPanelHeight);
  EXPECT_GT(fixture.WorkOut(0), 0U);
  fixture.chrome.TakeRoom(kLeastHeight - 1, kPanelHeight);
  fixture.Draw({.first = {}, .through = 12, .left = 8});
  EXPECT_EQ(fixture.chrome.DrawnEntry(), 0U);
  EXPECT_EQ(fixture.chrome.DrawnProgress().chapterLeft, 8U);
  EXPECT_FALSE(fixture.chrome.DrawnProgress().share);
  EXPECT_TRUE(fixture.desk.panel.Glyphs().empty());
}

TEST(PageChrome, StopsWorkingOutTheShareOnceItHasNoRoom) {
  Fixture fixture;
  fixture.Write("book", {Short(10), Short(10)}, "a book", "one");
  fixture.Open("book");
  const std::expected<bn::epub::BundleChapter, bn::epub::BundleStatus> record = fixture.shelf.Bundle().ReadChapter(1);
  ASSERT_TRUE(record.has_value());
  fixture.chrome.TakeRoom(kLeastHeight, kPanelHeight);
  fixture.chrome.Begin(1, *record, {});
  fixture.chrome.TakeRoom(kLeastHeight - 1, kPanelHeight);
  while (fixture.chrome.Step()) {
  }
  EXPECT_EQ(fixture.chrome.Progress().RecordsRead(), 0U);
}

TEST(PageChrome, UsesThePlacesSavedForTheEntriesOfAChapter) {
  Fixture fixture;
  BookChapter chapter = Short(10);
  chapter.blocks[5].pieces.insert(chapter.blocks[5].pieces.begin(), bn::test::BookAnchor("part"));
  fixture.device.Book("book", {chapter}, 700, {}, {},
                      {.title = "a book", .contents = {{.depth = 0, .document = 0, .id = "part", .label = "one"}}});
  fixture.Open("book");
  // ChapterTitles saves the entry's place, as it does after an import.
  const std::expected<bn::epub::BundleChapter, bn::epub::BundleStatus> record = fixture.shelf.Bundle().ReadChapter(0);
  ASSERT_TRUE(record.has_value());
  bn::reader::ChapterTitles importers;
  importers.Begin(fixture.shelf.Bundle(), fixture.shelf.File(), 0, *record, {}, false);
  importers.UsePlaces(fixture.device.storage, fixture.shelf, true);
  while (importers.Step()) {
  }

  // From here on, the card returns a wrong byte in the chapter's id. The search
  // takes the last "part" in the bundle, because the contents hold the same id
  // before it. Without the saved place, an entry whose id is not found would be
  // at the chapter's start.
  const auto& bytes = fixture.device.storage.Contents(bn::test::viewer::Fixture::BundleOf("book"));
  const auto id = std::ranges::find_end(bytes, std::string_view("part"), {}, {},
                                        [](char letter) { return static_cast<std::uint8_t>(letter); });
  ASSERT_FALSE(id.empty());
  fixture.device.storage.spoiledByte = static_cast<std::uint32_t>(id.begin() - bytes.begin());
  fixture.Open("book");
  fixture.chrome.TakeRoom(kLeastHeight, kPanelHeight);
  fixture.WorkOut(0);
  fixture.Draw({.first = {}});
  EXPECT_EQ(fixture.Foot(), "");
  fixture.Draw({.first = {.block = 5}});
  EXPECT_EQ(fixture.Foot(), "one");
}

TEST(PageChrome, ReadsTheCardForAChapterOnceUntilTheTitlesAreForgotten) {
  Fixture fixture;
  fixture.Write("book", {Short(10), Short(10)}, "a book", "one");
  fixture.Open("book");
  fixture.chrome.TakeRoom(kLeastHeight, kPanelHeight);
  EXPECT_GT(fixture.WorkOut(1), 0U);
  EXPECT_EQ(fixture.WorkOut(1, 5), 0U);
  const std::uint64_t records = fixture.chrome.Progress().RecordsRead();
  EXPECT_GT(records, 0U);

  fixture.chrome.ForgetTitles();
  fixture.Draw({.first = {}, .through = 10});
  EXPECT_FALSE(fixture.chrome.DrawnEntry());
  EXPECT_EQ(fixture.Foot(), "75%");
  EXPECT_GT(fixture.WorkOut(1), 0U);
  fixture.Draw({.first = {}, .through = 10});
  EXPECT_EQ(fixture.Foot(), "one75%");
  // PageChrome reads no records again for the percentage.
  EXPECT_EQ(fixture.chrome.Progress().RecordsRead(), records);
}

TEST(PageChrome, ForgetsTheBookBeforeWhenAnotherIsOpened) {
  Fixture fixture;
  fixture.Write("first", {Short(10)}, "a book", "one");
  fixture.Write("second", {Short(10), Short(30)}, "other", "two");
  fixture.Open("first");
  fixture.chrome.TakeRoom(kLeastHeight, kPanelHeight);
  fixture.WorkOut(0);
  fixture.Open("second");
  // No text of the first book is left before PageChrome has worked on the
  // second.
  fixture.Draw({.first = {}, .through = 10});
  EXPECT_EQ(fixture.Head(), "other");
  EXPECT_EQ(fixture.Foot(), "");
  fixture.WorkOut(0);
  fixture.Draw({.first = {}, .through = 20});
  EXPECT_EQ(fixture.Foot(), "two25%");
}

TEST(PageChrome, HasNoBookTitleWhereTheCardFailsToReadIt) {
  Fixture fixture;
  fixture.Write("first", {Short(10)}, "a book", "one");
  fixture.Write("second", {Short(10)}, "other", "two");
  fixture.Open("first");
  fixture.chrome.TakeRoom(kLeastHeight, kPanelHeight);
  fixture.OnShelf("second");
  // Reads another page of the bundle, so that the title's page has to be read
  // again.
  const std::expected<bn::epub::BundleChapter, bn::epub::BundleStatus> record = fixture.shelf.Bundle().ReadChapter(0);
  ASSERT_TRUE(record.has_value());
  fixture.device.storage.failReads = true;
  fixture.chrome.BookOpened();
  fixture.device.storage.failReads = false;
  fixture.WorkOut(0);
  fixture.Draw({.first = {}});
  EXPECT_EQ(fixture.Head(), "");
  EXPECT_EQ(fixture.Foot(), "two");
}

}  // namespace
