#include "reader/menu_drawer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "display_fakes.h"
#include "draw/font.h"
#include "font_image.h"
#include "hw/plane_panel.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "reader/glyph_panel.h"
#include "reader/menu.h"
#include "reader/row_spots.h"

namespace {

using bn::reader::Control;
using bn::reader::Menu;
using bn::reader::MenuAfter;
using bn::reader::MenuDrawer;
using bn::reader::MenuItem;
using bn::reader::MenuTap;
using bn::reader::MenuText;
using bn::reader::RowSpots;
using Frame = MenuDrawer::Frame;
using Placed = bn::reader::GlyphPanel::Placed;

// A clock that advances a little each time it is read.
class SteppingClock final : public bn::core::Clock {
 public:
  std::uint64_t NowUs() noexcept override {
    now += 10;
    return now;
  }
  std::uint64_t now = 0;
};

// One list of items with the given texts, titled `title`. Each is an option, and the one at `current` is in force.
class ListSource final : public bn::reader::MenuSource {
 public:
  ListSource(std::string title, std::vector<MenuText> texts) : title_(std::move(title)), texts_(std::move(texts)) {}
  // `count` items labeled with their numbers.
  ListSource(std::string title, std::size_t count) : ListSource(std::move(title), std::vector<MenuText>(count)) {
    for (std::size_t index = 0; index < count; ++index) {
      texts_[index].label = "item" + std::to_string(index);
    }
  }

  std::string MenuTitle(std::uint16_t /*list*/) const override { return title_; }
  std::size_t MenuCount(std::uint16_t /*list*/) const override { return texts_.size(); }
  MenuItem MenuItemAt(std::uint16_t /*list*/, std::size_t index) const override {
    return {.kind = MenuItem::Kind::kOption, .current = index == current, .second = !texts_[index].second.empty()};
  }
  MenuText MenuTextAt(std::uint16_t /*list*/, std::size_t index) const override { return texts_[index]; }
  std::string_view MenuVerb(std::uint16_t /*list*/) const override { return "Pick"; }
  MenuAfter MenuChoose(std::uint16_t /*list*/, std::size_t /*index*/) override { return MenuAfter::kStay; }

  std::size_t current = 0;

 private:
  std::string title_;
  std::vector<MenuText> texts_;
};

// A sample of `words` words of nine characters each. A word reaches 88 pixels
// from its pen, and a space and the next word reach 95 more, so three words
// fill a line of the 368 pixels between the rows' edges.
std::string SampleOf(std::size_t words) {
  std::string sample;
  for (std::size_t word = 0; word < words; ++word) {
    sample += word == 0 ? "" : " ";
    sample += "abcdefghi";
  }
  return sample;
}

// A page 400 by 600 pixels drawn with a margin of 10. The fonts image has a
// face at size 20, regular, bold and italic, whose lines are 24 pixels tall: a
// screen's text and its title are both in it. Each printable character is a
// block of ink 8 pixels wide, 12 tall in the regular, 14 in the bold and 13 in
// the italic, which advances the pen 10; an ellipsis is 6 wide; and a space advances the pen 5.
//
// A row's text begins 16 pixels in from each side of the page, two thirds of a
// line. The title's line begins 12 down, and the line under it is 2 thick, from
// 45 to 47, where the first row begins. A row of one line is 43 tall: 9 above
// the text, the line, 9 below it, and the line between rows, 1 thick. A second
// line makes it 67.
struct Fixture {
  static constexpr std::uint16_t kMargin = 10;
  static constexpr std::int32_t kWidth = 400;
  static constexpr std::int32_t kHeight = 600;
  static constexpr std::int32_t kLeft = 16;
  static constexpr std::int32_t kRight = 384;
  static constexpr std::int32_t kRowsTop = 47;
  static constexpr std::int32_t kRow = 43;
  static constexpr std::int32_t kTallRow = 67;
  static constexpr std::int32_t kFoot = 33;       // A long list's foot,
  static constexpr std::int32_t kTouchFoot = 57;  // for a finger,
  static constexpr std::int32_t kHints = 34;      // and the buttons' hints.
  static constexpr std::uint8_t kEllipsisWidth = 6;
  static constexpr std::uint8_t kBoldHeight = 14;
  static constexpr std::uint8_t kItalicHeight = 13;

