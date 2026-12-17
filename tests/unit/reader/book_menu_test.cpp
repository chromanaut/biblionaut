#include "reader/book_menu.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/clock.h"
#include "core/input.h"
#include "core/light.h"
#include "core/trace_stream.h"
#include "display_fakes.h"
#include "draw/font.h"
#include "font_image.h"
#include "hw/plane_panel.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/reading_choices.h"
#include "light_fakes.h"
#include "reader/actions.h"
#include "reader/glyph_panel.h"
#include "reader/menu.h"
#include "reader/menu_drawer.h"
#include "reader/settings_file.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::draw::FaceRole;
using bn::layout::Justification;
using bn::reader::Action;
using bn::reader::BookMenu;
using bn::reader::BookPress;
using bn::reader::SleepScreen;
using Took = BookMenu::Took;

// A screen that keeps what the menu chooses, as the book viewer does, and
// records each call that chooses. It can lay out text in the sans only
// where `hasSans` is set.
class KeepingOwner final : public BookMenu::Owner {
 public:
  BookMenu::Chosen MenuChosen() const noexcept override {
    return {.kind = kind,
            .size = size,
            .sizes = sizes,
            .justification = justification,
            .sleepScreen = sleepScreen,
            .books = books,
            .book = book,
            .entries = entries.size(),
            .entry = entry};
  }
  bool MenuHasKind(FaceRole asked) const noexcept override { return asked == FaceRole::kSerif || hasSans; }
  void MenuChooseSize(std::uint16_t chosen) noexcept override {
    calls.push_back("size " + std::to_string(chosen));
    size = chosen;
  }
  bool MenuChooseKind(FaceRole chosen) noexcept override {
    calls.emplace_back(chosen == FaceRole::kSans ? "kind sans" : "kind serif");
    if (!MenuHasKind(chosen)) {
      return false;
    }
    kind = chosen;
    return true;
  }
  void MenuChooseJustification(Justification chosen) noexcept override {
    calls.push_back(std::string("justification ") + bn::layout::JustificationName(chosen));
    justification = chosen;
  }
  void MenuChooseSleepScreen(SleepScreen chosen) noexcept override {
    calls.push_back(std::string("sleep screen ") + bn::reader::SleepScreenName(chosen));
    sleepScreen = chosen;
  }
  void MenuChooseBook(std::size_t index) noexcept override {
    calls.push_back("book " + std::to_string(index));
    book = index;
  }
  std::string MenuEntryLabel(std::size_t index) noexcept override {
    ++labelsRead;
    return entries[index].label;
  }
  std::size_t MenuEntryDepth(std::size_t index) noexcept override { return entries[index].depth; }
  bool MenuChooseEntry(std::size_t index) noexcept override {
    calls.push_back("entry " + std::to_string(index));
    return entries[index].leads;
  }
  void MenuKeepLight(std::uint8_t position) noexcept override { calls.push_back("light " + std::to_string(position)); }

  FaceRole kind = FaceRole::kSerif;
  std::uint16_t size = 30;
  std::vector<std::uint16_t> sizes = {24, 30, 36};
  bool hasSans = true;
  Justification justification = Justification::kRagged;
  SleepScreen sleepScreen = SleepScreen::kCover;
  std::vector<std::string> books = {"Emma.epub", "Persuasion.EPUB", "x"};
  std::size_t book = 1;
  // The table of contents, which a book may not have.
  struct Entry {
    std::string label;
    std::size_t depth = 0;
    bool leads = true;  // To a page.
  };
  std::vector<Entry> entries;
  std::size_t entry = 0;
  std::size_t labelsRead = 0;
  std::vector<std::string> calls;
};

