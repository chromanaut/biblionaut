#include "ui/menu_drawer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "clock_fakes.h"
#include "display_fakes.h"
#include "draw/font.h"
#include "font_image.h"
#include "hw/plane_panel.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/page_parts.h"
#include "ui/part_spots.h"
#include "ui/prose_lines.h"
#include "ui/row_picture.h"
#include "ui/screen_text.h"

namespace {

using bn::test::SteppingClock;
using bn::ui::Control;
using bn::ui::Menu;
using bn::ui::MenuAfter;
using bn::ui::MenuDrawer;
using bn::ui::MenuHeading;
using bn::ui::MenuItem;
using bn::ui::MenuTap;
using bn::ui::MenuText;
using bn::ui::PartSpots;
using Frame = MenuDrawer::Frame;
using Placed = bn::ui::GlyphPanel::Placed;
using bn::ui::RowPicture;
using bn::ui::RowPictureSize;

// One list of items with the given texts, titled `title`. Each is an option, and the one at `current` is in force.
class ListSource final : public bn::ui::MenuSource {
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
    return {.kind = MenuItem::Kind::kOption,
            .current = index == current,
            .second = !texts_[index].second.empty() || index == progress,
            .third = index == progress,
            .bar = index == progress,
            .heading = headings.contains(index),
            .figure = index == figure};
  }
  MenuText MenuTextAt(std::uint16_t /*list*/, std::size_t index) const override { return texts_[index]; }
  std::string MenuDetail(std::uint16_t /*list*/) const override { return detail; }
  MenuHeading MenuHeadingAt(std::uint16_t /*list*/, std::size_t index) const override { return headings.at(index); }
  bool MenuRepeatsHeadings(std::uint16_t /*list*/) const override { return repeatsHeadings; }
  bool MenuInvertsHeadings(std::uint16_t /*list*/) const override { return invertsHeadings; }
  bool MenuWrapsTitle(std::uint16_t /*list*/) const override { return wrapsTitle; }
  std::string_view MenuVerb(std::uint16_t /*list*/) const override { return "Pick"; }
  std::string_view MenuLeave(std::uint16_t list) const override {
    return leave.empty() ? MenuSource::MenuLeave(list) : leave;
  }
  MenuAfter MenuChoose(std::uint16_t /*list*/, std::size_t /*index*/) override { return MenuAfter::kStay; }

  std::string_view leave;  // What Back does, where it is not just "Back".
  std::size_t current = 0;
  std::optional<std::size_t> progress;  // The item with room for three lines and a bar.
  std::optional<std::size_t> figure;    // The item that shows a figure.
  std::string detail;
  std::map<std::size_t, MenuHeading> headings;  // By the item that each is over.
  bool repeatsHeadings = false;
  bool invertsHeadings = false;
  bool wrapsTitle = false;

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
// 45 to 47, where the first row begins. A row of one line is 57 tall, for a
// finger: 16 above the text, the line, 16 below it, and the line between rows, 1
// thick. A page with a row of buttons below it has lower ones, 43 tall, with 9
// above the text and 9 below it, and so has a figure. A second line makes a row 67
// tall on either.
struct Fixture {
  static constexpr std::uint16_t kMargin = 10;
  static constexpr std::int32_t kWidth = 400;
  static constexpr std::int32_t kHeight = 600;
  static constexpr std::int32_t kLeft = 16;
  static constexpr std::int32_t kRight = 384;
  static constexpr std::int32_t kRowsTop = 47;
  static constexpr std::int32_t kRow = 57;
  static constexpr std::int32_t kLowRow = 43;
  static constexpr std::int32_t kTallRow = 67;
  static constexpr std::int32_t kFoot = 33;       // A long list's foot,
  static constexpr std::int32_t kTouchFoot = 57;  // for a finger,
  static constexpr std::int32_t kHints = 34;      // and the buttons' hints.
  static constexpr std::uint8_t kEllipsisWidth = 6;
  static constexpr std::uint8_t kBoldHeight = 14;
  static constexpr std::uint8_t kItalicHeight = 13;