  // A page `height` tall.
  explicit Fixture(std::uint16_t height = kHeight, std::uint16_t cornerRadius = 0) {
    std::vector<bn::test::ImageFace> faces;
    for (const std::uint8_t style : {std::uint8_t{0}, bn::draw::kBold, bn::draw::kItalic}) {
      const std::uint8_t tall =
          style == bn::draw::kBold ? kBoldHeight : (style == bn::draw::kItalic ? kItalicHeight : std::uint8_t{12});
      bn::test::ImageFace face = bn::test::EmptyFace(0, style, 20);
      for (std::uint32_t letter = '!'; letter <= '~'; ++letter) {
        face.glyphs[letter] = bn::test::Block(40, 8, tall, 3);
      }
      for (const std::uint32_t mark : {0x2039U, 0x203AU, 0x2212U}) {
        face.glyphs[mark] = bn::test::Block(40, 8, tall, 3);
      }
      face.glyphs[' '] = bn::test::Blank(20);
      face.glyphs[0x2026] = bn::test::Block(40, kEllipsisWidth, tall, 3);
      faces.push_back(face);
    }
    image = bn::test::FontImageBytes(faces);
    EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
    bn::layout::ReadingChoices choices;
    choices.size = 20;
    choices.pageWidth = kWidth;
    choices.pageHeight = height;
    choices.pageMargin = kMargin;
    EXPECT_TRUE(setting.Choose(choices));
    display.present = true;
    display.levels = 4;
    display.Resize({.width = kWidth, .height = height, .cornerRadius = cornerRadius});
    EXPECT_TRUE(panel.Start());
  }

  MenuDrawer::Spots Draw(const Menu& menu, const Frame& frame = {}) { return drawer.Draw(menu, panel, kMargin, frame); }

  // The glyphs of text placed with their tops from `top` to before `bottom`.
  std::vector<Placed> TextBetween(std::int32_t top, std::int32_t bottom) const {
    std::vector<Placed> found;
    for (const Placed& glyph : panel.Glyphs()) {
      if (glyph.kind == Placed::Kind::kGlyph && glyph.y >= top && glyph.y < bottom) {
        found.push_back(glyph);
      }
    }
    return found;
  }
  // The text of the row that `spots` has at `row`.
  std::vector<Placed> TextOf(const RowSpots& spots, std::size_t row) const {
    return TextBetween(spots.rows.at(row).top, spots.rows.at(row).bottom);
  }
  // Whether there is ink of `level` at every pixel of the line `across` pixels
  // long from `x` and `y`.
  bool InkAlong(std::int32_t x, std::int32_t y, std::int32_t across, std::uint8_t level = 3) const {
    for (std::int32_t at = x; at < x + across; ++at) {
      const bool inked = std::ranges::any_of(panel.Glyphs(), [at, y, level](const Placed& piece) {
        return piece.kind == Placed::Kind::kInk && piece.ink == level && at >= piece.x && at < piece.x + piece.width &&
               y >= piece.y && y < piece.y + piece.height;
      });
      if (!inked) {
        return false;
      }
    }
    return true;
  }