// A menu over a keeping owner, with the lines it logs.
struct Fixture {
  // Passes the menu a press that asks for `action`, and returns what it did.
  Took Press(Action action) { return menu.Take(BookPress{.action = action}); }
  // Presses next `times` times, and then select.
  Took Select(std::size_t times) {
    for (std::size_t i = 0; i < times; ++i) {
      EXPECT_EQ(Press(Action::kNext), Took::kChanged);
    }
    return Press(Action::kSelect);
  }
  // The labels of the list shown.
  std::vector<std::string> Labels() const {
    std::vector<std::string> labels;
    labels.reserve(menu.ShownCount());
    for (std::size_t i = 0; i < menu.ShownCount(); ++i) {
      labels.push_back(menu.ShownLabel(i));
    }
    return labels;
  }
  // The rows of the list shown, each its label and, after a slash, its second
  // line where it has one.
  std::vector<std::string> Rows() const {
    std::vector<std::string> rows;
    for (std::size_t i = 0; i < menu.ShownCount(); ++i) {
      const bn::reader::MenuText text = menu.ShownText(i);
      rows.push_back(text.second.empty() ? text.label : text.label + " / " + text.second);
    }
    return rows;
  }
  // The lines of text logged so far.
  std::vector<std::string> Lines() const {
    std::vector<std::string> lines;
    for (const bn::test::StreamItem& item : bn::test::ParseStream(sink.received)) {
      if (item.isFrame && item.type == bn::core::FrameType::kText) {
        lines.push_back(item.Text());
      }
    }
    return lines;
  }

  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  KeepingOwner owner;
  bn::test::FakeLight light;
  BookMenu menu{owner, stream};
};

// A clock that advances a little each time it is read.
class SteppingClock final : public bn::core::Clock {
 public:
  std::uint64_t NowUs() noexcept override {
    now += 10;
    return now;
  }
  std::uint64_t now = 0;
};

// A page 400 by 600 pixels to draw the menu in, with a margin of 10, in a
// face at size 20, plain and bold, whose lines are 24 pixels tall. The face
// also comes at size 30, whose lines are 36 tall, at which the reader may read
// (UseSize()). The menu's own text is at size 20 in either case: the size
// nearest 46 thousandths of the page's width.
struct Page {
  static constexpr std::uint16_t kMargin = 10;
  static constexpr std::uint16_t kWidth = 400;
  static constexpr std::uint16_t kHeight = 600;

  Page() {
    std::vector<bn::test::ImageFace> faces;
    for (const std::uint16_t size : {std::uint16_t{20}, std::uint16_t{30}}) {
      for (const std::uint8_t style : {std::uint8_t{0}, bn::draw::kBold}) {
        bn::test::ImageFace face = bn::test::EmptyFace(0, style, size);
        if (size == 30) {
          face.lineHeight = 36;
        }
        for (std::uint32_t letter = '!'; letter <= '~'; ++letter) {
          face.glyphs[letter] = bn::test::Block(40, 8, 12, 3);
        }
        face.glyphs[' '] = bn::test::Blank(20);
        faces.push_back(face);
      }
    }
    image = bn::test::FontImageBytes(faces);
    EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
    UseSize(20);
    display.present = true;
    display.levels = 4;
    display.Resize({.width = kWidth, .height = kHeight});
    EXPECT_TRUE(panel.Start());
  }

  // Has the reader read at `size` from now on.
  void UseSize(std::uint16_t size) {
    bn::layout::ReadingChoices choices;
    choices.size = size;
    choices.pageWidth = kWidth;
    choices.pageHeight = kHeight;
    choices.pageMargin = kMargin;
    EXPECT_TRUE(setting.Choose(choices));
  }

  void Draw(BookMenu& menu) { menu.Draw(drawer, panel, kMargin); }

  // A point of the page, `x` across and `y` down in pixels, in thousandths
  // of the page, as a touch reports it: the least thousandths that come back
  // to that pixel.
  static std::uint16_t Across(std::int32_t x) { return static_cast<std::uint16_t>(((x * 1000) + kWidth - 1) / kWidth); }
  static std::uint16_t Down(std::int32_t y) { return static_cast<std::uint16_t>(((y * 1000) + kHeight - 1) / kHeight); }

  std::vector<std::uint8_t> image;
  bn::draw::FontImage fonts;
  bn::layout::FaceMeasure measure;
  bn::layout::FaceSetting setting{fonts, measure};
  SteppingClock clock;
  bn::test::FakeDisplay display;
  bn::hw::PlanePanel planes{display, clock};
  bn::reader::GlyphPanel panel{planes, clock, fonts};
  bn::reader::MenuDrawer drawer{setting, measure};
};

// A touch at `x` across and `y` down of the page, in pixels.
BookPress TouchAt(std::int32_t x, std::int32_t y) {
  return {.touch = true, .across = Page::Across(x), .down = Page::Down(y)};
}