  // A page `height` tall. The bold's baseline is `boldLower` pixels lower in its
  // line than the regular's, and the italic's `italicLower`.
  explicit Fixture(std::uint16_t height = kHeight, std::uint16_t cornerRadius = 0, std::int16_t boldLower = 0,
                   std::int16_t italicLower = 0) {
    std::vector<bn::test::ImageFace> faces;
    for (const std::uint8_t style : {std::uint8_t{0}, bn::draw::kBold, bn::draw::kItalic}) {
      const std::uint8_t tall =
          style == bn::draw::kBold ? kBoldHeight : (style == bn::draw::kItalic ? kItalicHeight : std::uint8_t{12});
      bn::test::ImageFace face = bn::test::EmptyFace(0, style, 20);
      const std::int16_t lower =
          style == bn::draw::kBold ? boldLower : (style == bn::draw::kItalic ? italicLower : std::int16_t{0});
      face.ascent = static_cast<std::int16_t>(face.ascent + lower);
      face.descent = static_cast<std::int16_t>(face.descent - lower);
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
  std::vector<Placed> TextOf(const PartSpots& spots, std::size_t row) const {
    return TextBetween(spots.rows.at(row).top, spots.rows.at(row).bottom);
  }
  // The inverted rectangles.
  std::vector<Placed> Inverted() const {
    std::vector<Placed> found;
    std::ranges::copy_if(panel.Glyphs(), std::back_inserter(found),
                         [](const Placed& piece) { return piece.kind == Placed::Kind::kInvert; });
    return found;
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
  bn::ui::GlyphPanel panel{planes, clock, fonts};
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

TEST(MenuDrawer, FitsThePageChromeInsideTheCornersOrTheLargerReadingMargin) {
  Fixture fixture(Fixture::kHeight, 64);
  const std::string title(60, 'a');
  for (const std::uint16_t margin : {std::uint16_t{8}, std::uint16_t{48}}) {
    fixture.panel.Clear();
    fixture.drawer.DrawPageChrome(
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
    fixture.drawer.DrawPageChrome({.head = {}, .page = "1234/5678", .chapter = {}, .battery = {}, .progress = "~37%"},
                                  fixture.panel, margin);
    const auto foot = fixture.TextBetween(400, 600);
    EXPECT_EQ(foot.size(), margin == 125 ? 13U : 9U) << margin;
    EXPECT_EQ(LeftmostOf(foot), margin);
    EXPECT_LE(RightmostOf(foot), Fixture::kWidth - margin);
  }
}

TEST(MenuDrawer, LeavesTheBatteryOutOfThePageUnderABandAndKeepsTheBooksTitle) {
  Fixture fixture;
  const MenuDrawer::PageChromeTexts texts = {
      .head = "title", .page = "12/34", .chapter = "one", .battery = "55%", .progress = "~37%"};
  fixture.drawer.DrawPageChrome(texts, fixture.panel, Fixture::kMargin);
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

// A text as a list of prose: an item for each of the lines that the drawer
// breaks its paragraphs into.
class ProseSource final : public bn::ui::MenuSource {
 public:
  explicit ProseSource(std::vector<std::string> paragraphs) : paragraphs_(std::move(paragraphs)) {}

  // Breaks the text for the fixture's page, drawn with `frame`.
  void Break(Fixture& fixture, const Frame& frame = {}) {
    fixture.drawer.BreakProse(
        paragraphs_.size(), [this](std::size_t index) { return std::string_view(paragraphs_[index]); }, fixture.panel,
        Fixture::kMargin, frame, lines);
  }
  // The words on the line at `index`.
  std::size_t WordsOn(std::size_t index) const {
    const std::string line = MenuTextAt(0, index).label;
    return line.empty() ? 0 : static_cast<std::size_t>(1 + std::ranges::count(line, ' '));
  }

  std::string MenuTitle(std::uint16_t /*list*/) const override { return "Terms"; }
  std::size_t MenuCount(std::uint16_t /*list*/) const override { return lines.Count(); }
  MenuItem MenuItemAt(std::uint16_t /*list*/, std::size_t /*index*/) const override {
    return {.kind = MenuItem::Kind::kText};
  }
  MenuText MenuTextAt(std::uint16_t /*list*/, std::size_t index) const override {
    const bn::ui::ProseLines::Line line = lines.At(index);
    return {.label = std::string(bn::ui::ProseLines::In(paragraphs_[line.paragraph], line))};
  }
  bool MenuProse(std::uint16_t /*list*/) const override { return true; }
  MenuAfter MenuChoose(std::uint16_t /*list*/, std::size_t /*index*/) override { return MenuAfter::kStay; }

  bn::ui::ProseLines lines;

 private:
  std::vector<std::string> paragraphs_;
};

// The top of the line of prose at `line` on its page: under the space that the
// drawer leaves below the title bar, in lines 24 pixels tall.
constexpr std::int32_t ProseTop(std::int32_t line) { return Fixture::kRowsTop + 9 + (24 * line); }

TEST(MenuDrawer, DrawsProseAsLinesOfTextWithNothingBetweenThemAndNothingToTap) {
  Fixture fixture;
  ProseSource source({SampleOf(7), "", SampleOf(2)});
  source.Break(fixture);
  // Three words fill a line.
  ASSERT_EQ(source.lines.Count(), 5U);
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  const std::array<std::size_t, 5> letters = {27, 27, 9, 0, 18};
  for (std::int32_t line = 0; line < 5; ++line) {
    const auto text = fixture.TextBetween(ProseTop(line), ProseTop(line + 1));
    EXPECT_EQ(text.size(), letters.at(static_cast<std::size_t>(line))) << line;
    if (!text.empty()) {
      EXPECT_EQ(LeftmostOf(text), Fixture::kLeft) << line;
      EXPECT_LE(RightmostOf(text), Fixture::kRight) << line;
    }
  }
  EXPECT_TRUE(fixture.TextBetween(ProseTop(5), Fixture::kHeight).empty());
  // No row, so no line between two rows, no mark around one and nothing to tap.
  EXPECT_EQ(spots.parts.count, 0U);
  EXPECT_TRUE(fixture.Inverted().empty());
  for (const Placed& piece : fixture.panel.Glyphs()) {
    EXPECT_FALSE(piece.kind == Placed::Kind::kInk && piece.y >= Fixture::kRowsTop) << piece.y;
  }
  EXPECT_EQ(spots.At(Fixture::kWidth / 2, ProseTop(1)).kind, MenuTap::Kind::kNothing);
}

TEST(MenuDrawer, DividesProseIntoPagesOfTheLinesThatFitAboveTheFoot) {
  Fixture fixture;
  // A line for each paragraph. A page without a foot has 600 - 47 = 553 pixels
  // for them, less 18 above and below: 22 lines. With a foot 33 high, 20.
  ProseSource source(std::vector<std::string>(23, "abcdefghi"));
  source.Break(fixture);
  ASSERT_EQ(source.lines.Count(), 23U);
  Menu menu(source);
  menu.Open(0);
  MenuDrawer::Spots spots = fixture.Draw(menu);
  EXPECT_EQ(spots.first, 0U);
  EXPECT_EQ(spots.after, 20U);
  EXPECT_EQ(fixture.TextBetween(ProseTop(0), ProseTop(20)).size(), 180U);
  EXPECT_TRUE(fixture.TextBetween(ProseTop(20), Fixture::kHeight - Fixture::kFoot).empty());
  EXPECT_FALSE(fixture.TextBetween(Fixture::kHeight - Fixture::kFoot, Fixture::kHeight).empty());
  menu.UseRoom(spots.room);
  EXPECT_EQ(menu.Act(bn::ui::Action::kNext), Menu::Result::kMoved);
  spots = fixture.Draw(menu);
  EXPECT_EQ(spots.first, 20U);
  EXPECT_EQ(fixture.TextBetween(ProseTop(0), ProseTop(20)).size(), 27U);

  // One line fewer fits on a page without a foot.
  ProseSource whole(std::vector<std::string>(22, "abcdefghi"));
  whole.Break(fixture);
  Menu one(whole);
  one.Open(0);
  spots = fixture.Draw(one);
  EXPECT_EQ(fixture.TextBetween(ProseTop(0), ProseTop(22)).size(), 198U);
  EXPECT_TRUE(fixture.TextBetween(ProseTop(22), Fixture::kHeight).empty());
}

TEST(MenuDrawer, KeepsProseClearOfTheCornersThatItsLinesReach) {
  Fixture fixture(Fixture::kHeight, 64);
  const Frame frame = {.touch = true};
  // Above a foot, the lines end 57 pixels from the page's end, where the corners
  // take 3 pixels: less than the 16 that a row's text leaves.
  ProseSource paged({SampleOf(90)});
  paged.Break(fixture, frame);
  ASSERT_EQ(paged.lines.Count(), 30U);
  Menu menu(paged);
  menu.Open(0);
  fixture.Draw(menu, frame);
  auto text = fixture.TextBetween(ProseTop(0), ProseTop(19));
  EXPECT_EQ(LeftmostOf(text), Fixture::kLeft);
  EXPECT_EQ(RightmostOf(text), Fixture::kLeft + 278);

  // A text that fills one page beyond where its foot would be reaches the
  // corners, which leave 272 pixels, room for two words.
  ProseSource low(std::vector<std::string>(20, SampleOf(2)));
  low.Break(fixture, frame);
  ASSERT_EQ(low.lines.Count(), 20U);
  EXPECT_EQ(low.WordsOn(0), 2U);
  Menu lowMenu(low);
  lowMenu.Open(0);
  fixture.Draw(lowMenu, frame);
  text = fixture.TextBetween(ProseTop(0), ProseTop(20));
  EXPECT_EQ(text.size(), 360U);
  EXPECT_EQ(LeftmostOf(text), 64);
  EXPECT_LE(RightmostOf(text), Fixture::kWidth - 64);

  // A text that would fill such a page in the wider room, and fills more than
  // the page in the narrower one, keeps the narrower lines on its pages.
  ProseSource between({SampleOf(63)});
  between.Break(fixture, frame);
  EXPECT_EQ(between.WordsOn(0), 2U);
  EXPECT_EQ(between.lines.Count(), 32U);
  Menu betweenMenu(between);
  betweenMenu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(betweenMenu, frame);
  EXPECT_EQ(spots.after, 19U);
  text = fixture.TextBetween(ProseTop(0), ProseTop(19));
  EXPECT_EQ(LeftmostOf(text), Fixture::kLeft);
  EXPECT_EQ(RightmostOf(text), Fixture::kLeft + 183);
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
  EXPECT_EQ(spots.room.whole, Fixture::kHeight - Fixture::kRowsTop);
  ASSERT_EQ(spots.parts.count, 3U);
  for (std::int32_t row = 0; row < 3; ++row) {
    const PartSpots::Row& at = spots.parts.rows.at(static_cast<std::size_t>(row));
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

TEST(MenuDrawer, MakesRowsHighEnoughForAFingerOnEveryPageWithoutARowOfButtons) {
  Fixture fixture;
  ListSource source("Menu",
                    {{.label = "Books"}, {.label = "Pages", .value = "12"}, {.label = "Font", .second = "Serif"}});
  source.current = 9;
  source.figure = 1;
  Menu menu(source);
  menu.Open(0);
  const auto heights = [&fixture, &menu](const Frame& frame) {
    const MenuDrawer::Spots spots = fixture.Draw(menu, frame);
    std::vector<std::int32_t> found;
    found.reserve(spots.parts.count);
    for (std::size_t row = 0; row < spots.parts.count; ++row) {
      found.push_back(spots.parts.rows.at(row).bottom - spots.parts.rows.at(row).top);
    }
    return found;
  };
  // As high before the first touch as after it, but for the figure, which a finger
  // does not choose.
  const std::vector<std::int32_t> forFinger = {Fixture::kRow, Fixture::kLowRow, Fixture::kTallRow};
  EXPECT_EQ(heights({}), forFinger);
  EXPECT_EQ(heights({.touch = true}), forFinger);
  EXPECT_EQ(fixture.TextBetween(Fixture::kRowsTop + 21, Fixture::kRowsTop + 22).size(), 5U)
      << "the label, 16 pixels down the row and 5 down its line";
  EXPECT_EQ(heights({.hints = true}),
            (std::vector<std::int32_t>{Fixture::kLowRow, Fixture::kLowRow, Fixture::kTallRow}));
}

TEST(MenuDrawer, MarksARowThatOpensSomethingAfterItsValue) {
  Fixture fixture;
  ListSource source("Menu", {{.label = "Books", .opens = true}, {.label = "Font", .value = "Serif", .opens = true}});
  source.current = 9;
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  EXPECT_EQ(fixture.TextOf(spots.parts, 0).size(), 6U);
  EXPECT_EQ(RightmostOf(fixture.TextOf(spots.parts, 0)), Fixture::kRight);
  // The mark is 8 pixels wide, and the value ends a quarter of a line before it.
  std::vector<Placed> row = fixture.TextOf(spots.parts, 1);
  ASSERT_EQ(row.size(), 10U);
  EXPECT_EQ(RightmostOf(row), Fixture::kRight);
  std::erase_if(row, [](const Placed& glyph) { return glyph.x + glyph.width == Fixture::kRight; });
  EXPECT_EQ(RightmostOf(row), Fixture::kRight - 8 - 6);
}

TEST(MenuDrawer, CutsALongValueShortBeforeTheMarkAndLeavesTheLabelUpToHalfOfTheRow) {
  // Between the edges and before the mark, a row has 354 pixels.
  constexpr std::int32_t kValueRight = Fixture::kRight - 8 - 6;
  constexpr std::int32_t kMiddle = Fixture::kLeft + 177;
  Fixture fixture;
  ListSource source("Menu", {{.label = "Font", .value = std::string(40, 'v'), .opens = true},
                             {.label = std::string(40, 'l'), .value = std::string(40, 'v'), .opens = true},
                             {.label = std::string(40, 'l'), .value = std::string(17, 'v'), .opens = true}});
  source.current = 9;
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  const auto pieces = [&fixture, &spots](std::size_t row, std::int32_t from, std::int32_t to) {
    std::vector<Placed> found = fixture.TextOf(spots.parts, row);
    std::erase_if(found, [from, to](const Placed& glyph) { return glyph.x < from || glyph.x + glyph.width > to; });
    return found;
  };
  // A short label stays whole, and the value takes what is left, half a line away.
  EXPECT_EQ(pieces(0, 0, Fixture::kLeft + 38).size(), 4U);
  const std::vector<Placed> beside = pieces(0, Fixture::kLeft + 38 + 12, kValueRight);
  EXPECT_EQ(beside.size() + 4 + 1, fixture.TextOf(spots.parts, 0).size());
  EXPECT_EQ(std::ranges::count(beside, std::uint16_t{Fixture::kEllipsisWidth}, &Placed::width), 1);
  EXPECT_GT(beside.size(), 25U);
  // Two long texts have half of the row each, and both are cut short.
  for (const std::vector<Placed>& half : {pieces(1, 0, kMiddle), pieces(1, kMiddle, kValueRight)}) {
    EXPECT_GT(half.size(), 14U);
    EXPECT_EQ(std::ranges::count(half, std::uint16_t{Fixture::kEllipsisWidth}, &Placed::width), 1);
  }
  // A value that fits in its half stays whole, however long the label is.
  EXPECT_EQ(pieces(2, kMiddle, kValueRight).size(), 17U);
  for (std::size_t row = 0; row < 3; ++row) {
    EXPECT_EQ(pieces(row, kValueRight, Fixture::kRight).size(), 1U) << "the mark, row " << row;
  }
}

TEST(MenuDrawer, CentersTheLabelOfARowWhoseSecondLineIsEmpty) {
  Fixture fixture;
  const std::vector<MenuDrawer::Row> rows = {{.label = "Emma", .second = "Austen", .value = "7%"},
                                             {.label = "Walden", .value = "New", .lines = 2}};
  const PartSpots spots = fixture.drawer.DrawRows("Books", rows, 9, fixture.panel, Fixture::kMargin, {});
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

TEST(MenuDrawer, DrawsAThirdLineAndABarUnderTheTextOfARow) {
  // Two lines more than a row of one, 4 pixels to the bar, and its height, 4.
  constexpr std::int32_t kBottom = Fixture::kRowsTop + Fixture::kLowRow + (2 * 24) + 8;
  constexpr std::int32_t kBar = kBottom - 14;
  Fixture fixture;
  ListSource source("Books", {{.label = "Emma", .second = "Austen", .third = "Volume", .value = "25%", .percent = 25},
                              {.label = "Walden", .percent = 50}});
  source.current = 9;
  source.progress = 0;
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  ASSERT_EQ(spots.parts.count, 2U);
  EXPECT_EQ(spots.parts.rows[0].bottom, kBottom);
  EXPECT_EQ(spots.room.bar, 8);
  EXPECT_EQ(fixture.TextBetween(61, 62).size(), 4U);
  EXPECT_EQ(fixture.TextBetween(85, 86).size(), 9U) << "the second line, and the value in the middle of the three";
  EXPECT_EQ(fixture.TextBetween(109, 110).size(), 6U);
  // The bar ends where the label has to, half a line before the value, which is
  // 28 pixels wide: 328 pixels, a quarter of them black.
  for (const std::int32_t y : {kBar, kBar + 3}) {
    EXPECT_TRUE(fixture.InkAlong(Fixture::kLeft, y, 82));
    EXPECT_FALSE(fixture.InkAlong(Fixture::kLeft + 82, y, 1));
    EXPECT_TRUE(fixture.InkAlong(Fixture::kLeft + 82, y, 246, 1));
    EXPECT_FALSE(fixture.InkAlong(Fixture::kLeft + 328, y, 1, 1));
  }
  EXPECT_FALSE(fixture.InkAlong(Fixture::kLeft, kBar - 1, 1));
  EXPECT_FALSE(fixture.InkAlong(Fixture::kLeft, kBar + 4, 1));
  // A row whose item has no bar has none, whatever its text says.
  EXPECT_EQ(spots.parts.rows[1].bottom, kBottom + Fixture::kRow);
}

TEST(MenuDrawer, KeepsTheHeightOfARowWhoseThirdLineAndPercentageAreNotKnown) {
  Fixture fixture;
  ListSource source("Books", {{.label = "Emma", .second = "Austen"}});
  source.current = 9;
  source.progress = 0;
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  EXPECT_EQ(spots.parts.rows[0].bottom, Fixture::kRowsTop + Fixture::kLowRow + (2 * 24) + 8);
  // Half a line lower than with a third line, and no bar within the mark's outline.
  EXPECT_EQ(fixture.TextBetween(73, 74).size(), 4U);
  EXPECT_EQ(fixture.TextBetween(97, 98).size(), 6U);
  for (std::int32_t y = Fixture::kRowsTop + 9; y < spots.parts.rows[0].bottom - 9; ++y) {
    EXPECT_FALSE(fixture.InkAlong(Fixture::kLeft, y, 1) || fixture.InkAlong(Fixture::kLeft, y, 1, 1)) << y;
  }
}

TEST(MenuDrawer, DrawsAPictureOrItsEmptyFrameBeforeTheTextOfARow) {
  // The room is as high as three lines and the bar with the space above it, and
  // the text begins half a line after it.
  constexpr std::int32_t kTop = Fixture::kRowsTop + 9;
  constexpr RowPictureSize kRoom{.width = 53, .height = 80};
  constexpr std::int32_t kText = Fixture::kLeft + kRoom.width + 12;
  constexpr RowPictureSize kPicture{.width = 53, .height = 60};
  Fixture fixture;
  const std::vector<std::uint8_t> own(16 + bn::draw::PictureBytes(kPicture.width, kPicture.height), 0xFF);
  for (const bool ready : {false, true}) {
    SCOPED_TRACE(ready);
    const RowPictureSize shown = ready ? kPicture : RowPictureSize{};
    const std::int32_t top = ready ? kTop + 10 : kTop;
    const std::int32_t bottom = ready ? top + kPicture.height : kTop + kRoom.height;
    ListSource source("Books", {{.label = "Emma",
                                 .second = "Austen",
                                 .third = "Volume",
                                 .value = "25%",
                                 .percent = 25,
                                 .picture = RowPicture{.at = 16, .size = shown}},
                                {.label = "Walden"}});
    source.current = 9;
    source.progress = 0;
    Menu menu(source);
    menu.Open(0);
    EXPECT_EQ(fixture.drawer.PictureRoom(source.MenuItemAt(0, 0), fixture.panel, Fixture::kMargin), kRoom);
    fixture.panel.UseOwnPictures(own);
    const MenuDrawer::Spots spots = fixture.Draw(menu);
    EXPECT_EQ(spots.parts.rows[0].bottom, Fixture::kRowsTop + Fixture::kLowRow + (2 * 24) + 8) << "as without one";
    for (const std::int32_t line : {61, 85, 109}) {
      const std::vector<Placed> text = fixture.TextBetween(line, line + 1);
      ASSERT_FALSE(text.empty());
      EXPECT_EQ(std::ranges::min(text, {}, &Placed::x).x, kText);
    }
    EXPECT_EQ(fixture.TextOf(spots.parts, 1).front().x, Fixture::kLeft);
    // The bar begins with the text, a quarter of the 263 pixels black.
    EXPECT_TRUE(fixture.InkAlong(kText, kTop + 76, 65));
    EXPECT_FALSE(fixture.InkAlong(kText - 1, kTop + 76, 1));

    const auto isOwn = [](const Placed& piece) { return piece.kind == Placed::Kind::kOwn; };
    ASSERT_EQ(std::ranges::count_if(fixture.panel.Glyphs(), isOwn), ready ? 1 : 0);
    if (ready) {
      const Placed picture = *std::ranges::find_if(fixture.panel.Glyphs(), isOwn);
      EXPECT_EQ(picture.x, Fixture::kLeft);
      EXPECT_EQ(picture.y, top);
      EXPECT_EQ(picture.width, kPicture.width);
      EXPECT_EQ(picture.height, kPicture.height);
    }
    // A light line around it, just inside its edges.
    EXPECT_TRUE(fixture.InkAlong(Fixture::kLeft, top, kRoom.width, 1));
    EXPECT_TRUE(fixture.InkAlong(Fixture::kLeft, bottom - 1, kRoom.width, 1));
    EXPECT_FALSE(fixture.InkAlong(Fixture::kLeft + 5, top - 1, 1, 1) ||
                 fixture.InkAlong(Fixture::kLeft + 5, bottom, 1, 1));
    EXPECT_TRUE(fixture.InkAlong(Fixture::kLeft, top + 9, 1, 1));
    EXPECT_FALSE(fixture.InkAlong(Fixture::kLeft + 5, top + 9, 1, 1));
    EXPECT_TRUE(fixture.InkAlong(Fixture::kLeft + kRoom.width - 1, top + 9, 1, 1));
  }
}

TEST(MenuDrawer, LeavesTheRoomForAPictureBlankWhereTheRowHasNone) {
  Fixture fixture;
  ListSource source("Books", {{.label = "Emma"},
                              {.label = "Persuasion", .second = "Austen", .picture = RowPicture{}},
                              {.label = "Walden", .second = "Thoreau", .picture = RowPicture{.blank = true}}});
  source.current = 9;
  source.progress = 0;
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  EXPECT_EQ(fixture.TextOf(spots.parts, 2).front().x, fixture.TextOf(spots.parts, 1).front().x);
  EXPECT_GT(fixture.TextOf(spots.parts, 2).front().x, Fixture::kLeft);
  // The frame's left edge is a line of light ink. The blank room has none.
  const auto framed = [&fixture, &spots](std::size_t row) {
    std::int32_t pixels = 0;
    for (std::int32_t y = spots.parts.rows[row].top + 1; y < spots.parts.rows[row].bottom - 1; ++y) {
      pixels += fixture.InkAlong(Fixture::kLeft, y, 1, 1) ? 1 : 0;
    }
    return pixels;
  };
  EXPECT_GT(framed(1), 20);
  EXPECT_LE(framed(2), 2) << "the line between two rows alone";
}

TEST(MenuDrawer, PutsLinesInItalicsOnTheRegularsBaselineWhereTheirFacesDiffer) {
  // The italic's baseline is 3 pixels lower in its line than the regular's.
  Fixture fixture(Fixture::kHeight, 0, 0, 3);
  ListSource source("Books", {{.label = "Emma", .second = "Austen", .third = "Volume", .secondItalic = true}});
  source.current = 9;
  source.progress = 0;
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  std::map<std::int32_t, std::size_t> baselines;
  for (const Placed& glyph : fixture.TextOf(spots.parts, 0)) {
    ++baselines[glyph.y + glyph.height];
  }
  EXPECT_EQ(baselines, (std::map<std::int32_t, std::size_t>{{73, 4}, {97, 6}, {121, 6}}));
}

TEST(MenuDrawer, OutlinesTheMarkedRowUnlessAFingerHasNoNeedOfIt) {
  Fixture fixture;
  ListSource source("Menu", 3);
  source.current = 1;
  Menu menu(source);
  menu.Open(0);
  const auto outlined = [&fixture](const PartSpots::Row& row) {
    const std::int32_t middle = (row.top + row.bottom) / 2;
    return fixture.InkAlong(0, row.top, Fixture::kWidth) && fixture.InkAlong(0, row.bottom - 1, Fixture::kWidth) &&
           fixture.InkAlong(0, middle, 2) && fixture.InkAlong(Fixture::kWidth - 2, middle, 2) &&
           !fixture.InkAlong(2, middle, 1);
  };
  // The outline's 2 pixels cover the line of 1 above the row and the one below.
  const auto linesMeet = [&fixture](const PartSpots::Row& row) {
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

TEST(MenuDrawer, DrawsOnlyTheLabelInBoldWhenARowAsksForIt) {
  Fixture fixture;
  ListSource source("About", {{.label = "FatFs", .second = "ChaN", .labelBold = true}, {.label = "Emma"}});
  source.current = 9;
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  const std::vector<Placed> row = fixture.TextOf(spots.parts, 0);
  ASSERT_EQ(row.size(), 9U);
  EXPECT_EQ(std::ranges::count(row, std::uint16_t{Fixture::kBoldHeight}, &Placed::height), 5);
  EXPECT_LT(fixture.TextOf(spots.parts, 1).front().height, Fixture::kBoldHeight);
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

TEST(MenuDrawer, GivesATitleTheLinesItNeedsWhereTheListAsksForThem) {
  Fixture fixture;
  // Three words fill a line, so seven take three.
  ListSource source(SampleOf(7), 2);
  source.wrapsTitle = true;
  source.detail = "detail";
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu, {.touch = true, .mark = false});
  ASSERT_EQ(spots.parts.count, 2U);
  EXPECT_EQ(spots.parts.rows[0].top, Fixture::kRowsTop + 2 * 24);
  EXPECT_EQ(spots.parts.rows[1].bottom, spots.parts.rows[0].top + 2 * Fixture::kRow);
  // The title in bold has all of the page's width: no detail, and no Back.
  const std::vector<Placed> title = fixture.TextBetween(0, spots.parts.rows[0].top);
  EXPECT_EQ(title.size(), 7U * 9U);
  EXPECT_TRUE(std::ranges::all_of(title, [](const Placed& glyph) { return glyph.height == Fixture::kBoldHeight; }));
  EXPECT_FALSE(spots.parts.Has(PartSpots::Part::kBack));
  EXPECT_TRUE(fixture.InkAlong(0, spots.parts.rows[0].top - 2, Fixture::kWidth));
  // A tap on the title is on nothing, and one on a row is on the row.
  EXPECT_EQ(spots.At(300, 20).kind, MenuTap::Kind::kNothing);
  EXPECT_EQ(spots.At(300, spots.parts.rows[0].top + 4).kind, MenuTap::Kind::kItem);
  // A finger can still swipe back to where the list was opened from.
  EXPECT_TRUE(spots.Gestures().leftEdge);

  // A title of one line has the title bar of any other list.
  ListSource shorter("Books", 2);
  shorter.wrapsTitle = true;
  Menu small(shorter);
  small.Open(0);
  EXPECT_EQ(fixture.Draw(small).parts.rows[0].top, Fixture::kRowsTop);
}

TEST(MenuDrawer, LeavesTheRowsTheLowerHalfOfThePageBelowATitleOfManyLines) {
  // The lowest page that a device of this project has, and a lower one.
  for (const std::uint16_t height : {std::uint16_t{600}, std::uint16_t{300}}) {
    Fixture fixture(height);
    ListSource source(SampleOf(200), 2);
    source.wrapsTitle = true;
    Menu menu(source);
    menu.Open(0);
    const MenuDrawer::Spots spots = fixture.Draw(menu, {.hints = true});
    ASSERT_EQ(spots.parts.count, 2U) << height;
    EXPECT_LE(spots.parts.rows[1].bottom, height - Fixture::kHints);
    // The title has as many lines of 24 pixels as end above the middle, and the
    // rows begin 11 below the last, as they do below a title of one line.
    const std::int32_t lines = ((height / 2) - 12) / 24;
    EXPECT_EQ(spots.parts.rows[0].top, 12 + (lines * 24) + 11);
    EXPECT_EQ(fixture.TextBetween(0, spots.parts.rows[0].top).size(), static_cast<std::size_t>(lines) * 27);
  }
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
  // Eight rows for a finger fit above the foot, which begins at 543.
  MenuDrawer::Spots spots = fixture.Draw(menu, {.touch = true});
  const std::int32_t footTop = Fixture::kHeight - Fixture::kTouchFoot;
  EXPECT_EQ(spots.parts.count, 8U);
  EXPECT_NE(spots.At(300, footTop - 1).kind, MenuTap::Kind::kLater);
  // "1 of 4" and "Next", with its arrow.
  EXPECT_EQ(fixture.TextBetween(footTop, Fixture::kHeight).size(), 4U + 5U);
  EXPECT_EQ(RightmostOf(fixture.TextBetween(footTop, Fixture::kHeight)), Fixture::kRight);
  EXPECT_EQ(spots.At(100, footTop).kind, MenuTap::Kind::kNothing);
  const MenuTap later = spots.At(300, footTop);
  EXPECT_EQ(later.kind, MenuTap::Kind::kLater);
  EXPECT_EQ(later.index, 8U);

  EXPECT_EQ(menu.Tap(later), Menu::Result::kMoved);
  spots = fixture.Draw(menu, {.touch = true});
  EXPECT_EQ(spots.first, 8U);
  EXPECT_EQ(fixture.TextBetween(footTop, Fixture::kHeight).size(), 9U + 4U + 5U);
  EXPECT_EQ(spots.At(100, footTop).kind, MenuTap::Kind::kEarlier);
  EXPECT_EQ(spots.At(100, footTop).index, 0U);
  EXPECT_EQ(spots.At(200, Fixture::kRowsTop).index, 8U);

  EXPECT_EQ(menu.Tap(spots.At(300, footTop)), Menu::Result::kMoved);
  spots = fixture.Draw(menu, {.touch = true});
  EXPECT_EQ(spots.first, 16U);
  EXPECT_EQ(menu.Tap(spots.At(300, footTop)), Menu::Result::kMoved);
  spots = fixture.Draw(menu, {.touch = true});
  EXPECT_EQ(spots.first, 24U);
  EXPECT_EQ(spots.parts.count, 6U);
  EXPECT_EQ(spots.At(300, footTop).kind, MenuTap::Kind::kNothing);
  EXPECT_EQ(spots.At(100, footTop).kind, MenuTap::Kind::kEarlier);
  EXPECT_EQ(spots.At(100, footTop).index, 16U);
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
  Fixture fixture(596, 64);
  const std::vector<MenuDrawer::Row> rows(4, MenuDrawer::Row{.label = "A"});
  const auto words = SampleOf(60);
  const auto spots = fixture.drawer.DrawRows("Text", rows, 0, fixture.panel, Fixture::kMargin, {}, {}, {.text = words});
  ASSERT_EQ(spots.count, 4U);
  EXPECT_EQ(spots.rows[3].bottom, 275);
  const auto last = fixture.TextBetween(563, 587);
  ASSERT_FALSE(last.empty());
  EXPECT_EQ(LeftmostOf(last), 32);
}

TEST(MenuDrawer, DrawsASampleBelowAPagesRowsInAsManyLinesAsFit) {
  Fixture fixture;
  const std::string words = SampleOf(60);
  const std::vector<MenuDrawer::Row> rows(4, MenuDrawer::Row{.label = "A", .value = "b"});
  // The rows end at 275, and the sample's first line begins a line lower, at
  // 299. Its lines go on, 24 apart, to the last that ends at least 9 above the
  // bottom, the twelfth.
  const PartSpots spots =
      fixture.drawer.DrawRows("Text", rows, 0, fixture.panel, Fixture::kMargin, {}, {}, {.text = words});
  EXPECT_EQ(spots.rows[3].bottom, 275);
  EXPECT_TRUE(fixture.TextBetween(275, 299).empty());
  for (std::int32_t line = 0; line < 12; ++line) {
    const std::int32_t top = 299 + (line * 24);
    EXPECT_EQ(fixture.TextBetween(top, top + 24).size(), 3U * 9U) << line;
  }
  EXPECT_TRUE(fixture.TextBetween(587, 600).empty());
  // A tap on the sample lands on nothing.
  EXPECT_EQ(spots.At(200, 300).part, PartSpots::Part::kNothing);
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
  const PartSpots spots = fixture.drawer.DrawRows("Text", rows, 0, fixture.panel, Fixture::kMargin, {.mark = false});
  EXPECT_EQ(spots.rows[0].bottom - spots.rows[0].top, Fixture::kRow);
  for (const Placed& placed : fixture.panel.Glyphs()) {
    EXPECT_TRUE(placed.kind == Placed::Kind::kGlyph || placed.width > 20) << placed.x;
  }
}

// A row with a slider is 67 tall: its line of text, a third of a line, and the
// knob, two thirds of a line tall, with 9 above and below and the line between
// rows. A touch screen has a button on each side of the track.
// The tabs of a page 400 wide: one from 0 to 133, one to 266 and one to 400.
// Their names begin 12 down, and the line under them is 2 thick, from 48.
constexpr std::array<std::string_view, 3> kTabs = {"One", "Two", "Three"};
constexpr std::int32_t kTabsBottom = 50;

TEST(MenuDrawer, SaysWhichPageItIsBetweenPreviousAndNextOnlyWhereThatFits) {
  Fixture fixture;
  bn::ui::ScreenText text(fixture.setting, fixture.measure);
  bn::ui::PageParts parts(fixture.panel, text, Fixture::kMargin);
  // Previous ends at 109 and Next begins at 331. A line's height from each, 134
  // pixels are left around the page's middle.
  for (const auto& [pages, fits] : {std::pair{std::size_t{10001}, true}, {std::size_t{100001}, false}}) {
    fixture.panel.Clear();
    PartSpots spots;
    const std::int32_t top =
        parts.PlaceFoot({.number = pages - 2, .pages = pages, .touch = true}, Fixture::kHeight, spots);
    // "10000 of 10001" is 128 wide, and "100000 of 100001" 148.
    EXPECT_EQ(fixture.TextBetween(top, Fixture::kHeight).size(), 9U + 5U + (fits ? 12U : 0U)) << pages;
    EXPECT_TRUE(spots.Has(PartSpots::Part::kEarlier));
    EXPECT_TRUE(spots.Has(PartSpots::Part::kLater));
  }
  // The first page has only Next, which leaves 214 pixels around the middle.
  for (const auto& [pages, digits] :
       {std::pair{std::size_t{10'000'000'000'000'000}, 17U}, {std::size_t{100'000'000'000'000'000}, 0U}}) {
    fixture.panel.Clear();
    PartSpots spots;
    const std::int32_t top = parts.PlaceFoot({.number = 0, .pages = pages, .touch = true}, Fixture::kHeight, spots);
    // "1 of " and 17 digits are 208 wide, and with 18 digits 218.
    EXPECT_EQ(fixture.TextBetween(top, Fixture::kHeight).size(), 5U + (digits > 0 ? 3U + digits : 0U)) << pages;
    EXPECT_FALSE(spots.Has(PartSpots::Part::kEarlier));
  }
}

TEST(MenuDrawer, NamesAPagesScreensInTabsAcrossItsTopWithTheOneShownInverted) {
  Fixture fixture;
  ListSource source("Menu", 2);
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu, {.touch = true, .tabs = {.names = kTabs, .shown = 1}});
  // Each name is in the middle of its tab, and the one shown is in bold.
  const auto names = fixture.TextBetween(0, 48);
  ASSERT_EQ(names.size(), 3U + 3U + 5U);
  EXPECT_EQ(names[0].x, (133 - 28) / 2);
  EXPECT_EQ(names[3].x, 133 + ((133 - 28) / 2));
  EXPECT_EQ(names[3].height, Fixture::kBoldHeight);
  EXPECT_NE(names[0].height, Fixture::kBoldHeight);
  EXPECT_NE(names[6].height, Fixture::kBoldHeight);
  EXPECT_TRUE(fixture.InkAlong(0, 48, Fixture::kWidth));
  // The whole tab is inverted, after its name is placed, and nothing else is.
  std::vector<Placed> inverted;
  for (const Placed& piece : fixture.panel.Glyphs()) {
    if (piece.kind == Placed::Kind::kInvert) {
      inverted.push_back(piece);
    }
  }
  std::int32_t pixels = 0;
  for (const Placed& piece : inverted) {
    EXPECT_GE(piece.x, 133);
    EXPECT_LE(piece.x + piece.width, 266);
    EXPECT_LE(piece.y + piece.height, 48);
    pixels += piece.width * piece.height;
  }
  EXPECT_EQ(pixels, 133 * 48);
  // The title bar and the rows are where they would be without tabs, but lower.
  EXPECT_EQ(spots.parts.rows[0].top, kTabsBottom + Fixture::kRowsTop);
  EXPECT_EQ(spots.room.whole, Fixture::kHeight - kTabsBottom - Fixture::kRowsTop);
  // A finger is on the tab under it, and on Back only below the tabs.
  for (const auto& [x, tab] : {std::pair{0, 0U}, {132, 0U}, {133, 1U}, {266, 2U}, {399, 2U}}) {
    EXPECT_EQ(spots.At(x, 0).kind, MenuTap::Kind::kTab) << x;
    EXPECT_EQ(spots.At(x, kTabsBottom - 1).index, tab) << x;
  }
  EXPECT_EQ(spots.At(399, kTabsBottom).kind, MenuTap::Kind::kBack);
}

TEST(MenuDrawer, LeavesOutTheTitleBarOfAPageWithTabsThatAsksForNone) {
  Fixture fixture;
  ListSource source("Menu", 2);
  Menu menu(source);
  menu.Open(0);
  const Frame frame{.touch = true, .tabs = {.names = kTabs}, .title = false};
  const MenuDrawer::Spots spots = fixture.Draw(menu, frame);
  EXPECT_EQ(spots.parts.rows[0].top, kTabsBottom);
  EXPECT_FALSE(spots.parts.Has(PartSpots::Part::kBack));
  EXPECT_EQ(fixture.drawer.ListRoom(fixture.panel, Fixture::kMargin, frame).whole, Fixture::kHeight - kTabsBottom);
  // So does a page of controls.
  const std::array<MenuDrawer::Row, 1> rows = {MenuDrawer::Row{.label = "Light"}};
  const PartSpots page = fixture.drawer.DrawRows("Controls", rows, 0, fixture.panel, Fixture::kMargin, frame);
  EXPECT_EQ(page.rows[0].top, kTabsBottom);
  EXPECT_EQ(page.At(399, 0).part, PartSpots::Part::kTab);
}

TEST(MenuDrawer, PutsTheTabsNamesOnOneBaselineAndCutsALongOneShortWithinItsTab) {
  // The bold's baseline is 3 pixels lower in its line than the regular's.
  Fixture fixture(Fixture::kHeight, 0, 3);
  ListSource source("Menu", 1);
  Menu menu(source);
  menu.Open(0);
  constexpr std::array<std::string_view, 3> kLong = {"One", "Much too long for a tab", "Three"};
  static_cast<void>(fixture.Draw(menu, {.tabs = {.names = kLong, .shown = 1}}));
  std::vector<Placed> shown;
  std::vector<Placed> others;
  for (const Placed& glyph : fixture.TextBetween(0, 48)) {
    (glyph.x >= 133 && glyph.x < 266 ? shown : others).push_back(glyph);
  }
  ASSERT_GT(shown.size(), 3U);
  ASSERT_EQ(others.size(), 3U + 5U);
  EXPECT_EQ(shown[0].height, Fixture::kBoldHeight);
  EXPECT_EQ(shown[0].y + shown[0].height, others[0].y + others[0].height);
  EXPECT_EQ(shown.back().width, Fixture::kEllipsisWidth);
  // A quarter of a line from either side of the tab.
  EXPECT_GE(LeftmostOf(shown), 133 + 6);
  EXPECT_LE(RightmostOf(shown), 266 - 6);
}

TEST(MenuDrawer, HasNoMoreTabsThanAPageHasRoomFor) {
  Fixture fixture;
  ListSource source("Menu", 1);
  Menu menu(source);
  menu.Open(0);
  constexpr std::array<std::string_view, 5> kTooMany = {"a", "b", "c", "d", "e"};
  const MenuDrawer::Spots spots = fixture.Draw(menu, {.tabs = {.names = kTooMany}});
  EXPECT_EQ(fixture.TextBetween(0, 48).size(), PartSpots::kMostTabs);
  EXPECT_EQ(spots.At(399, 0).index, PartSpots::kMostTabs - 1);
}

TEST(MenuDrawer, SaysWhetherTheLastTwoButtonsTurnPagesOrGoFromTabToTab) {
  Fixture fixture;
  const auto hints = [&fixture](std::size_t rows, bool marked) {
    ListSource source("Menu", rows);
    Menu menu(source);
    menu.Open(0);
    static_cast<void>(fixture.Draw(menu, {.hints = true, .tabs = {.names = kTabs, .marked = marked}}));
    return fixture.TextBetween(Fixture::kHeight - Fixture::kHints, Fixture::kHeight).size();
  };
  // "Back", "Pick", and "Tab" with an arrow twice.
  EXPECT_EQ(hints(2, false), 4U + 4U + 4U + 4U);
  // "Page" with an arrow twice, where there are pages to turn.
  EXPECT_EQ(hints(30, false), 4U + 4U + 5U + 5U);
  // While the tabs have the mark, there is nothing to pick.
  EXPECT_EQ(hints(30, true), 4U + 4U + 4U);
  EXPECT_EQ(hints(2, true), 4U + 4U + 4U);

  // Back can say where it leads.
  ListSource source("Menu", 2);
  source.leave = "Library";
  Menu menu(source);
  menu.Open(0);
  static_cast<void>(fixture.Draw(menu, {.hints = true}));
  EXPECT_EQ(fixture.TextBetween(Fixture::kHeight - Fixture::kHints, Fixture::kHeight).size(), 7U + 4U);
}

TEST(MenuDrawer, OutlinesTheTabShownInPlaceOfARowWhileTheTabsHaveTheMark) {
  Fixture fixture;
  ListSource source("Menu", 2);
  Menu menu(source);
  menu.Open(0);
  // The strips of black ink in the tabs, and how many below them are the sides of an outline.
  const auto strips = [&fixture, &menu](bool marked) {
    static_cast<void>(fixture.Draw(menu, {.tabs = {.names = kTabs, .shown = 1, .marked = marked}, .title = false}));
    std::pair<std::vector<Placed>, std::size_t> found;
    for (const Placed& piece : fixture.panel.Glyphs()) {
      if (piece.kind != Placed::Kind::kInk || piece.ink != bn::ui::GlyphPanel::kBlack) {
        continue;
      }
      if (piece.y + piece.height <= 48) {
        found.first.push_back(piece);
      } else if (piece.height > 10) {
        ++found.second;
      }
    }
    return found;
  };
  const auto [none, marks] = strips(false);
  EXPECT_TRUE(none.empty());
  const auto [outline, others] = strips(true);
  EXPECT_EQ(marks, 2U);
  EXPECT_EQ(others, 0U) << "no row has the mark now";
  ASSERT_FALSE(outline.empty());
  // Inside the tab on every side, so that the black around it shows.
  EXPECT_GT(LeftmostOf(outline), 133);
  EXPECT_LT(RightmostOf(outline), 266);
  std::int32_t top = 48;
  std::int32_t bottom = 0;
  for (const Placed& piece : outline) {
    top = std::min<std::int32_t>(top, piece.y);
    bottom = std::max<std::int32_t>(bottom, piece.y + piece.height);
  }
  EXPECT_GT(top, 0);
  EXPECT_LT(bottom, 48);
}

TEST(MenuDrawer, GoesBackAtASwipeFromTheEdgeAlsoWhereTheTabsReplaceTheTitleBar) {
  Fixture fixture;
  ListSource source("Menu", 2);
  Menu menu(source);
  menu.Open(0);
  const auto right = [&fixture, &menu](bool touch, bool back) {
    return fixture.Draw(menu, {.touch = touch, .back = back, .tabs = {.names = kTabs}, .title = false})
        .ForSwipe(bn::ui::Swipe::kRight)
        .kind;
  };
  EXPECT_EQ(right(true, true), MenuTap::Kind::kBack);
  EXPECT_EQ(right(true, false), MenuTap::Kind::kNothing);
  EXPECT_EQ(right(false, true), MenuTap::Kind::kNothing);
}

TEST(MenuDrawer, SaysWhatTheReaderCanDoAboutANoteUnderTabs) {
  Fixture fixture;
  const MenuDrawer::Note note{.title = "None", .text = "Copy some", .action = "Look again"};
  // Over the button that does it, between the tabs' own.
  const Frame frame{.hints = true, .tabs = {.names = kTabs}, .title = false};
  PartSpots spots = fixture.drawer.DrawNote(note, fixture.panel, Fixture::kMargin, frame);
  EXPECT_EQ(fixture.TextBetween(Fixture::kHeight - Fixture::kHints, Fixture::kHeight).size(), 9U + 4U + 4U);
  EXPECT_EQ(fixture.TextBetween(0, kTabsBottom).size(), 3U + 3U + 5U);
  EXPECT_EQ(fixture.TextBetween(kTabsBottom, Fixture::kHeight - Fixture::kHints).size(), 4U + 8U);
  EXPECT_EQ(spots.count, 0U);
  EXPECT_EQ(spots.At(399, 0).part, PartSpots::Part::kTab);
  // For a finger, in a row under the text; and also without a row of buttons.
  for (const Frame& tapped : {Frame{.touch = true, .hints = true, .tabs = {.names = kTabs}},
                              Frame{.touch = true, .tabs = {.names = kTabs}}, Frame{.tabs = {.names = kTabs}}}) {
    spots = fixture.drawer.DrawNote(note, fixture.panel, Fixture::kMargin, tapped);
    ASSERT_EQ(spots.count, 1U);
    EXPECT_EQ(fixture.TextBetween(spots.rows[0].top, spots.rows[0].bottom).size(), 9U);
    EXPECT_GT(spots.rows[0].top, kTabsBottom + Fixture::kRowsTop);
    EXPECT_EQ(spots.rows[0].bottom - spots.rows[0].top, Fixture::kRow) << "high enough for a finger";
  }
  // A long note leaves room for the row.
  const std::string text = SampleOf(90);
  spots = fixture.drawer.DrawNote({.title = "None", .text = text, .action = "Look again"}, fixture.panel,
                                  Fixture::kMargin, {.touch = true, .tabs = {.names = kTabs}});
  ASSERT_EQ(spots.count, 1U);
  EXPECT_LE(spots.rows[0].bottom, Fixture::kHeight);
  EXPECT_EQ(fixture.TextBetween(spots.rows[0].top, spots.rows[0].bottom).size(), 9U);
  // A note alone has nothing to act on.
  EXPECT_EQ(fixture.drawer.DrawNote({.title = "None", .text = text}, fixture.panel, Fixture::kMargin, {}).areaCount,
            0U);
}

TEST(MenuDrawer, HasADetailAtTheRightOfATitleBarUnlessBackIsThere) {
  Fixture fixture;
  ListSource source(std::string(60, 'a'), 1);
  source.detail = "12 books";
  Menu menu(source);
  menu.Open(0);
  MenuDrawer::Spots spots = fixture.Draw(menu);
  // It is placed before the title, which is cut short a line's height before
  // it. It has no line under it, and nothing to tap.
  auto bar = fixture.TextBetween(0, 45);
  EXPECT_EQ(bar[6].x + bar[6].width, Fixture::kRight);
  const std::int32_t left = bar[0].x;
  bar.erase(bar.begin(), bar.begin() + 7);
  EXPECT_LE(RightmostOf(bar), left - 24);
  EXPECT_GT(RightmostOf(bar), left - 24 - 10);
  EXPECT_EQ(spots.parts.areaCount, 0U);
  spots = fixture.Draw(menu, {.touch = true});
  bar = fixture.TextBetween(0, 45);
  EXPECT_EQ(bar[3].x + bar[3].width, Fixture::kRight);
  EXPECT_GT(RightmostOf({bar.begin() + 4, bar.end()}), left);
  EXPECT_EQ(spots.At(300, 10).kind, MenuTap::Kind::kBack);
}

TEST(MenuDrawer, PutsAHeadingOverTheRowThatBeginsAGroup) {
  Fixture fixture;
  ListSource source("Menu", 4);
  source.current = 9;
  source.headings = {{1, {.text = "Group", .detail = "Sort", .acts = true}}};
  Menu menu(source);
  menu.Open(0);
  // A heading is 46 tall: 12 above its text, the line, 9 below it, and 1.
  constexpr std::int32_t kHeading = 46;
  constexpr std::int32_t kTop = Fixture::kRowsTop + Fixture::kRow;
  MenuDrawer::Spots spots = fixture.Draw(menu, {.touch = true});
  ASSERT_EQ(spots.parts.count, 4U);
  EXPECT_EQ(spots.room.heading, kHeading);
  EXPECT_EQ(spots.parts.rows[0].bottom, kTop);
  EXPECT_EQ(spots.parts.rows[1].top, kTop + kHeading);
  EXPECT_EQ(spots.parts.rows[2].top, spots.parts.rows[1].bottom);
  const auto heading = fixture.TextBetween(kTop, kTop + kHeading);
  ASSERT_EQ(heading.size(), 4U + 5U);
  EXPECT_EQ(heading[3].x + heading[3].width, Fixture::kRight);
  EXPECT_EQ(heading[4].x, Fixture::kLeft);
  EXPECT_EQ(heading[4].height, Fixture::kBoldHeight);
  EXPECT_TRUE(fixture.InkAlong(0, kTop + kHeading - 1, Fixture::kWidth));
  // The detail is underlined, two lines' thickness below its baseline, and a
  // finger acts on it in the right half of the heading only.
  const std::int32_t under = heading[0].y + heading[0].height + 2;
  EXPECT_TRUE(fixture.InkAlong(heading[0].x, under, Fixture::kRight - heading[0].x));
  EXPECT_FALSE(fixture.InkAlong(heading[0].x - 1, under, 1));
  EXPECT_EQ(spots.At(200, kTop).kind, MenuTap::Kind::kDetail);
  EXPECT_EQ(spots.At(399, kTop + kHeading - 1).index, 1U);
  EXPECT_EQ(spots.At(199, kTop).kind, MenuTap::Kind::kNothing);
  EXPECT_EQ(spots.At(200, kTop - 1).kind, MenuTap::Kind::kItem);
  EXPECT_EQ(spots.At(200, kTop + kHeading).kind, MenuTap::Kind::kItem);

  // For buttons it is plain text.
  spots = fixture.Draw(menu);
  EXPECT_EQ(spots.At(399, kTop).kind, MenuTap::Kind::kNothing);
  EXPECT_FALSE(fixture.InkAlong(heading[0].x, under, 1));
}

TEST(MenuDrawer, SaysWhichItemAHeadingIsOverOnALaterPageToo) {
  Fixture fixture;
  ListSource source("Menu", 30);
  source.headings = {{14, {.text = "Group", .detail = "Sort", .acts = true}}};
  Menu menu(source);
  menu.Open(0);
  menu.MarkAt(14);
  const MenuDrawer::Spots spots = fixture.Draw(menu, {.touch = true});
  ASSERT_GT(spots.first, 0U);
  ASSERT_LT(spots.first, 14U);
  const std::int32_t top = spots.parts.rows.at(13 - spots.first).bottom;
  EXPECT_EQ(spots.At(300, top).kind, MenuTap::Kind::kDetail);
  EXPECT_EQ(spots.At(300, top).index, 14U);
}

TEST(MenuDrawer, DrawsHeadingsWhiteOnBlackInAListThatAsksForThat) {
  Fixture fixture;
  ListSource source("Menu", 4);
  source.headings = {{1, {.text = "Group", .detail = "Sort"}}};
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots plain = fixture.Draw(menu);
  EXPECT_TRUE(fixture.Inverted().empty());
  source.invertsHeadings = true;
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  // The heading has 9 above its text and 9 below it, 3 less than a plain one, and
  // is black from the row before it to the black line under it.
  constexpr std::int32_t kTop = Fixture::kRowsTop + Fixture::kRow;
  constexpr std::int32_t kLine = kTop + 42;
  EXPECT_EQ(spots.room.heading, plain.room.heading - 3);
  EXPECT_EQ(spots.parts.rows[1].top, plain.parts.rows[1].top - 3);
  EXPECT_EQ(fixture.drawer.ListRoom(fixture.panel, Fixture::kMargin, {}, true).heading, spots.room.heading);
  EXPECT_EQ(spots.parts.rows[1].top, kLine + 1);
  std::int32_t pixels = 0;
  for (const Placed& piece : fixture.Inverted()) {
    EXPECT_GE(piece.y, kTop);
    EXPECT_LE(piece.y + piece.height, kLine);
    pixels += piece.width * piece.height;
  }
  EXPECT_EQ(pixels, Fixture::kWidth * (kLine - kTop));
  EXPECT_TRUE(fixture.InkAlong(0, kLine, Fixture::kWidth));
  // Its texts were placed first, so they are white.
  const auto pieces = fixture.panel.Glyphs();
  const auto band = std::ranges::find(pieces, Placed::Kind::kInvert, &Placed::kind);
  EXPECT_EQ(std::count_if(pieces.begin(), band,
                          [](const Placed& piece) {
                            return piece.kind == Placed::Kind::kGlyph && piece.y >= kTop && piece.y < kLine;
                          }),
            4 + 5);
}

TEST(MenuDrawer, RepeatsAGroupsHeadingOverTheFirstRowOfAPageThatContinuesIt) {
  Fixture fixture;
  ListSource source("Menu", 30);
  source.headings = {{1, {.text = "Group", .detail = "Sort", .acts = true}}};
  source.repeatsHeadings = true;
  Menu menu(source);
  menu.Open(0);
  menu.MarkAt(fixture.Draw(menu, {.touch = true}).after);
  const MenuDrawer::Spots spots = fixture.Draw(menu, {.touch = true});
  ASSERT_GT(spots.first, 1U);
  // The heading takes its room from the rows, and is drawn as over its own row.
  constexpr std::int32_t kHeading = 46;
  EXPECT_EQ(spots.parts.rows[0].top, Fixture::kRowsTop + kHeading);
  EXPECT_EQ(fixture.TextBetween(Fixture::kRowsTop, Fixture::kRowsTop + kHeading).size(), 4U + 5U);
  EXPECT_LE(spots.parts.rows.at(spots.parts.count - 1).bottom, Fixture::kRowsTop + spots.room.footed);
  // Its detail names the row under it.
  EXPECT_EQ(spots.At(300, Fixture::kRowsTop).kind, MenuTap::Kind::kDetail);
  EXPECT_EQ(spots.At(300, Fixture::kRowsTop).index, spots.first);

  source.repeatsHeadings = false;
  EXPECT_EQ(fixture.Draw(menu, {.touch = true}).parts.rows[0].top, Fixture::kRowsTop);
}

TEST(MenuDrawer, UnderlinesOnlyADetailThatAFingerCanActOn) {
  // More headings than there are areas for: the ones left over are plain.
  ListSource source("Menu", 9);
  for (std::size_t item = 0; item < 9; ++item) {
    source.headings[item] = {.text = "Group", .detail = "Sort", .acts = true};
  }
  Fixture tall(1000);
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = tall.Draw(menu, {.touch = true, .back = false});
  ASSERT_EQ(spots.parts.count, 9U);
  ASSERT_EQ(spots.parts.areaCount, PartSpots::kMostAreas);
  for (std::size_t item = 0; item < 9; ++item) {
    const std::int32_t top = spots.parts.rows.at(item).top - 46;
    const auto detail = tall.TextBetween(top, top + 46);
    const std::int32_t under = detail[0].y + detail[0].height + 2;
    const bool acts = spots.At(399, top).kind == MenuTap::Kind::kDetail;
    EXPECT_EQ(acts, item < PartSpots::kMostAreas) << item;
    EXPECT_EQ(tall.InkAlong(detail[0].x, under, 1), acts) << item;
  }
}

TEST(MenuDrawer, ReachesAsFarLeftAsADetailLongerThanHalfThePage) {
  Fixture fixture;
  ListSource source("Menu", 1);
  source.headings = {{0, {.text = "Group", .detail = std::string(30, 'a'), .acts = true}}};
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu, {.touch = true});
  const std::int32_t left = Fixture::kRight - 298;
  EXPECT_EQ(spots.At(left, Fixture::kRowsTop).kind, MenuTap::Kind::kDetail);
  EXPECT_EQ(spots.At(left - 1, Fixture::kRowsTop).kind, MenuTap::Kind::kNothing);
}

TEST(MenuDrawer, DrawsASliderUnderItsLabelWithItsKnobOnTheValue) {
  Fixture fixture;
  const std::array<MenuDrawer::Row, 3> rows = {
      MenuDrawer::Row{.label = "Light", .value = "50", .control = Control{.value = 50, .most = 100, .step = 5}},
      MenuDrawer::Row{.label = "Warmth", .value = "10", .control = Control{.value = 10, .most = 10, .step = 1}},
      MenuDrawer::Row{.label = "Reset"}};
  const PartSpots spots =
      fixture.drawer.DrawRows("Controls", rows, 1, fixture.panel, Fixture::kMargin, {.touch = true});
  EXPECT_TRUE(spots.Has(PartSpots::Part::kBack));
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

  const PartSpots keys = fixture.drawer.DrawRows("Controls", rows, 1, fixture.panel, Fixture::kMargin, {.hints = true});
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
  const PartSpots spots = tight.drawer.DrawRows("Controls", rows, 0, tight.panel, Fixture::kMargin, {});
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