  std::vector<std::uint8_t> image;
  bn::draw::FontImage fonts;
  bn::layout::FaceMeasure measure;
  bn::layout::FaceSetting setting{fonts, measure};
  SteppingClock clock;
  bn::test::FakeDisplay display;
  bn::hw::PlanePanel planes{display, clock};
  bn::reader::GlyphPanel panel{planes, clock, fonts};
  MenuDrawer drawer{setting, measure};
};

std::int32_t LeftmostOf(const std::vector<Placed>& glyphs) {
  std::int32_t left = Fixture::kWidth;
  for (const Placed& glyph : glyphs) {
    left = std::min<std::int32_t>(left, glyph.x);
  }
  return left;
}

std::int32_t RightmostOf(const std::vector<Placed>& glyphs) {
  std::int32_t right = 0;
  for (const Placed& glyph : glyphs) {
    right = std::max<std::int32_t>(right, glyph.x + glyph.width);
  }
  return right;
}

TEST(MenuDrawer, FitsBothPageLinesInsideTheCornersOrTheLargerReadingMargin) {
  Fixture fixture(Fixture::kHeight, 64);
  const std::string title(60, 'a');
  for (const std::uint16_t margin : {std::uint16_t{8}, std::uint16_t{48}}) {
    fixture.panel.Clear();
    fixture.drawer.DrawPageLines(
        {.head = title, .page = "12/34", .chapter = title, .battery = "100%", .progress = "~37%"}, fixture.panel,
        margin);
    const int inset = margin == 8 ? 34 : 48;
    auto head = fixture.TextBetween(0, 100);
    ASSERT_GT(head.size(), 4U);
    EXPECT_EQ(RightmostOf(head), Fixture::kWidth - inset);
    // The drawer places the four battery glyphs before the centered title.
    head.erase(head.begin(), head.begin() + 4);
    ASSERT_FALSE(head.empty());
    EXPECT_EQ(head.back().width, Fixture::kEllipsisWidth);
    EXPECT_GE(LeftmostOf(head), inset);
    EXPECT_EQ(LeftmostOf(head) + RightmostOf(head), Fixture::kWidth);
    const auto foot = fixture.TextBetween(500, 600);
    ASSERT_FALSE(foot.empty());
    EXPECT_EQ(LeftmostOf(foot), inset);
    EXPECT_EQ(RightmostOf(foot), Fixture::kWidth - inset);
    EXPECT_EQ(foot.back().width, Fixture::kEllipsisWidth);
  }
}

TEST(MenuDrawer, LeavesOutTheBookPercentageThatDoesNotFitBesideThePageNumber) {
  // The ink of the page's number is 88 pixels wide and the percentage's 38,
  // with a gap of a line's height, 24, between them: 150 in all. The margins
  // leave 150 pixels across the page, and then 148.
  for (const std::uint16_t margin : {std::uint16_t{125}, std::uint16_t{126}}) {
    Fixture fixture;
    fixture.drawer.DrawPageLines({.head = {}, .page = "1234/5678", .chapter = {}, .battery = {}, .progress = "~37%"},
                                 fixture.panel, margin);
    const auto foot = fixture.TextBetween(400, 600);
    EXPECT_EQ(foot.size(), margin == 125 ? 13U : 9U) << margin;
    EXPECT_EQ(LeftmostOf(foot), margin);
    EXPECT_LE(RightmostOf(foot), Fixture::kWidth - margin);
  }
}

TEST(MenuDrawer, LeavesTheBatteryOutOfThePageUnderABandAndKeepsTheBooksTitle) {
  Fixture fixture;
  const MenuDrawer::PageLines lines = {
      .head = "title", .page = "12/34", .chapter = "one", .battery = "55%", .progress = "~37%"};
  fixture.drawer.DrawPageLines(lines, fixture.panel, Fixture::kMargin);
  auto title = fixture.TextBetween(0, 100);
  ASSERT_EQ(title.size(), 8U);
  // The drawer places the three battery glyphs before the title.
  title.erase(title.begin(), title.begin() + 3);
  fixture.drawer.DrawBand("asleep", fixture.panel, Fixture::kMargin);
  EXPECT_EQ(fixture.TextBetween(0, 100), title);
  // Of the foot, only the band's six letters remain.
  EXPECT_EQ(fixture.TextBetween(400, 600).size(), 6U);
}

TEST(MenuDrawer, CutsThePageUnderABandHalfALineAboveItsText) {
  Fixture fixture;
  fixture.panel.Clear();
  fixture.panel.PlaceInk({.left = 0, .top = 400, .width = 4, .height = 200});
  fixture.drawer.DrawBand("asleep", fixture.panel, Fixture::kMargin);
  // The band's one line begins at 566, a line and the margin above the page's
  // end.
  EXPECT_EQ(fixture.TextBetween(566, 590).size(), 6U);
  EXPECT_TRUE(fixture.InkAlong(0, 553, 4));
  EXPECT_FALSE(fixture.InkAlong(0, 554, 1));
}

TEST(MenuDrawer, KeepsTheMiddleRowsAndTouchTargetsAtTheirUsualWidth) {
  Fixture fixture(Fixture::kHeight, 64);
  ListSource source("Menu", 30);
  Menu menu(source);
  menu.Open(0);
  const auto spots = fixture.Draw(menu, {.touch = true});
  const auto bar = fixture.TextBetween(0, Fixture::kRowsTop);
  const auto inset = fixture.panel.SafeHorizontalInset(12, 24);
  EXPECT_GT(inset, Fixture::kLeft);
  EXPECT_EQ(LeftmostOf(bar), inset);
  EXPECT_EQ(RightmostOf(bar), Fixture::kWidth - inset);
  ASSERT_GT(spots.parts.count, 1U);
  EXPECT_EQ(LeftmostOf(fixture.TextOf(spots.parts, 1)), Fixture::kLeft);
  EXPECT_EQ(spots.At(Fixture::kWidth - 1, 20).kind, MenuTap::Kind::kBack);
  EXPECT_TRUE(fixture.InkAlong(0, 45, Fixture::kWidth));

  // This caption fits on a single line between the ordinary margins.
  // At the foot of a rounded page the last word needs another line.
  const std::string caption = std::string(18, 'a') + " " + std::string(18, 'b');
  EXPECT_EQ(fixture.drawer.DrawCaption(caption, fixture.panel, 8), Fixture::kHeight - 8 - 48);
  fixture.drawer.DrawBand(caption, fixture.panel, 8);
  const auto band = fixture.TextBetween(500, 600);
  EXPECT_GE(LeftmostOf(band), 34);
  EXPECT_LE(RightmostOf(band), Fixture::kWidth - 34);
}

TEST(MenuDrawer, DrawsATitleOverALineAndARowForEachItemUnderIt) {
  Fixture fixture;
  ListSource source("Menu", 3);
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  EXPECT_EQ(LeftmostOf(fixture.TextBetween(0, 45)), Fixture::kLeft);
  EXPECT_EQ(fixture.TextBetween(0, 45).size(), 4U);
  EXPECT_TRUE(fixture.InkAlong(0, 45, Fixture::kWidth));
  EXPECT_EQ(spots.parts.barBottom, Fixture::kRowsTop);
  ASSERT_EQ(spots.parts.count, 3U);
  for (std::int32_t row = 0; row < 3; ++row) {
    const RowSpots::Row& at = spots.parts.rows.at(static_cast<std::size_t>(row));
    EXPECT_EQ(at.top, Fixture::kRowsTop + (row * Fixture::kRow));
    EXPECT_EQ(at.bottom, at.top + Fixture::kRow);
    // A light line across the page between it and the next.
    EXPECT_TRUE(fixture.InkAlong(0, at.bottom - 1, Fixture::kWidth, 1)) << row;
    EXPECT_EQ(LeftmostOf(fixture.TextOf(spots.parts, static_cast<std::size_t>(row))), Fixture::kLeft);
  }
}

TEST(MenuDrawer, DrawsASecondLineAndAValueAtTheRightOfARow) {
  Fixture fixture;
  ListSource source("Menu", {{.label = "Font", .second = "Serif", .value = ">"}, {.label = "Books", .value = ">"}});
  source.current = 9;
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  ASSERT_EQ(spots.parts.count, 2U);
  EXPECT_EQ(spots.parts.rows[0].bottom, Fixture::kRowsTop + Fixture::kTallRow);
  EXPECT_EQ(spots.parts.rows[1].bottom, Fixture::kRowsTop + Fixture::kTallRow + Fixture::kRow);
  // The first row's lines have their letters' tops at 61 and 85, and its value
  // is halfway between them.
  EXPECT_EQ(fixture.TextBetween(61, 62).size(), 4U);
  EXPECT_EQ(fixture.TextBetween(85, 86).size(), 5U);
  const std::vector<Placed> value = fixture.TextBetween(73, 74);
  ASSERT_EQ(value.size(), 1U);
  EXPECT_EQ(value[0].x + value[0].width, Fixture::kRight);
}

TEST(MenuDrawer, CentersTheLabelOfARowWhoseSecondLineIsEmpty) {
  Fixture fixture;
  const std::vector<MenuDrawer::Row> rows = {{.label = "Emma", .second = "Austen", .value = "7%"},
                                             {.label = "Walden", .value = "New", .twoLines = true}};
  const RowSpots spots = fixture.drawer.DrawRows("Books", rows, 9, fixture.panel, Fixture::kMargin, {});
  ASSERT_EQ(spots.count, 2U);
  EXPECT_EQ(spots.rows[1].bottom - spots.rows[0].bottom, Fixture::kTallRow);
  // The label and the value of the second row are on one line, halfway down it.
  EXPECT_EQ(fixture.TextBetween(73 + Fixture::kTallRow, 74 + Fixture::kTallRow).size(), 9U);
}

TEST(MenuDrawer, DrawsASecondLineInItalicsOnTheRegularsBaselineWhereTheItemAsksForIt) {
  for (const bool italic : {false, true}) {
    Fixture fixture;
    ListSource source("Books", {{.label = "Emma", .second = "Austen", .value = "7%", .secondItalic = italic}});
    source.current = 9;
    Menu menu(source);
    menu.Open(0);
    fixture.Draw(menu);
    std::vector<Placed> second;
    for (const Placed& glyph : fixture.TextBetween(Fixture::kRowsTop, Fixture::kRowsTop + Fixture::kTallRow)) {
      if (glyph.y + glyph.height == 97) {
        second.push_back(glyph);
      }
    }
    ASSERT_EQ(second.size(), 6U);
    EXPECT_EQ(second.front().height, italic ? Fixture::kItalicHeight : 12);
    EXPECT_EQ(fixture.setting.FacesSet(), italic ? 3U : 2U) << "only a row that needs the italic uses its face";
  }
}

TEST(MenuDrawer, OutlinesTheMarkedRowUnlessAFingerHasNoNeedOfIt) {
  Fixture fixture;
  ListSource source("Menu", 3);
  source.current = 1;
  Menu menu(source);
  menu.Open(0);
  const auto outlined = [&fixture](const RowSpots::Row& row) {
    const std::int32_t middle = (row.top + row.bottom) / 2;
    return fixture.InkAlong(0, row.top, Fixture::kWidth) && fixture.InkAlong(0, row.bottom - 1, Fixture::kWidth) &&
           fixture.InkAlong(0, middle, 2) && fixture.InkAlong(Fixture::kWidth - 2, middle, 2) &&
           !fixture.InkAlong(2, middle, 1);
  };
  // The outline's 2 pixels cover the line of 1 above the row and the one below.
  const auto linesMeet = [&fixture](const RowSpots::Row& row) {
    return fixture.InkAlong(0, row.top - 1, Fixture::kWidth) && !fixture.InkAlong(2, row.top + 1, 1) &&
           fixture.InkAlong(0, row.bottom - 2, Fixture::kWidth) && !fixture.InkAlong(2, row.bottom - 3, 1);
  };
  MenuDrawer::Spots spots = fixture.Draw(menu);
  EXPECT_FALSE(outlined(spots.parts.rows[0]));
  EXPECT_TRUE(outlined(spots.parts.rows[1]));
  EXPECT_TRUE(linesMeet(spots.parts.rows[1]));
  EXPECT_FALSE(outlined(spots.parts.rows[2]));
  spots = fixture.Draw(menu, {.touch = true, .mark = false});
  EXPECT_FALSE(outlined(spots.parts.rows[1]));
}

TEST(MenuDrawer, DrawsTheOptionInForceInBold) {
  Fixture fixture;
  ListSource source("Menu", 3);
  source.current = 2;
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  EXPECT_LT(fixture.TextOf(spots.parts, 0).front().height, Fixture::kBoldHeight);
  EXPECT_EQ(fixture.TextOf(spots.parts, 2).front().height, Fixture::kBoldHeight);
}

TEST(MenuDrawer, IndentsANestedItemByHalfALineForEachLevelUpToItsMost) {
  // Eight items, each nested one level deeper than the one before.
  Fixture fixture;
  std::vector<MenuText> texts;
  texts.reserve(8);
  for (std::size_t level = 0; level < 8; ++level) {
    texts.push_back({.label = "xx", .indent = level});
  }
  ListSource source("Contents", texts);
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  ASSERT_EQ(spots.parts.count, 8U);
  for (std::size_t row = 0; row < 8; ++row) {
    // Half of a line's 24 pixels for each level.
    EXPECT_EQ(LeftmostOf(fixture.TextOf(spots.parts, row)),
              Fixture::kLeft + (12 * static_cast<std::int32_t>(std::min(row, MenuDrawer::kMostIndent))))
        << "row " << row;
  }
}

TEST(MenuDrawer, CutsALabelShortBeforeItsValueOrTheRowsEdge) {
  // Labels longer than their rows have room for, the last one longer than the
  // drawer reads.
  Fixture fixture;
  ListSource source("Contents", {{.label = std::string(80, 'x')},
                                 {.label = std::string(80, 'x'), .value = "abc"},
                                 {.label = std::string(400, 'x'), .indent = 1}});
  source.current = 9;
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  const auto ellipsis = [](const std::vector<Placed>& glyphs) {
    return std::ranges::count(glyphs, Fixture::kEllipsisWidth, &Placed::width);
  };
  // The 368 pixels of a row hold 36 characters, 10 apart, and the ellipsis.
  const std::vector<Placed> whole = fixture.TextOf(spots.parts, 0);
  EXPECT_EQ(whole.size(), 37U);
  EXPECT_LE(RightmostOf(whole), Fixture::kRight);
  EXPECT_EQ(ellipsis(whole), 1);
  // The value is 28 wide, and the label ends half a line before it.
  std::vector<Placed> before = fixture.TextOf(spots.parts, 1);
  std::erase_if(before, [](const Placed& glyph) { return glyph.x >= Fixture::kRight - 28; });
  EXPECT_EQ(ellipsis(before), 1);
  EXPECT_LE(RightmostOf(before), Fixture::kRight - 28 - 12);
  EXPECT_EQ(ellipsis(fixture.TextOf(spots.parts, 2)), 1);
  EXPECT_LE(RightmostOf(fixture.TextOf(spots.parts, 2)), Fixture::kRight);
}

TEST(MenuDrawer, FindsTheItemATapLandsOnAnywhereAcrossItsRow) {
  Fixture fixture;
  ListSource source("Menu", 4);
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  const MenuTap first = spots.At(0, Fixture::kRowsTop);
  EXPECT_EQ(first.kind, MenuTap::Kind::kItem);
  EXPECT_EQ(first.index, 0U);
  // The tap names the list drawn.
  EXPECT_EQ(first.list, 0U);
  EXPECT_EQ(first.depth, 1U);
  EXPECT_EQ(spots.At(399, Fixture::kRowsTop + Fixture::kRow - 1).index, 0U);
  EXPECT_EQ(spots.At(200, Fixture::kRowsTop + Fixture::kRow).index, 1U);
  EXPECT_EQ(spots.At(200, Fixture::kRowsTop + (4 * Fixture::kRow) - 1).index, 3U);
  // Below the last item, and in the title bar, which has no Back without
  // touch, a tap lands on nothing.
  EXPECT_EQ(spots.At(200, Fixture::kRowsTop + (4 * Fixture::kRow)).kind, MenuTap::Kind::kNothing);
  EXPECT_EQ(spots.At(390, 20).kind, MenuTap::Kind::kNothing);
}

TEST(MenuDrawer, PutsBackAtTheRightOfTheTitleBarForAFingerAndCutsTheTitleShortBeforeIt) {
  Fixture fixture;
  ListSource source(std::string(60, 'T'), 4);
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu, {.touch = true});
  const std::vector<Placed> bar = fixture.TextBetween(0, 45);
  // Back is 4 glyphs, from 346 to 384, with a line under them; and the title
  // ends a line's height before it.
  EXPECT_EQ(RightmostOf(bar), Fixture::kRight);
  EXPECT_EQ(std::ranges::count_if(bar, [](const Placed& glyph) { return glyph.x >= 346; }), 4);
  for (const Placed& glyph : bar) {
    EXPECT_TRUE(glyph.x >= 346 || glyph.x + glyph.width <= 346 - 24) << glyph.x;
  }
  EXPECT_TRUE(fixture.InkAlong(346, 12 + 17 + 2, 38));
  // A tap on the right half of the bar is on Back; on the left half, on nothing.
  EXPECT_EQ(spots.At(300, 20).kind, MenuTap::Kind::kBack);
  EXPECT_EQ(spots.At(200, Fixture::kRowsTop - 1).kind, MenuTap::Kind::kBack);
  EXPECT_EQ(spots.At(100, 20).kind, MenuTap::Kind::kNothing);
  // The rows begin where they do without touch.
  EXPECT_EQ(spots.parts.rows[0].top, Fixture::kRowsTop);
}