TEST(BookMenu, ShowsInItsTopListWhatTheReaderChose) {
  Fixture fixture;
  fixture.owner.kind = FaceRole::kSans;
  fixture.owner.size = 36;
  fixture.owner.justification = Justification::kAsTheBook;
  fixture.owner.sleepScreen = SleepScreen::kBand;
  EXPECT_FALSE(fixture.menu.IsOpen());
  fixture.menu.Open();
  ASSERT_TRUE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
  EXPECT_EQ(fixture.Rows(), (std::vector<std::string>{"Font / Sans, large", "Alignment / As in the book",
                                                      "Sleep screen / A band over the page", "Books"}));
  EXPECT_EQ(fixture.menu.TheMenu().Mark(), 0U);
}

TEST(BookMenu, HasLightInItsTopListOnlyOnADeviceWithALight) {
  Fixture fixture;
  fixture.light.level = bn::core::LightAt(40);
  fixture.menu.UseLight(&fixture.light);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Rows(), (std::vector<std::string>{"Font / Serif, medium", "Alignment / Left",
                                                      "Sleep screen / The book's cover", "Light / 40", "Books"}));
  // The item after Light is Books, with or without the light.
  EXPECT_EQ(fixture.Select(4), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Books");
  fixture.menu.UseLight(nullptr);
  fixture.menu.Open();
  EXPECT_EQ(fixture.menu.ShownCount(), 4U);
  EXPECT_EQ(fixture.Select(3), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Books");
}

TEST(BookMenu, ListsTheSizesItsOwnerHasByNameWithTheMarkOnTheOneInForce) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Font");
  EXPECT_EQ(fixture.Rows(), (std::vector<std::string>{"Size / Medium", "Typeface / Serif"}));
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Size");
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Small", "Medium", "Large"}));
  EXPECT_EQ(fixture.menu.TheMenu().Mark(), 1U);
}

TEST(BookMenu, NamesAnImagesSizesByHowManyItHasAndNumbersMoreThanSeven) {
  Fixture fixture;
  const std::vector<std::vector<std::string>> names = {
      {"Medium"},
      {"Small", "Large"},
      {"Small", "Medium", "Large"},
      {"Smallest", "Small", "Large", "Largest"},
      {"Smallest", "Small", "Medium", "Large", "Largest"},
      {"Smallest", "Smaller", "Small", "Large", "Larger", "Largest"},
      {"Smallest", "Smaller", "Small", "Medium", "Large", "Larger", "Largest"},
  };
  for (const std::vector<std::string>& named : names) {
    fixture.owner.sizes.clear();
    for (std::size_t index = 0; index < named.size(); ++index) {
      fixture.owner.sizes.push_back(static_cast<std::uint16_t>(20 + (4 * index)));
    }
    fixture.owner.size = fixture.owner.sizes.back();
    fixture.menu.Open();
    EXPECT_EQ(fixture.Select(0), Took::kChanged);
    EXPECT_EQ(fixture.Select(0), Took::kChanged);
    EXPECT_EQ(fixture.Labels(), named);
  }
  // Eight sizes are numbered, in the list and where the menu shows the size
  // in force.
  fixture.owner.sizes = {20, 22, 24, 26, 28, 30, 32, 34};
  fixture.owner.size = 24;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Rows()[0], "Font / Serif, size 3 of 8");
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.Rows()[0], "Size / 3 of 8");
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"1", "2", "3", "4", "5", "6", "7", "8"}));
}

TEST(BookMenu, NamesASizeThatTheImageLacksAsTheNearestItHas) {
  Fixture fixture;
  fixture.owner.size = 35;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Rows()[0], "Font / Serif, large");
  fixture.owner.size = 10;
  EXPECT_EQ(fixture.Rows()[0], "Font / Serif, small");
}

TEST(BookMenu, PassesAChosenSizeToItsOwnerAndStaysOnTheSizes) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  // From Medium, the next item is Large.
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"size 36"});
  EXPECT_EQ(fixture.menu.ShownTitle(), "Size");
  EXPECT_EQ(fixture.menu.TheMenu().Mark(), 2U);
  // Another size, and then back up to the Font list.
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_EQ(fixture.owner.calls, (std::vector<std::string>{"size 36", "size 24"}));
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Font");
  EXPECT_EQ(fixture.Rows(), (std::vector<std::string>{"Size / Small", "Typeface / Serif"}));
}