TEST(MenuDrawer, SaysWhichPageOfALongListItShowsAboveWhatEachButtonDoes) {
  Fixture fixture;
  ListSource source("Books", 30);
  Menu menu(source);
  menu.Open(0);
  // In the 600 pixels, less the title bar's 47, the hints' 34 and the foot's
  // 33, eleven rows of 43 fit.
  const MenuDrawer::Spots spots = fixture.Draw(menu, {.hints = true});
  EXPECT_EQ(spots.parts.count, 11U);
  EXPECT_EQ(spots.after, 11U);
  EXPECT_EQ(spots.before, 22U);
  const std::int32_t hintsTop = Fixture::kHeight - Fixture::kHints;
  const std::int32_t footTop = hintsTop - Fixture::kFoot;
  EXPECT_LE(spots.parts.rows[10].bottom, footTop);
  EXPECT_TRUE(fixture.InkAlong(0, footTop, Fixture::kWidth));
  EXPECT_EQ(fixture.TextBetween(footTop, hintsTop).size(), std::string_view("Page1of3").size());
  // Each hint is in its quarter of the page: Back, what the list calls
  // choosing, and the two that turn the pages.
  EXPECT_TRUE(fixture.InkAlong(0, hintsTop, Fixture::kWidth));
  std::array<std::size_t, 4> letters{};
  for (const Placed& glyph : fixture.TextBetween(hintsTop, Fixture::kHeight)) {
    ++letters.at(static_cast<std::size_t>(glyph.x / 100));
  }
  EXPECT_EQ(letters, (std::array<std::size_t, 4>{4, 4, 5, 5}));
  // No finger: the foot has nothing to tap.
  EXPECT_EQ(spots.At(300, footTop + 10).kind, MenuTap::Kind::kNothing);

  // A list that fits has no foot, and its last two buttons do nothing.
  ListSource shorter("Books", 12);
  Menu small(shorter);
  small.Open(0);
  EXPECT_EQ(fixture.Draw(small, {.hints = true}).parts.count, 12U);
  EXPECT_EQ(fixture.TextBetween(hintsTop, Fixture::kHeight).size(), 8U);
}

TEST(MenuDrawer, TurnsALongListsPagesAtItsFootForAFinger) {
  Fixture fixture;
  ListSource source("Books", 30);
  Menu menu(source);
  menu.Open(0);
  // Eleven rows fit above the foot, which begins at 543.
  MenuDrawer::Spots spots = fixture.Draw(menu, {.touch = true});
  const std::int32_t footTop = Fixture::kHeight - Fixture::kTouchFoot;
  EXPECT_EQ(spots.parts.count, 11U);
  EXPECT_EQ(spots.parts.footTop, footTop);
  // "1 of 3" and "Next", with its arrow.
  EXPECT_EQ(fixture.TextBetween(footTop, Fixture::kHeight).size(), 4U + 5U);
  EXPECT_EQ(RightmostOf(fixture.TextBetween(footTop, Fixture::kHeight)), Fixture::kRight);
  EXPECT_EQ(spots.At(100, footTop).kind, MenuTap::Kind::kNothing);
  const MenuTap later = spots.At(300, footTop);
  EXPECT_EQ(later.kind, MenuTap::Kind::kLater);
  EXPECT_EQ(later.index, 11U);

  EXPECT_EQ(menu.Tap(later), Menu::Result::kMoved);
  spots = fixture.Draw(menu, {.touch = true});
  EXPECT_EQ(spots.first, 11U);
  EXPECT_EQ(fixture.TextBetween(footTop, Fixture::kHeight).size(), 9U + 4U + 5U);
  EXPECT_EQ(spots.At(100, footTop).kind, MenuTap::Kind::kEarlier);
  EXPECT_EQ(spots.At(100, footTop).index, 0U);
  EXPECT_EQ(spots.At(200, Fixture::kRowsTop).index, 11U);

  EXPECT_EQ(menu.Tap(spots.At(300, footTop)), Menu::Result::kMoved);
  spots = fixture.Draw(menu, {.touch = true});
  EXPECT_EQ(spots.first, 22U);
  EXPECT_EQ(spots.parts.count, 8U);
  EXPECT_EQ(spots.At(300, footTop).kind, MenuTap::Kind::kNothing);
  EXPECT_EQ(spots.At(100, footTop).kind, MenuTap::Kind::kEarlier);
  EXPECT_EQ(spots.At(100, footTop).index, 11U);
}