TEST(BookMenu, ShowsASampleParagraphBelowTheSizesAndBelowNoOtherList) {
  Fixture fixture;
  Page page;
  // How far down the page's text reaches, and how many of its glyphs are from
  // `top` down.
  const auto lowest = [&page] {
    std::int32_t low = 0;
    for (const bn::reader::GlyphPanel::Placed& glyph : page.panel.Glyphs()) {
      low = std::max<std::int32_t>(low, glyph.y);
    }
    return low;
  };
  const auto textFrom = [&page](std::int32_t top) {
    std::size_t found = 0;
    for (const bn::reader::GlyphPanel::Placed& glyph : page.panel.Glyphs()) {
      found += glyph.kind == bn::reader::GlyphPanel::Placed::Kind::kGlyph && glyph.y >= top ? 1U : 0U;
    }
    return found;
  };
  const auto rowsEnd = [&fixture] {
    const bn::reader::RowSpots& parts = fixture.menu.Spots().parts;
    return std::int32_t{parts.rows.at(parts.count - 1).bottom};
  };
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  page.Draw(fixture.menu);
  EXPECT_EQ(textFrom(rowsEnd()), 0U);
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  page.Draw(fixture.menu);
  const std::int32_t end = rowsEnd();
  EXPECT_GT(textFrom(end), 0U);
  // The sample is in the size that the reader reads in, and the rows are not:
  // at a larger one, they end where they did, and the sample, whose lines are
  // higher, reaches further down.
  const std::int32_t low = lowest();
  page.UseSize(30);
  page.Draw(fixture.menu);
  EXPECT_EQ(rowsEnd(), end);
  EXPECT_GT(lowest(), low);
}

TEST(BookMenu, PassesAChoiceToItsOwnerEvenWhenItIsTheOneInForce) {
  Fixture fixture;
  fixture.menu.Open();
  // Alignment, whose mark is on Left, the one in force.
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Alignment");
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Left", "As in the book", "Justified"}));
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"justification ragged"});
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
  // Sleep screen: from the cover, two items on is a plain page.
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Sleep screen");
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"The book's cover", "A band over the page", "A plain page"}));
  EXPECT_EQ(fixture.Select(2), Took::kChanged);
  EXPECT_EQ(fixture.owner.calls, (std::vector<std::string>{"justification ragged", "sleep screen a plain page"}));
  EXPECT_EQ(fixture.Rows()[2], "Sleep screen / A plain page");
}

TEST(BookMenu, StaysOnTheTypefacesWhenItsOwnerCannotLayOutTextInTheOneChosen) {
  Fixture fixture;
  fixture.owner.hasSans = false;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Typeface");
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Serif", "Sans"}));
  EXPECT_EQ(fixture.menu.ShownText(0).value, "");
  EXPECT_EQ(fixture.menu.ShownText(1).value, "Not available");
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"kind sans"});
  EXPECT_EQ(fixture.menu.ShownTitle(), "Typeface");
  // The serif, which the owner has, goes up a list.
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_EQ(fixture.owner.calls, (std::vector<std::string>{"kind sans", "kind serif"}));
  EXPECT_EQ(fixture.menu.ShownTitle(), "Font");
}

TEST(BookMenu, NamesEachBookWithoutItsEndingAndClosesWhenOneIsChosen) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(3), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Books");
  // A name no longer than the ending stays whole.
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Emma", "Persuasion", "x"}));
  // The mark is on the open book.
  EXPECT_EQ(fixture.menu.TheMenu().Mark(), 1U);
  EXPECT_EQ(fixture.Select(1), Took::kClosed);
  EXPECT_FALSE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"book 2"});
}

TEST(BookMenu, HasContentsFirstInItsTopListOnlyForABookThatHasThem) {
  Fixture fixture;
  fixture.owner.entries = {{.label = "Chapter 1"}};
  fixture.menu.Open();
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Contents", "Font", "Alignment", "Sleep screen", "Books"}));
  // The last item is still Books, with the light before it or not.
  EXPECT_EQ(fixture.Select(4), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Books");
  fixture.menu.UseLight(&fixture.light);
  fixture.menu.Open();
  EXPECT_EQ(fixture.menu.ShownCount(), 6U);
  EXPECT_EQ(fixture.Select(5), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Books");
  // The list keeps its items while the menu is open, whatever becomes of the
  // contents.
  fixture.menu.Open();
  fixture.owner.entries.clear();
  EXPECT_EQ(fixture.menu.ShownCount(), 6U);
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Contents");
  EXPECT_EQ(fixture.menu.ShownCount(), 0U);
}

TEST(BookMenu, OpensTheContentsWithTheMarkOnTheEntryOfThePageAndClosesWhenOneIsChosen) {
  Fixture fixture;
  fixture.owner.entries = {{.label = "Part One", .leads = false},
                           {.label = "Chapter 1", .depth = 1},
                           {.label = "Chapter 2", .depth = 1},
                           {.label = "Notes"}};
  fixture.owner.entry = 2;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Contents");
  EXPECT_EQ(fixture.menu.TheMenu().Mark(), 2U);
  // Opening the list reads no label: the mark comes from its owner.
  EXPECT_EQ(fixture.owner.labelsRead, 0U);
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Part One", "Chapter 1", "Chapter 2", "Notes"}));
  EXPECT_EQ(fixture.menu.ShownText(0).indent, 0U);
  EXPECT_EQ(fixture.menu.ShownText(1).indent, 1U);
  // An entry that leads to no page leaves the menu on the list: two up from
  // the mark.
  EXPECT_EQ(fixture.Press(Action::kPrevious), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kPrevious), Took::kChanged);
  static_cast<void>(fixture.Press(Action::kSelect));
  EXPECT_TRUE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.menu.ShownTitle(), "Contents");
  // Any other closes it.
  EXPECT_EQ(fixture.Select(3), Took::kClosed);
  EXPECT_FALSE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.owner.calls, (std::vector<std::string>{"entry 0", "entry 3"}));
}

TEST(BookMenu, ClosesFromItsTopListAtBackAndFromAnyListAtMenu) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kClosed);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kMenu), Took::kClosed);
  EXPECT_TRUE(fixture.owner.calls.empty());
}

TEST(BookMenu, DoesNothingWithASwipeAndLogsIt) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(
      fixture.menu.Take(BookPress{.action = Action::kMenu, .touch = true, .swipe = true, .across = 990, .down = 20}),
      Took::kNothing);
  EXPECT_TRUE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.Lines(), std::vector<std::string>{"book: a swipe down from 990/20 in the menu: nothing"});
}

TEST(BookMenu, LogsTheListItShows) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  fixture.menu.LogShown();
  EXPECT_EQ(fixture.Lines(), std::vector<std::string>{"book: menu: Menu, 4 items, the mark on 2"});
}

TEST(BookMenu, ActsOnATapOnWhatItDrewOnceAFingerHasTouchedThePanel) {
  Fixture fixture;
  Page page;
  fixture.menu.Open();
  page.Draw(fixture.menu);
  // Without a touch, the title bar has no Back.
  EXPECT_FALSE(fixture.menu.Spots().parts.back);
  fixture.menu.NoteTouch();
  page.Draw(fixture.menu);
  EXPECT_TRUE(fixture.menu.Spots().parts.back);
  // The second row, Alignment. The second row of the list that it opens, which
  // has no second lines, is in the same place.
  const std::int32_t secondRow = fixture.menu.Spots().parts.rows[1].top + 4;
  EXPECT_EQ(fixture.menu.Take(TouchAt(200, secondRow)), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Alignment");
  // The menu has not drawn that list yet, so a tap where its rows will be
  // lands on the list that the panel still shows, and does nothing.
  EXPECT_EQ(fixture.menu.Take(TouchAt(200, secondRow)), Took::kNothing);
  EXPECT_TRUE(fixture.owner.calls.empty());
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.menu.Take(TouchAt(200, secondRow)), Took::kChanged);
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"justification as in the book"});
  // Back, at the right of the title bar, closes the menu from the top list.
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.menu.Take(TouchAt(390, 12)), Took::kClosed);
  const std::vector<std::string> lines = fixture.Lines();
  ASSERT_EQ(lines.size(), 4U);
  EXPECT_EQ(lines[0].substr(0, 16), "book: a touch at");
  EXPECT_EQ(lines[0].substr(lines[0].find(" in the menu")), " in the menu: item 2");
  EXPECT_EQ(lines[3].substr(lines[3].find(" in the menu")), " in the menu: back");
}