TEST(MenuDrawer, WrapsNoteLinesOnlyWhereTheyReachTheCorners) {
  // Each pair of words reaches 363 pixels. The normal room is 368 wide.
  Fixture fixture(584, 64);
  std::string words;
  for (int i = 0; i < 42; ++i) {
    words += "abcdefghijklmnopqr ";
  }
  fixture.drawer.DrawNote("Note", words, fixture.panel, Fixture::kMargin);
  // The body starts at 71. Its 21st line ends nine pixels above the edge.
  const auto first = fixture.TextBetween(71, 95);
  ASSERT_EQ(first.size(), 36U);
  EXPECT_EQ(LeftmostOf(first), Fixture::kLeft);
  const auto last = fixture.TextBetween(551, 575);
  ASSERT_EQ(last.size(), 18U);
  EXPECT_EQ(LeftmostOf(last), 32);
}

TEST(MenuDrawer, DrawsAsManyLinesOfANoteAsFitAboveThePagesFoot) {
  Fixture fixture;
  fixture.drawer.DrawNote("Note", SampleOf(90), fixture.panel, Fixture::kMargin);
  // The text begins at 71. Its lines go on, 24 apart, to the last that ends 9
  // above the bottom, the twenty-first.
  EXPECT_EQ(fixture.TextBetween(551, 575).size(), 3U * 9U);
  EXPECT_TRUE(fixture.TextBetween(575, 600).empty());
}