// How many pieces of black ink the page holds that are as wide as it is: the
// line under the title, and, where a row is marked, the top and the bottom of
// its outline.
std::size_t WideLines(const Page& page) {
  std::int32_t wide = 0;
  for (const bn::reader::GlyphPanel::Placed& placed : page.panel.Glyphs()) {
    if (placed.kind == bn::reader::GlyphPanel::Placed::Kind::kInk && placed.ink == 3 && placed.x == 0 &&
        placed.width == 255) {
      ++wide;
    }
  }
  return static_cast<std::size_t>(wide);
}

TEST(BookMenu, ShowsItsMarkOnATouchScreenOnlyOnceAButtonIsPressed) {
  Fixture fixture;
  Page page;
  fixture.menu.Open();
  page.Draw(fixture.menu);
  EXPECT_EQ(WideLines(page), 3U);
  // Opened with a finger, the menu has no mark.
  fixture.menu.NoteTouch();
  fixture.menu.Open();
  page.Draw(fixture.menu);
  EXPECT_EQ(WideLines(page), 1U);
  // A press shows it, even one that does nothing else: the list is one page,
  // which Right has no page after.
  EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kChanged);
  page.Draw(fixture.menu);
  EXPECT_EQ(WideLines(page), 3U);
  EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kNothing);
  fixture.menu.NoteTouch();
  page.Draw(fixture.menu);
  EXPECT_EQ(WideLines(page), 1U);
}

TEST(BookMenu, SaysWhatEachButtonDoesOnADeviceWithARowOfThemBelowThePage) {
  Fixture fixture;
  Page page;
  fixture.owner.books.assign(40, "a.epub");
  fixture.menu.Open();
  page.Draw(fixture.menu);
  // The letters in the last line of the page: none without the row.
  const auto letters = [&page] {
    std::size_t found = 0;
    for (const bn::reader::GlyphPanel::Placed& placed : page.panel.Glyphs()) {
      found += placed.kind == bn::reader::GlyphPanel::Placed::Kind::kGlyph && placed.y > Page::kHeight - 34 ? 1U : 0U;
    }
    return found;
  };
  EXPECT_EQ(letters(), 0U);
  fixture.menu.UseButtonRow(true);
  page.Draw(fixture.menu);
  EXPECT_EQ(letters(), std::string_view("BackOpen").size());
  // A long list's pages turn with the other two buttons. The face has no mark
  // for the arrows, so each is its missing glyph.
  EXPECT_EQ(fixture.Select(3), Took::kChanged);
  ASSERT_EQ(fixture.menu.ShownTitle(), "Books");
  page.Draw(fixture.menu);
  EXPECT_EQ(letters(), std::string_view("BackOpen<PagePage>").size());
}

TEST(BookMenu, LeavesItsScreenToDrawAChangeThatAPressReturns) {
  Fixture fixture;
  Page page;
  fixture.menu.Open();
  page.Draw(fixture.menu);
  EXPECT_FALSE(fixture.menu.Dirty());
  EXPECT_FALSE(fixture.menu.RedrawDue());
  EXPECT_FALSE(fixture.menu.LightTakesEvents());

  // Take() returns the change, and the screen draws the menu after it, so
  // the menu does not report the change again.
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_FALSE(fixture.menu.Dirty());
  EXPECT_FALSE(fixture.menu.RedrawDue());
}

TEST(BookMenu, OpensTheLightsPageWhereTheLightIsAndStepsItAtEachPress) {
  Fixture fixture;
  fixture.light.level = bn::core::LightAt(50);
  fixture.menu.UseLight(&fixture.light);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(3), Took::kChanged);
  ASSERT_TRUE(fixture.menu.LightOpen());
  EXPECT_EQ(fixture.menu.LightAt(), 50);
  fixture.menu.LogShown();
  // Previous, the upper button, raises the slider by 5.
  EXPECT_EQ(fixture.Press(Action::kPrevious), Took::kChanged);
  EXPECT_EQ(fixture.menu.LightAt(), 55);
  EXPECT_EQ(fixture.light.level, bn::core::LightAt(55));
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_EQ(fixture.light.level, bn::core::LightAt(45));
  EXPECT_EQ(fixture.owner.calls, (std::vector<std::string>{"light 55", "light 50", "light 45"}));
  // Select has no other slider to go to.
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kNothing);
  // Back returns to the list, which shows where the light is.
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  EXPECT_FALSE(fixture.menu.LightOpen());
  ASSERT_TRUE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.Rows()[3], "Light / 45");
  EXPECT_EQ(fixture.Lines(),
            (std::vector<std::string>{"book: menu: Light, at 50", "book: light set to 55 by a button",
                                      "book: light set to 50 by a button", "book: light set to 45 by a button"}));
}

TEST(BookMenu, FollowsAFingerOnTheLightsSliderAndIsDueOnlyOnceTheFingerLifts) {
  Fixture fixture;
  Page page;
  fixture.light.level = bn::core::LightAt(50);
  fixture.menu.UseLight(&fixture.light);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(3), Took::kChanged);
  page.Draw(fixture.menu);
  // The page takes events as they come only once the panel has shown it.
  EXPECT_FALSE(fixture.menu.LightTakesEvents());
  fixture.menu.PanelShowed();
  ASSERT_TRUE(fixture.menu.LightTakesEvents());
  const bn::reader::RowSpots::Row row = fixture.menu.LightSpots().rows[0];
  const std::uint16_t down = Page::Down((row.top + row.bottom) / 2);
  // A finger lands past the end of the track, and slides to before its start.
  fixture.menu.TakeLight({.kind = bn::core::InputEventKind::kTouch, .across = Page::Across(row.to + 2), .down = down});
  EXPECT_EQ(fixture.menu.LightAt(), bn::core::kLightMost);
  EXPECT_EQ(fixture.light.level, bn::core::kLightWhole);
  EXPECT_FALSE(fixture.menu.RedrawDue());
  fixture.menu.TakeLight(
      {.kind = bn::core::InputEventKind::kTouchMove, .across = Page::Across(row.from - 2), .down = down});
  EXPECT_EQ(fixture.menu.LightAt(), 0);
  EXPECT_EQ(fixture.light.level, 0);
  EXPECT_FALSE(fixture.menu.RedrawDue());
  EXPECT_TRUE(fixture.owner.calls.empty());
  fixture.menu.TakeLight(
      {.kind = bn::core::InputEventKind::kTouchLift, .across = Page::Across(row.from - 2), .down = down});
  EXPECT_TRUE(fixture.menu.RedrawDue());
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"light 0"});
  EXPECT_EQ(fixture.Lines(), std::vector<std::string>{"book: light set to 0 by a finger"});
  // The page drawn again has Back, since a finger has touched the panel, and
  // a touch on it returns to the list.
  page.Draw(fixture.menu);
  EXPECT_FALSE(fixture.menu.RedrawDue());
  EXPECT_TRUE(fixture.menu.LightSpots().back);
  fixture.menu.TakeLight(
      {.kind = bn::core::InputEventKind::kTouch, .across = Page::Across(390), .down = Page::Down(12)});
  EXPECT_FALSE(fixture.menu.LightOpen());
  EXPECT_TRUE(fixture.menu.RedrawDue());
}

TEST(BookMenu, TakesATouchThatWaitedForTheLightsPageAsATap) {
  Fixture fixture;
  Page page;
  fixture.light.level = bn::core::LightAt(50);
  fixture.menu.UseLight(&fixture.light);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(3), Took::kChanged);
  page.Draw(fixture.menu);
  const bn::reader::RowSpots::Row row = fixture.menu.LightSpots().rows[0];
  // The finger has lifted since, so the tap sets the slider and lets it go.
  EXPECT_EQ(fixture.menu.Take(TouchAt(row.to + 2, (row.top + row.bottom) / 2)), Took::kChanged);
  EXPECT_EQ(fixture.menu.LightAt(), bn::core::kLightMost);
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"light 100"});
  EXPECT_EQ(fixture.Lines(), std::vector<std::string>{"book: light set to 100 by a finger"});
}

TEST(BookMenu, NamesABookAsItsFileIsNamedWithoutTheEnding) {
  EXPECT_EQ(BookMenu::BookLabel("Emma.epub"), "Emma");
  EXPECT_EQ(BookMenu::BookLabel("Emma.EPUB"), "Emma");
  EXPECT_EQ(BookMenu::BookLabel(".epub"), ".epub");
  EXPECT_STREQ(BookMenu::KindName(FaceRole::kSerif), "serif");
  EXPECT_STREQ(BookMenu::KindName(FaceRole::kSans), "sans");
}

}  // namespace