TEST(MenuDrawer, KeepsThePreviewClearOfTheLowerCornersWithoutASetter) {
  Fixture fixture(588, 64);
  const std::vector<MenuDrawer::Row> rows(4, MenuDrawer::Row{.label = "A"});
  const auto words = SampleOf(60);
  const auto spots = fixture.drawer.DrawRows("Text", rows, 0, fixture.panel, Fixture::kMargin, {}, {}, {.text = words});
  ASSERT_EQ(spots.count, 4U);
  EXPECT_EQ(spots.rows[3].bottom, 219);
  const auto last = fixture.TextBetween(555, 579);
  ASSERT_FALSE(last.empty());
  EXPECT_EQ(LeftmostOf(last), 32);
}

TEST(MenuDrawer, DrawsASampleBelowAPagesRowsInAsManyLinesAsFit) {
  Fixture fixture;
  const std::string words = SampleOf(60);
  const std::vector<MenuDrawer::Row> rows(4, MenuDrawer::Row{.label = "A", .value = "b"});
  // The rows end at 219, and the sample's first line begins a line lower, at
  // 243. Its lines go on, 24 apart, to the last that ends 9 above the bottom,
  // the fourteenth.
  const RowSpots spots =
      fixture.drawer.DrawRows("Text", rows, 0, fixture.panel, Fixture::kMargin, {}, {}, {.text = words});
  EXPECT_EQ(spots.rows[3].bottom, 219);
  EXPECT_TRUE(fixture.TextBetween(219, 243).empty());
  for (std::int32_t line = 0; line < 14; ++line) {
    const std::int32_t top = 243 + (line * 24);
    EXPECT_EQ(fixture.TextBetween(top, top + 24).size(), 3U * 9U) << line;
  }
  EXPECT_TRUE(fixture.TextBetween(579, 600).empty());
  // A tap on the sample lands on nothing.
  EXPECT_EQ(spots.At(200, 300).part, RowSpots::Part::kNothing);
  // The buttons' hints take their room from it.
  static_cast<void>(
      fixture.drawer.DrawRows("Text", rows, 0, fixture.panel, Fixture::kMargin, {.hints = true}, {}, {.text = words}));
  EXPECT_TRUE(fixture.TextBetween(555, 600).empty());
  EXPECT_FALSE(fixture.TextBetween(507, 555).empty());
}

TEST(MenuDrawer, DrawsNoTrackInARowWithAnOption) {
  Fixture fixture;
  const std::array<MenuDrawer::Row, 1> rows = {MenuDrawer::Row{
      .label = "Typeface", .value = "Serif", .control = Control{.most = 1, .kind = Control::Kind::kOption}}};
  const RowSpots spots = fixture.drawer.DrawRows("Text", rows, 0, fixture.panel, Fixture::kMargin, {.mark = false});
  EXPECT_EQ(spots.rows[0].bottom - spots.rows[0].top, Fixture::kRow);
  for (const Placed& placed : fixture.panel.Glyphs()) {
    EXPECT_TRUE(placed.kind == Placed::Kind::kGlyph || placed.width > 20) << placed.x;
  }
}

// A row with a slider is 67 tall: its line of text, a third of a line, and the
// knob, two thirds of a line tall, with 9 above and below and the line between
// rows. A touch screen has a button on each side of the track.
TEST(MenuDrawer, DrawsASliderUnderItsLabelWithItsKnobOnTheValue) {
  Fixture fixture;
  const std::array<MenuDrawer::Row, 3> rows = {
      MenuDrawer::Row{.label = "Light", .value = "50", .control = Control{.value = 50, .most = 100, .step = 5}},
      MenuDrawer::Row{.label = "Warmth", .value = "10", .control = Control{.value = 10, .most = 10, .step = 1}},
      MenuDrawer::Row{.label = "Reset"}};
  const RowSpots spots = fixture.drawer.DrawRows("Controls", rows, 1, fixture.panel, Fixture::kMargin, {.touch = true});
  EXPECT_TRUE(spots.back);
  ASSERT_EQ(spots.count, 3U);
  EXPECT_EQ(spots.rows[0].top, Fixture::kRowsTop);
  EXPECT_EQ(spots.rows[1].top, Fixture::kRowsTop + 67);
  EXPECT_EQ(spots.rows[2].top, Fixture::kRowsTop + 134);
  EXPECT_EQ(spots.rows[2].bottom, Fixture::kRowsTop + 134 + Fixture::kRow);
  EXPECT_EQ(spots.rows[0].from, 66);
  EXPECT_EQ(spots.rows[0].to, 334);
  EXPECT_EQ(spots.rows[0].buttonGap, 12);
  // Both boxes have a horizontal stroke. Only the plus has a vertical one.
  EXPECT_TRUE(fixture.InkAlong(16, 84, 32));
  EXPECT_TRUE(fixture.InkAlong(352, 84, 32));
  EXPECT_TRUE(fixture.InkAlong(26, 95, 12));
  EXPECT_TRUE(fixture.InkAlong(362, 95, 12));
  EXPECT_FALSE(fixture.InkAlong(31, 91, 2));
  EXPECT_TRUE(fixture.InkAlong(367, 91, 2));
  // The value that each knob stands on is the one that a finger there sets.
  EXPECT_EQ(spots.ValueAt(0, 200, 100), 50);
  // The knob's top is at 47 + 9 + 24 + 8, and it is 16 tall, with its middle at
  // 200: the track is three pixels thick up to it and one after it.
  EXPECT_TRUE(fixture.InkAlong(194, 88, 12));
  EXPECT_TRUE(fixture.InkAlong(194, 103, 12));
  EXPECT_FALSE(fixture.InkAlong(194, 104, 1));
  EXPECT_TRUE(fixture.InkAlong(60, 95, 140));
  EXPECT_TRUE(fixture.InkAlong(206, 96, 134));
  EXPECT_FALSE(fixture.InkAlong(206, 95, 1));
  // The second slider is at its most.
  EXPECT_TRUE(fixture.InkAlong(328, 88 + 67, 12));

  const RowSpots keys = fixture.drawer.DrawRows("Controls", rows, 1, fixture.panel, Fixture::kMargin, {.hints = true});
  EXPECT_EQ(keys.rows[0].buttonGap, 0);
  EXPECT_EQ(keys.rows[0].from, 22);
  EXPECT_EQ(keys.rows[0].to, 378);
}

TEST(MenuDrawer, LeavesOutARowThatWouldNotFitOnThePage) {
  const std::vector<MenuDrawer::Row> rows(
      3, MenuDrawer::Row{.label = "A", .value = "1", .control = Control{.value = 1, .most = 1, .step = 1}});
  Fixture roomy(Fixture::kRowsTop + (3 * 67));
  EXPECT_EQ(roomy.drawer.DrawRows("Controls", rows, 0, roomy.panel, Fixture::kMargin, {}).count, 3U);
  Fixture tight(Fixture::kRowsTop + (3 * 67) - 1);
  const RowSpots spots = tight.drawer.DrawRows("Controls", rows, 0, tight.panel, Fixture::kMargin, {});
  EXPECT_EQ(spots.count, 2U);
  for (const Placed& glyph : tight.panel.Glyphs()) {
    EXPECT_LT(glyph.y, spots.rows[1].bottom) << glyph.x;
  }
  // The hints take their room from the rows.
  EXPECT_EQ(
      roomy.drawer
          .DrawRows("Controls", rows, 0, roomy.panel, Fixture::kMargin, {.hints = true}, MenuDrawer::kControlHints)
          .count,
      2U);
}

}  // namespace
