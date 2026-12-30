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

// A single list of options with the given texts and title. The option at
// `current` is the current one.
class ListSource final : public bn::ui::MenuSource {
 public:
  ListSource(std::string title, std::vector<MenuText> texts) : title_(std::move(title)), texts_(std::move(texts)) {}
  // Labels the `count` items "item0", "item1", and so on.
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
            .figure = index == figure,
            .tall = index == tall};
  }
  MenuText MenuTextAt(std::uint16_t /*list*/, std::size_t index) const override { return texts_[index]; }
  std::string MenuDetail(std::uint16_t /*list*/) const override { return detail; }
  bool MenuDetailActs(std::uint16_t /*list*/) const override { return detailActs; }
  MenuHeading MenuHeadingAt(std::uint16_t /*list*/, std::size_t index) const override { return headings.at(index); }
  bool MenuRepeatsHeadings(std::uint16_t /*list*/) const override { return repeatsHeadings; }
  bool MenuInvertsHeadings(std::uint16_t /*list*/) const override { return invertsHeadings; }
  bool MenuWrapsTitle(std::uint16_t /*list*/) const override { return wrapsTitle; }
  std::string_view MenuVerb(std::uint16_t /*list*/) const override { return "Pick"; }
  std::string_view MenuLeave(std::uint16_t list) const override {
    return leave.empty() ? MenuSource::MenuLeave(list) : leave;
  }
  MenuAfter MenuChoose(std::uint16_t /*list*/, std::size_t /*index*/) override { return MenuAfter::kStay; }

  std::string_view leave;  // The hint for Back. If empty, the source returns the default.
  std::size_t current = 0;
  std::optional<std::size_t> progress;  // The item with room for three lines and a bar.
  std::optional<std::size_t> figure;    // The item that shows a figure.
  std::optional<std::size_t> tall;      // The item whose row is as high as two.
  std::string detail;
  bool detailActs = false;
  std::map<std::size_t, MenuHeading> headings;  // The key is the item under the heading.
  bool repeatsHeadings = false;
  bool invertsHeadings = false;
  bool wrapsTitle = false;

 private:
  std::string title_;
  std::vector<MenuText> texts_;
};

// Returns `words` words of nine characters each. A word is 88 pixels wide, and
// each further word on its line adds 95. Three words therefore fill a line of
// 368 pixels, the room between the edges of a row.
std::string SampleOf(std::size_t words) {
  std::string sample;
  for (std::size_t word = 0; word < words; ++word) {
    sample += word == 0 ? "" : " ";
    sample += "abcdefghi";
  }
  return sample;
}

// A page of 400 by 600 pixels with a margin of 10. The fonts image has one face
// of size 20 in regular, bold, and italic, with lines 24 pixels high, for all
// texts of a screen. Each printable character is a block of ink 8 pixels wide
// that advances the pen by 10. The block is 12 pixels high in regular, 14 in
// bold, and 13 in italic. An ellipsis is 6 pixels wide, and a space advances
// the pen by 5.
//
// The text of a row begins 16 pixels from each side of the page, two thirds of
// a line. The title's line begins at 12. The line under the title is at 45, and
// the first row begins at 47.
//
// A row with one line is 57 pixels high on a page for a finger: 16 above the
// text, 24 for the text, 16 below it, and 1 for the line between rows. On a
// page with a row of buttons below it, a row has 9 pixels above and below the
// text, and is 43 high. On both pages, a row that shows a figure is 43 high,
// and a row with two lines is 67 high.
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
  static constexpr std::int32_t kFoot = 33;       // The foot of a list with several pages.
  static constexpr std::int32_t kTouchFoot = 57;  // The same foot on a page for a finger.
  static constexpr std::int32_t kHints = 34;      // The hints above the buttons.
  static constexpr std::uint8_t kEllipsisWidth = 6;
  static constexpr std::uint8_t kBoldHeight = 14;
  static constexpr std::uint8_t kItalicHeight = 13;

  // A page `height` pixels high. In a line, the baseline of bold is `boldLower`
  // pixels below the baseline of regular, and the baseline of italic is
  // `italicLower` pixels below it.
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

  // Returns the glyphs whose tops are at `top` or below it, and above `bottom`.
  std::vector<Placed> TextBetween(std::int32_t top, std::int32_t bottom) const {
    std::vector<Placed> found;
    for (const Placed& glyph : panel.Glyphs()) {
      if (glyph.kind == Placed::Kind::kGlyph && glyph.y >= top && glyph.y < bottom) {
        found.push_back(glyph);
      }
    }
    return found;
  }
  // Returns the glyphs of row `row`.
  std::vector<Placed> TextOf(const PartSpots& spots, std::size_t row) const {
    return TextBetween(spots.rows.at(row).top, spots.rows.at(row).bottom);
  }
  // Returns the inverted rectangles.
  std::vector<Placed> Inverted() const {
    std::vector<Placed> found;
    std::ranges::copy_if(panel.Glyphs(), std::back_inserter(found),
                         [](const Placed& piece) { return piece.kind == Placed::Kind::kInvert; });
    return found;
  }
  // Returns whether every pixel of a horizontal line has ink of `level`. The
  // line begins at `x`, `y`, and is `across` pixels long.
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
    // The drawer places the four glyphs of the battery level before the title.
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
  // The page number is 88 pixels wide, the gap is 24 (the height of a line),
  // and the percentage is 38, which is 150 in all. The two margins leave 150
  // pixels, and then 148.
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
  // The drawer places the three glyphs of the battery level before the title.
  title.erase(title.begin(), title.begin() + 3);
  fixture.drawer.DrawBand("asleep", fixture.panel, Fixture::kMargin);
  EXPECT_EQ(fixture.TextBetween(0, 100), title);
  // At the foot of the page, only the six letters of the band remain.
  EXPECT_EQ(fixture.TextBetween(400, 600).size(), 6U);
}

TEST(MenuDrawer, CutsThePageUnderABandHalfALineAboveItsText) {
  Fixture fixture;
  fixture.panel.Clear();
  fixture.panel.PlaceInk({.left = 0, .top = 400, .width = 4, .height = 200});
  fixture.drawer.DrawBand("asleep", fixture.panel, Fixture::kMargin);
  // The line of the band begins at 566, which is a line and the margin above
  // the bottom of the page.
  EXPECT_EQ(fixture.TextBetween(566, 590).size(), 6U);
  EXPECT_TRUE(fixture.InkAlong(0, 553, 4));
  EXPECT_FALSE(fixture.InkAlong(0, 554, 1));
}

TEST(MenuDrawer, KeepsTheMiddleRowsAndTouchTargetsAtTheirUsualWidth) {
  Fixture fixture(Fixture::kHeight, 64);
  ListSource source("Menu", 30);
  source.detail = "12 books";
  Menu menu(source);
  menu.Open(0);
  const auto spots = fixture.Draw(menu);
  const auto bar = fixture.TextBetween(0, Fixture::kRowsTop);
  const auto inset = fixture.panel.SafeHorizontalInset(12, 24);
  EXPECT_GT(inset, Fixture::kLeft);
  EXPECT_EQ(LeftmostOf(bar), inset);
  EXPECT_EQ(RightmostOf(bar), Fixture::kWidth - inset);
  ASSERT_GT(spots.parts.count, 1U);
  EXPECT_EQ(LeftmostOf(fixture.TextOf(spots.parts, 1)), Fixture::kLeft);
  EXPECT_EQ(spots.At(0, 20).kind, MenuTap::Kind::kBack);
  EXPECT_TRUE(fixture.InkAlong(0, 45, Fixture::kWidth));

  // The caption fits on one line between the margins, but not between the
  // rounded corners.
  const std::string caption = std::string(18, 'a') + " " + std::string(18, 'b');
  EXPECT_EQ(fixture.drawer.DrawCaption(caption, fixture.panel, 8), Fixture::kHeight - 8 - 48);
  fixture.drawer.DrawBand(caption, fixture.panel, 8);
  const auto band = fixture.TextBetween(500, 600);
  EXPECT_GE(LeftmostOf(band), 34);
  EXPECT_LE(RightmostOf(band), Fixture::kWidth - 34);
}

// A list of prose. Each item is one of the lines into which the drawer breaks
// the paragraphs.
class ProseSource final : public bn::ui::MenuSource {
 public:
  explicit ProseSource(std::vector<std::string> paragraphs) : paragraphs_(std::move(paragraphs)) {}

  // Breaks the text for the fixture's page with `frame`.
  void Break(Fixture& fixture, const Frame& frame = {}) {
    fixture.drawer.BreakProse(
        paragraphs_.size(), [this](std::size_t index) { return std::string_view(paragraphs_[index]); }, fixture.panel,
        Fixture::kMargin, frame, lines);
  }
  // Returns the number of words on line `index`.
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

// Returns the top of line `line` of a page of prose. The first line begins 9
// pixels below the title bar.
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
  // The page has no rows, so it has no lines between rows and no mark.
  EXPECT_EQ(spots.parts.count, 0U);
  EXPECT_TRUE(fixture.Inverted().empty());
  for (const Placed& piece : fixture.panel.Glyphs()) {
    EXPECT_FALSE(piece.kind == Placed::Kind::kInk && piece.y >= Fixture::kRowsTop) << piece.y;
  }
  EXPECT_EQ(spots.At(Fixture::kWidth / 2, ProseTop(1)).kind, MenuTap::Kind::kNothing);
}

TEST(MenuDrawer, DividesProseIntoPagesOfTheLinesThatFitAboveTheFoot) {
  Fixture fixture;
  // Each paragraph is one line. A page without a foot has 600 - 47 = 553 pixels
  // for the lines and the 18 pixels of space around them, which is room for 22
  // lines. A foot of 57 pixels leaves room for 19 lines.
  ProseSource source(std::vector<std::string>(23, "abcdefghi"));
  source.Break(fixture);
  ASSERT_EQ(source.lines.Count(), 23U);
  Menu menu(source);
  menu.Open(0);
  MenuDrawer::Spots spots = fixture.Draw(menu);
  EXPECT_EQ(spots.first, 0U);
  EXPECT_EQ(spots.after, 19U);
  EXPECT_EQ(fixture.TextBetween(ProseTop(0), ProseTop(19)).size(), 171U);
  EXPECT_TRUE(fixture.TextBetween(ProseTop(19), Fixture::kHeight - Fixture::kTouchFoot).empty());
  EXPECT_FALSE(fixture.TextBetween(Fixture::kHeight - Fixture::kTouchFoot, Fixture::kHeight).empty());
  menu.UseRoom(spots.room);
  EXPECT_EQ(menu.Act(bn::ui::Action::kNext), Menu::Result::kMoved);
  spots = fixture.Draw(menu);
  EXPECT_EQ(spots.first, 19U);
  EXPECT_EQ(fixture.TextBetween(ProseTop(0), ProseTop(19)).size(), 36U);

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
  const Frame frame;
  // Above the foot, the lines end 57 pixels above the bottom of the page. The
  // corners are 3 pixels wide there, less than the 16 pixels beside a row's
  // text.
  ProseSource paged({SampleOf(90)});
  paged.Break(fixture, frame);
  ASSERT_EQ(paged.lines.Count(), 30U);
  Menu menu(paged);
  menu.Open(0);
  fixture.Draw(menu, frame);
  auto text = fixture.TextBetween(ProseTop(0), ProseTop(19));
  EXPECT_EQ(LeftmostOf(text), Fixture::kLeft);
  EXPECT_EQ(RightmostOf(text), Fixture::kLeft + 278);

  // This text fits on one page only without a foot. Its lines reach the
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

  // This text would fit on a page without a foot only in lines of the full
  // width. In the narrower lines it does not fit, so the page has a foot, and
  // the text keeps the narrower lines.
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
  EXPECT_EQ(fixture.TextBetween(0, 45).size(), 5U + 4U) << "Back, its arrow, and the title";
  EXPECT_TRUE(fixture.InkAlong(0, 45, Fixture::kWidth));
  EXPECT_EQ(spots.room.whole, Fixture::kHeight - Fixture::kRowsTop);
  ASSERT_EQ(spots.parts.count, 3U);
  for (std::int32_t row = 0; row < 3; ++row) {
    const PartSpots::Row& at = spots.parts.rows.at(static_cast<std::size_t>(row));
    EXPECT_EQ(at.top, Fixture::kRowsTop + (row * Fixture::kRow));
    EXPECT_EQ(at.bottom, at.top + Fixture::kRow);
    // A light line separates the row from the next.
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
  // The letters of the first row's two lines begin at 61 and 85, and its value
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
  // The row that shows a figure is not higher for a finger (MenuItem::figure).
  EXPECT_EQ(heights({}), (std::vector<std::int32_t>{Fixture::kRow, Fixture::kLowRow, Fixture::kTallRow}));
  EXPECT_EQ(fixture.TextBetween(Fixture::kRowsTop + 21, Fixture::kRowsTop + 22).size(), 5U)
      << "the label, 16 pixels down the row and 5 down its line";
  EXPECT_EQ(heights({.hints = true}),
            (std::vector<std::int32_t>{Fixture::kLowRow, Fixture::kLowRow, Fixture::kTallRow}));
}

TEST(MenuDrawer, CoversThePlacesOfTwoRowsWithATallOneOnlyForAFinger) {
  Fixture fixture;
  ListSource source("Menu", 3);
  Menu menu(source);
  menu.Open(0);
  const auto rows = [&fixture, &menu](const Frame& frame) { return fixture.Draw(menu, frame).parts.rows; };
  const auto before = rows({});
  source.tall = 0;
  const auto after = rows({});
  EXPECT_EQ(after[0].top, before[0].top);
  EXPECT_EQ(after[0].bottom, before[1].bottom);
  EXPECT_EQ(after[1].bottom - after[1].top, before[1].bottom - before[1].top);
  // A device with buttons below the page does not need the height.
  const auto low = rows({.hints = true})[0];
  EXPECT_EQ(low.bottom - low.top, Fixture::kLowRow);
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
  // The arrow is 8 pixels wide. The value ends a quarter of a line before it.
  std::vector<Placed> row = fixture.TextOf(spots.parts, 1);
  ASSERT_EQ(row.size(), 10U);
  EXPECT_EQ(RightmostOf(row), Fixture::kRight);
  std::erase_if(row, [](const Placed& glyph) { return glyph.x + glyph.width == Fixture::kRight; });
  EXPECT_EQ(RightmostOf(row), Fixture::kRight - 8 - 6);
}

TEST(MenuDrawer, DrawsAnOnSwitchInBlackAndAnOffSwitchAsAnOutlineAtTheRightOfARow) {
  // A switch is 36 pixels wide and 18 tall in this look, and starts 3 pixels below
  // the top of the line of text. Its knob is a square of 14 pixels, 2 pixels inside
  // the edges of the track.
  constexpr std::int32_t kSwitchLeft = Fixture::kRight - 36;
  constexpr std::int32_t kSwitchTop = 16 + 3;
  Fixture fixture;
  ListSource source("Menu", {{.label = "Light", .switchOn = true},
                             {.label = "Light", .switchOn = false},
                             {.label = std::string(40, 'l'), .value = "Now", .switchOn = true}});
  source.current = 9;
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  ASSERT_EQ(spots.parts.count, 3U);
  EXPECT_EQ(spots.parts.rows[0].bottom, Fixture::kRowsTop + Fixture::kRow)
      << "a switch does not change the height of its row";

  // The first switch is on: a black track with an inverted knob at the right.
  const std::int32_t on = spots.parts.rows[0].top + kSwitchTop;
  for (std::int32_t y = on; y < on + 18; ++y) {
    EXPECT_TRUE(fixture.InkAlong(kSwitchLeft, y, 36)) << y;
  }
  EXPECT_FALSE(fixture.InkAlong(kSwitchLeft, on - 1, 1));
  EXPECT_FALSE(fixture.InkAlong(kSwitchLeft, on + 18, 1));
  const std::vector<Placed> inverted = fixture.Inverted();
  ASSERT_EQ(inverted.size(), 2U) << "one inverted knob for each switch that is on";
  EXPECT_EQ(inverted[0].x, Fixture::kRight - 2 - 14);
  EXPECT_EQ(inverted[0].y, on + 2);
  EXPECT_EQ(inverted[0].width, 14);
  EXPECT_EQ(inverted[0].height, 14);

  // The second switch is off: a one-pixel outline with a black knob at the left.
  const std::int32_t off = spots.parts.rows[1].top + kSwitchTop;
  EXPECT_TRUE(fixture.InkAlong(kSwitchLeft, off, 36));
  EXPECT_TRUE(fixture.InkAlong(kSwitchLeft, off + 17, 36));
  for (std::int32_t y = off + 2; y < off + 16; ++y) {
    EXPECT_TRUE(fixture.InkAlong(kSwitchLeft, y, 1)) << y;
    EXPECT_FALSE(fixture.InkAlong(kSwitchLeft + 1, y, 1)) << y;
    EXPECT_TRUE(fixture.InkAlong(kSwitchLeft + 2, y, 14)) << y;
    for (std::int32_t x = kSwitchLeft + 16; x < Fixture::kRight - 1; ++x) {
      EXPECT_FALSE(fixture.InkAlong(x, y, 1)) << x << ' ' << y;
    }
    EXPECT_TRUE(fixture.InkAlong(Fixture::kRight - 1, y, 1)) << y;
  }

  // The value ends half a line to the left of the switch. The drawer shortens the
  // long label so that it ends half a line to the left of the value.
  std::vector<Placed> row = fixture.TextOf(spots.parts, 2);
  EXPECT_EQ(RightmostOf(row), kSwitchLeft - 12);
  const std::int32_t value = kSwitchLeft - 12 - 28;
  std::erase_if(row, [](const Placed& glyph) { return glyph.x >= value; });
  EXPECT_LE(RightmostOf(row), value - 12);
  EXPECT_EQ(std::ranges::count(row, std::uint16_t{Fixture::kEllipsisWidth}, &Placed::width), 1);

  // These rows open nothing, so a tap on a switch selects its row.
  const MenuTap tap = spots.At(Fixture::kRight - 5, off + 9);
  EXPECT_EQ(tap.kind, MenuTap::Kind::kItem);
  EXPECT_EQ(tap.index, 1U);
}

TEST(MenuDrawer, GivesASwitchItsOwnTouchAreaInARowThatAlsoOpensSomething) {
  // The touch area begins a line of text to the left of the switch, which is 36
  // pixels wide.
  constexpr std::int32_t kTouchLeft = Fixture::kRight - 36 - 24;
  Fixture fixture;
  ListSource source("Menu", {{.label = "Text", .value = "Serif", .opens = true},
                             {.label = "Light", .value = "14", .opens = true, .switchOn = true}});
  source.current = 9;
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  const PartSpots::Row& row = spots.parts.rows[1];
  for (const std::int32_t y : {std::int32_t{row.top}, row.bottom - 1}) {
    for (const std::int32_t x : {kTouchLeft, Fixture::kWidth - 1}) {
      EXPECT_EQ(spots.At(x, y).kind, MenuTap::Kind::kSwitch) << x << ' ' << y;
      EXPECT_EQ(spots.At(x, y).index, 1U);
    }
    EXPECT_EQ(spots.At(kTouchLeft - 1, y).kind, MenuTap::Kind::kItem) << y;
    EXPECT_EQ(spots.At(kTouchLeft - 1, y).index, 1U);
  }
  EXPECT_EQ(spots.At(kTouchLeft, row.top - 1).kind, MenuTap::Kind::kItem);
  EXPECT_EQ(spots.At(kTouchLeft, row.top - 1).index, 0U);

  // A gray line, as high as the row, marks the left edge of the area. The arrow is 8
  // pixels wide, and ends half a line before the gray line.
  for (std::int32_t y = row.top; y < row.bottom - 1; ++y) {
    EXPECT_TRUE(fixture.InkAlong(kTouchLeft, y, 1, 1)) << y;
  }
  EXPECT_FALSE(fixture.InkAlong(kTouchLeft - 1, row.top, 1, 1));
  EXPECT_FALSE(fixture.InkAlong(kTouchLeft + 1, row.top, 1, 1));
  const std::vector<Placed> texts = fixture.TextOf(spots.parts, 1);
  EXPECT_EQ(RightmostOf(texts), kTouchLeft - 12);
  EXPECT_EQ(std::ranges::count(texts, kTouchLeft - 12 - 8, &Placed::x), 1);

  // A device with buttons has no touch areas, so the row has no line there, and the
  // arrow ends half a line before the switch.
  const MenuDrawer::Spots buttons = fixture.Draw(menu, {.hints = true});
  EXPECT_FALSE(buttons.parts.Has(PartSpots::Part::kSwitch));
  EXPECT_FALSE(fixture.InkAlong(kTouchLeft, buttons.parts.rows[1].top, 1, 1));
  EXPECT_EQ(RightmostOf(fixture.TextOf(buttons.parts, 1)), Fixture::kRight - 36 - 12);
}

TEST(MenuDrawer, CutsALongValueShortBeforeTheMarkAndLeavesTheLabelUpToHalfOfTheRow) {
  // A row has 354 pixels between its left edge and the arrow's gap.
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
  // A short label keeps its full length. The value gets the rest of the row,
  // after a gap of half a line.
  EXPECT_EQ(pieces(0, 0, Fixture::kLeft + 38).size(), 4U);
  const std::vector<Placed> beside = pieces(0, Fixture::kLeft + 38 + 12, kValueRight);
  EXPECT_EQ(beside.size() + 4 + 1, fixture.TextOf(spots.parts, 0).size());
  EXPECT_EQ(std::ranges::count(beside, std::uint16_t{Fixture::kEllipsisWidth}, &Placed::width), 1);
  EXPECT_GT(beside.size(), 25U);
  // If both texts are long, each gets half of the row and ends with an
  // ellipsis.
  for (const std::vector<Placed>& half : {pieces(1, 0, kMiddle), pieces(1, kMiddle, kValueRight)}) {
    EXPECT_GT(half.size(), 14U);
    EXPECT_EQ(std::ranges::count(half, std::uint16_t{Fixture::kEllipsisWidth}, &Placed::width), 1);
  }
  // A value that fits in half of the row keeps its full length.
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
  // The label and the value of the second row are both halfway down the row.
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
  // The row has two more lines, a gap of 4 pixels, and a bar 4 pixels high.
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
  // The bar ends half a line before the value, which is 28 pixels wide. The bar
  // is therefore 328 pixels long, and a quarter of it is black.
  for (const std::int32_t y : {kBar, kBar + 3}) {
    EXPECT_TRUE(fixture.InkAlong(Fixture::kLeft, y, 82));
    EXPECT_FALSE(fixture.InkAlong(Fixture::kLeft + 82, y, 1));
    EXPECT_TRUE(fixture.InkAlong(Fixture::kLeft + 82, y, 246, 1));
    EXPECT_FALSE(fixture.InkAlong(Fixture::kLeft + 328, y, 1, 1));
  }
  EXPECT_FALSE(fixture.InkAlong(Fixture::kLeft, kBar - 1, 1));
  EXPECT_FALSE(fixture.InkAlong(Fixture::kLeft, kBar + 4, 1));
  // The second item has a percentage, but not MenuItem::bar.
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
  // The text begins half a line lower than with a third line. There is no ink
  // where the bar would be.
  EXPECT_EQ(fixture.TextBetween(73, 74).size(), 4U);
  EXPECT_EQ(fixture.TextBetween(97, 98).size(), 6U);
  for (std::int32_t y = Fixture::kRowsTop + 9; y < spots.parts.rows[0].bottom - 9; ++y) {
    EXPECT_FALSE(fixture.InkAlong(Fixture::kLeft, y, 1) || fixture.InkAlong(Fixture::kLeft, y, 1, 1)) << y;
  }
}

TEST(MenuDrawer, DrawsAPictureOrItsEmptyFrameBeforeTheTextOfARow) {
  // The room for the picture is as high as three lines and the bar with its
  // gap. The text begins half a line to the right of the room.
  constexpr std::int32_t kTop = Fixture::kRowsTop + 9;
  constexpr RowPictureSize kRoom{.width = 53, .height = 80};
  constexpr std::int32_t kText = Fixture::kLeft + kRoom.width + 12;
  constexpr RowPictureSize kPicture{.width = 53, .height = 60};
  Fixture fixture;
  const std::vector<std::uint8_t> bitmaps(16 + bn::draw::PictureBytes(kPicture.width, kPicture.height), 0xFF);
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
    fixture.panel.UseBitmaps(bitmaps);
    const MenuDrawer::Spots spots = fixture.Draw(menu);
    EXPECT_EQ(spots.parts.rows[0].bottom, Fixture::kRowsTop + Fixture::kLowRow + (2 * 24) + 8) << "as without one";
    for (const std::int32_t line : {61, 85, 109}) {
      const std::vector<Placed> text = fixture.TextBetween(line, line + 1);
      ASSERT_FALSE(text.empty());
      EXPECT_EQ(std::ranges::min(text, {}, &Placed::x).x, kText);
    }
    EXPECT_EQ(fixture.TextOf(spots.parts, 1).front().x, Fixture::kLeft);
    // The bar begins at the text. A quarter of its 263 pixels is black.
    EXPECT_TRUE(fixture.InkAlong(kText, kTop + 76, 65));
    EXPECT_FALSE(fixture.InkAlong(kText - 1, kTop + 76, 1));

    const auto isBitmap = [](const Placed& piece) { return piece.kind == Placed::Kind::kBitmap; };
    ASSERT_EQ(std::ranges::count_if(fixture.panel.Glyphs(), isBitmap), ready ? 1 : 0);
    if (ready) {
      const Placed picture = *std::ranges::find_if(fixture.panel.Glyphs(), isBitmap);
      EXPECT_EQ(picture.x, Fixture::kLeft);
      EXPECT_EQ(picture.y, top);
      EXPECT_EQ(picture.width, kPicture.width);
      EXPECT_EQ(picture.height, kPicture.height);
    }
    // The frame is a light line just inside the edges of the picture, or of the
    // room if the picture is not ready.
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
  // Returns the number of pixels of light ink at the left edge of a row's
  // picture. A frame has a light line there.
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
  // The baseline of italic is 3 pixels below the baseline of regular.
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
  // The outline is 2 pixels thick, and covers the lines above and below the
  // row.
  const auto linesMeet = [&fixture](const PartSpots::Row& row) {
    return fixture.InkAlong(0, row.top - 1, Fixture::kWidth) && !fixture.InkAlong(2, row.top + 1, 1) &&
           fixture.InkAlong(0, row.bottom - 2, Fixture::kWidth) && !fixture.InkAlong(2, row.bottom - 3, 1);
  };
  MenuDrawer::Spots spots = fixture.Draw(menu);
  EXPECT_FALSE(outlined(spots.parts.rows[0]));
  EXPECT_TRUE(outlined(spots.parts.rows[1]));
  EXPECT_TRUE(linesMeet(spots.parts.rows[1]));
  EXPECT_FALSE(outlined(spots.parts.rows[2]));
  spots = fixture.Draw(menu, {.mark = false});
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
  // Eight items, each one level deeper than the previous item.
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
    // Each level adds 12 pixels, half a line.
    EXPECT_EQ(LeftmostOf(fixture.TextOf(spots.parts, row)),
              Fixture::kLeft + (12 * static_cast<std::int32_t>(std::min(row, MenuDrawer::kMostIndent))))
        << "row " << row;
  }
}

TEST(MenuDrawer, CutsALabelShortBeforeItsValueOrTheRowsEdge) {
  // Each label is wider than its row, and the last is longer than the drawer
  // reads.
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
  // A row of 368 pixels holds 36 characters and the ellipsis.
  const std::vector<Placed> whole = fixture.TextOf(spots.parts, 0);
  EXPECT_EQ(whole.size(), 37U);
  EXPECT_LE(RightmostOf(whole), Fixture::kRight);
  EXPECT_EQ(ellipsis(whole), 1);
  // The value is 28 pixels wide. The label ends half a line before it.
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
  EXPECT_EQ(first.list, 0U);
  EXPECT_EQ(first.depth, 1U);
  EXPECT_EQ(spots.At(399, Fixture::kRowsTop + Fixture::kRow - 1).index, 0U);
  EXPECT_EQ(spots.At(200, Fixture::kRowsTop + Fixture::kRow).index, 1U);
  EXPECT_EQ(spots.At(200, Fixture::kRowsTop + (4 * Fixture::kRow) - 1).index, 3U);
  // A tap below the last item, or right of the title, lands on nothing.
  EXPECT_EQ(spots.At(200, Fixture::kRowsTop + (4 * Fixture::kRow)).kind, MenuTap::Kind::kNothing);
  EXPECT_EQ(spots.At(390, 20).kind, MenuTap::Kind::kNothing);
}

TEST(MenuDrawer, PutsBackAtTheLeftOfTheTitleBarForAFingerAndCentersTheTitleWhereItFits) {
  Fixture fixture;
  ListSource source("Menu", 4);
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  // Back and its arrow are 5 glyphs, from 16 to 69, with a line under them; and
  // the title is in the middle of the page.
  constexpr std::int32_t kBackRight = Fixture::kLeft + 53;
  const std::vector<Placed> bar = fixture.TextBetween(0, 45);
  ASSERT_EQ(bar.size(), 9U);
  EXPECT_EQ(LeftmostOf(bar), Fixture::kLeft);
  EXPECT_EQ(RightmostOf({bar.begin(), bar.begin() + 5}), kBackRight);
  EXPECT_TRUE(fixture.InkAlong(Fixture::kLeft, 12 + 17 + 2, 53));
  EXPECT_FALSE(fixture.InkAlong(kBackRight, 12 + 17 + 2, 1));
  EXPECT_EQ(LeftmostOf({bar.begin() + 5, bar.end()}), (Fixture::kWidth - 38) / 2);
  // A tap on the left half of the bar is on Back; on the right half, on nothing.
  EXPECT_EQ(spots.At(0, 0).kind, MenuTap::Kind::kBack);
  EXPECT_EQ(spots.At(199, Fixture::kRowsTop - 1).kind, MenuTap::Kind::kBack);
  EXPECT_EQ(spots.At(200, 20).kind, MenuTap::Kind::kNothing);

  // A title too long for the middle begins a line's height after Back, and one too
  // long for the bar is cut short at its right edge. Neither moves a row.
  ListSource longer(std::string(60, 'T'), 4);
  Menu wide(longer);
  wide.Open(0);
  EXPECT_EQ(fixture.Draw(wide).parts.rows[0].top, Fixture::kRowsTop);
  const std::vector<Placed> full = fixture.TextBetween(0, 45);
  const std::vector<Placed> title(full.begin() + 5, full.end());
  EXPECT_EQ(LeftmostOf(title), kBackRight + 24);
  EXPECT_LE(RightmostOf(title), Fixture::kRight);
  EXPECT_GT(RightmostOf(title), Fixture::kRight - 10);
}

TEST(MenuDrawer, KeepsATitleBetweenBackAndADetail) {
  Fixture fixture;
  // The detail begins at 311, so the title has from 93 to 287, and between equal
  // gaps from 113 to 287, where 17 letters fit and 18 do not.
  for (const std::size_t letters : {std::size_t{17}, std::size_t{18}, std::size_t{30}}) {
    ListSource source(std::string(letters, 'T'), 1);
    source.detail = "12 books";
    Menu menu(source);
    menu.Open(0);
    static_cast<void>(fixture.Draw(menu));
    std::vector<Placed> title = fixture.TextBetween(0, 45);
    std::erase_if(title, [](const Placed& glyph) { return glyph.height != Fixture::kBoldHeight; });
    EXPECT_EQ(LeftmostOf(title), letters == 17 ? (Fixture::kWidth - 168) / 2 : 93) << letters;
    EXPECT_LE(RightmostOf(title), 287) << letters;
    EXPECT_EQ(title.size() == letters, letters < 30) << letters;
  }
}

TEST(MenuDrawer, GivesATitleTheLinesItNeedsWhereTheListAsksForThem) {
  Fixture fixture;
  // A line holds three words, so seven words need three lines.
  ListSource source(SampleOf(7), 2);
  source.wrapsTitle = true;
  source.detail = "detail";
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu, {.mark = false});
  ASSERT_EQ(spots.parts.count, 2U);
  EXPECT_EQ(spots.parts.rows[0].top, Fixture::kRowsTop + 2 * 24);
  EXPECT_EQ(spots.parts.rows[1].bottom, spots.parts.rows[0].top + 2 * Fixture::kRow);
  // The title bar has only the title, in bold.
  const std::vector<Placed> title = fixture.TextBetween(0, spots.parts.rows[0].top);
  EXPECT_EQ(title.size(), 7U * 9U);
  EXPECT_TRUE(std::ranges::all_of(title, [](const Placed& glyph) { return glyph.height == Fixture::kBoldHeight; }));
  EXPECT_FALSE(spots.parts.Has(PartSpots::Part::kBack));
  EXPECT_TRUE(fixture.InkAlong(0, spots.parts.rows[0].top - 2, Fixture::kWidth));
  EXPECT_EQ(spots.At(300, 20).kind, MenuTap::Kind::kNothing);
  EXPECT_EQ(spots.At(300, spots.parts.rows[0].top + 4).kind, MenuTap::Kind::kItem);
  EXPECT_TRUE(spots.Gestures().leftEdge);

  // A title that fits on one line has the usual title bar.
  ListSource shorter("Books", 2);
  shorter.wrapsTitle = true;
  Menu small(shorter);
  small.Open(0);
  EXPECT_EQ(fixture.Draw(small).parts.rows[0].top, Fixture::kRowsTop);
}

TEST(MenuDrawer, LeavesTheRowsTheLowerHalfOfThePageBelowATitleOfManyLines) {
  for (const std::uint16_t height : {std::uint16_t{600}, std::uint16_t{300}}) {
    Fixture fixture(height);
    ListSource source(SampleOf(200), 2);
    source.wrapsTitle = true;
    Menu menu(source);
    menu.Open(0);
    const MenuDrawer::Spots spots = fixture.Draw(menu, {.hints = true});
    ASSERT_EQ(spots.parts.count, 2U) << height;
    EXPECT_LE(spots.parts.rows[1].bottom, height - Fixture::kHints);
    // The title has all lines that end above the middle of the page. The rows
    // begin 11 pixels below its last line, as below a title of one line.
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
  // The title bar needs 47 of the 600 pixels, the hints 34, and the foot 33.
  // Eleven rows of 43 pixels fit in the rest.
  const MenuDrawer::Spots spots = fixture.Draw(menu, {.hints = true});
  EXPECT_EQ(spots.parts.count, 11U);
  EXPECT_EQ(spots.after, 11U);
  EXPECT_EQ(spots.before, 22U);
  const std::int32_t hintsTop = Fixture::kHeight - Fixture::kHints;
  const std::int32_t footTop = hintsTop - Fixture::kFoot;
  EXPECT_LE(spots.parts.rows[10].bottom, footTop);
  EXPECT_TRUE(fixture.InkAlong(0, footTop, Fixture::kWidth));
  EXPECT_EQ(fixture.TextBetween(footTop, hintsTop).size(), std::string_view("Page1of3").size());
  // Each hint is above its button, in a quarter of the page: Back, MenuVerb(),
  // and the two that turn pages.
  EXPECT_TRUE(fixture.InkAlong(0, hintsTop, Fixture::kWidth));
  std::array<std::size_t, 4> letters{};
  for (const Placed& glyph : fixture.TextBetween(hintsTop, Fixture::kHeight)) {
    ++letters.at(static_cast<std::size_t>(glyph.x / 100));
  }
  EXPECT_EQ(letters, (std::array<std::size_t, 4>{4, 4, 5, 5}));
  // The foot has no areas to tap.
  EXPECT_EQ(spots.At(300, footTop + 10).kind, MenuTap::Kind::kNothing);

  // A list with one page has no foot, and no hints for the last two buttons.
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
  // Eight rows for a finger fit above the foot.
  MenuDrawer::Spots spots = fixture.Draw(menu);
  const std::int32_t footTop = Fixture::kHeight - Fixture::kTouchFoot;
  EXPECT_EQ(spots.parts.count, 8U);
  EXPECT_NE(spots.At(300, footTop - 1).kind, MenuTap::Kind::kLater);
  // "1 of 4", and "Next" with its arrow.
  EXPECT_EQ(fixture.TextBetween(footTop, Fixture::kHeight).size(), 4U + 5U);
  EXPECT_EQ(RightmostOf(fixture.TextBetween(footTop, Fixture::kHeight)), Fixture::kRight);
  EXPECT_EQ(spots.At(100, footTop).kind, MenuTap::Kind::kNothing);
  const MenuTap later = spots.At(300, footTop);
  EXPECT_EQ(later.kind, MenuTap::Kind::kLater);
  EXPECT_EQ(later.index, 8U);

  EXPECT_EQ(menu.Tap(later), Menu::Result::kMoved);
  spots = fixture.Draw(menu);
  EXPECT_EQ(spots.first, 8U);
  EXPECT_EQ(fixture.TextBetween(footTop, Fixture::kHeight).size(), 9U + 4U + 5U);
  EXPECT_EQ(spots.At(100, footTop).kind, MenuTap::Kind::kEarlier);
  EXPECT_EQ(spots.At(100, footTop).index, 0U);
  EXPECT_EQ(spots.At(200, Fixture::kRowsTop).index, 8U);

  EXPECT_EQ(menu.Tap(spots.At(300, footTop)), Menu::Result::kMoved);
  spots = fixture.Draw(menu);
  EXPECT_EQ(spots.first, 16U);
  EXPECT_EQ(menu.Tap(spots.At(300, footTop)), Menu::Result::kMoved);
  spots = fixture.Draw(menu);
  EXPECT_EQ(spots.first, 24U);
  EXPECT_EQ(spots.parts.count, 6U);
  EXPECT_EQ(spots.At(300, footTop).kind, MenuTap::Kind::kNothing);
  EXPECT_EQ(spots.At(100, footTop).kind, MenuTap::Kind::kEarlier);
  EXPECT_EQ(spots.At(100, footTop).index, 16U);
}

TEST(MenuDrawer, WrapsNoteLinesOnlyWhereTheyReachTheCorners) {
  // Each line of two words is 363 pixels wide, and the full room is 368.
  Fixture fixture(584, 64);
  std::string words;
  for (int i = 0; i < 42; ++i) {
    words += "abcdefghijklmnopqr ";
  }
  fixture.drawer.DrawNote("Note", words, fixture.panel, Fixture::kMargin);
  // The text begins at 71. Its 21st line ends 9 pixels above the bottom.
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
  // The text begins at 71. Its 21st line is the last that ends at least 9
  // pixels above the bottom.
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
  // The rows end at 275, and the sample begins one line lower, at 299. Its
  // twelfth line is the last that ends at least 9 pixels above the bottom.
  const PartSpots spots =
      fixture.drawer.DrawRows("Text", rows, 0, fixture.panel, Fixture::kMargin, {}, {}, {.text = words});
  EXPECT_EQ(spots.rows[3].bottom, 275);
  EXPECT_TRUE(fixture.TextBetween(275, 299).empty());
  for (std::int32_t line = 0; line < 12; ++line) {
    const std::int32_t top = 299 + (line * 24);
    EXPECT_EQ(fixture.TextBetween(top, top + 24).size(), 3U * 9U) << line;
  }
  EXPECT_TRUE(fixture.TextBetween(587, 600).empty());
  EXPECT_EQ(spots.At(200, 300).part, PartSpots::Part::kNothing);
  // The hints leave less room for the sample.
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

// The tabs of a page 400 pixels wide. They end at 133, 266, and 400. The line
// under their names is at 48.
constexpr std::array<std::string_view, 3> kTabs = {"One", "Two", "Three"};
constexpr std::int32_t kTabsBottom = 50;

TEST(MenuDrawer, SaysWhichPageItIsBetweenPreviousAndNextOnlyWhereThatFits) {
  Fixture fixture;
  bn::ui::ScreenText text(fixture.setting, fixture.measure);
  bn::ui::PageParts parts(fixture.panel, text, Fixture::kMargin);
  // Previous ends at 109, and Next begins at 331. With a gap of one line beside
  // each, the page number has 134 pixels around the middle of the page.
  for (const auto& [pages, fits] : {std::pair{std::size_t{10001}, true}, {std::size_t{100001}, false}}) {
    fixture.panel.Clear();
    PartSpots spots;
    const std::int32_t top =
        parts.PlaceFoot({.number = pages - 2, .pages = pages, .touch = true}, Fixture::kHeight, spots);
    // "10000 of 10001" is 128 pixels wide, and "100000 of 100001" is 148.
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
    // "1 of " and 17 digits are 208 pixels wide, and with 18 digits 218.
    EXPECT_EQ(fixture.TextBetween(top, Fixture::kHeight).size(), 5U + (digits > 0 ? 3U + digits : 0U)) << pages;
    EXPECT_FALSE(spots.Has(PartSpots::Part::kEarlier));
  }
}

TEST(MenuDrawer, SaysAboveTheButtonsThatTurnThePagesWhatHoldingOneDoesInALongList) {
  Fixture fixture;
  // Returns the characters in the foot of a list of `count` items.
  const auto foot = [&fixture](std::size_t count, const Frame& frame) {
    ListSource source("Books", count);
    Menu menu(source);
    menu.Open(0);
    static_cast<void>(fixture.Draw(menu, frame));
    const std::int32_t bottom = Fixture::kHeight - (frame.hints ? Fixture::kHints : 0);
    return fixture.TextBetween(bottom - (frame.ForFinger() ? Fixture::kTouchFoot : Fixture::kFoot), bottom);
  };
  constexpr std::size_t kHold = std::string_view("Holdtoskip10pages").size();
  // Each page has 11 rows. A list of 11 pages is the shortest one in which a hold
  // skips pages.
  const auto longer = foot(121, {.hints = true});
  EXPECT_EQ(longer.size(), std::string_view("Page1of11").size() + kHold);
  EXPECT_EQ(RightmostOf(longer), Fixture::kRight);
  EXPECT_EQ(foot(110, {.hints = true}).size(), std::string_view("Page1of10").size());
  // A device without a row of buttons has no button below the foot to describe.
  // Its foot has "1 of 25", and "Next" with its arrow.
  EXPECT_EQ(foot(200, {}).size(), std::string_view("1of25Next>").size());
  // While the mark is on the tabs, the buttons change the tab.
  EXPECT_EQ(foot(200, {.hints = true, .tabs = {.names = kTabs}}).size(), std::string_view("Page1of19").size() + kHold);
  EXPECT_EQ(foot(200, {.hints = true, .tabs = {.names = kTabs, .marked = true}}).size(),
            std::string_view("Page1of19").size());
}

TEST(MenuDrawer, LeavesOutWhatHoldingAButtonDoesWhereThePagesNumberTakesItsRoom) {
  Fixture fixture;
  bn::ui::ScreenText text(fixture.setting, fixture.measure);
  bn::ui::PageParts parts(fixture.panel, text, Fixture::kMargin);
  // The foot is 368 pixels wide. "Hold to skip 10 pages" needs 188, and the gap
  // beside it 24. "Page 1 of " needs 155 with 7 digits, which fits, and 165 with
  // 8 digits, which does not.
  for (const auto& [pages, fits] : {std::pair{std::size_t{1'000'000}, true}, {std::size_t{10'000'000}, false}}) {
    fixture.panel.Clear();
    PartSpots spots;
    const std::int32_t top =
        parts.PlaceFoot({.number = 0, .pages = pages, .hold = "Hold to skip 10 pages"}, Fixture::kHeight, spots);
    const std::size_t digits = std::to_string(pages).size();
    EXPECT_EQ(fixture.TextBetween(top, Fixture::kHeight).size(), 7U + digits + (fits ? 17U : 0U)) << pages;
  }
}

TEST(MenuDrawer, NamesAPagesScreensInTabsAcrossItsTopWithTheOneShownInverted) {
  Fixture fixture;
  ListSource source("Menu", 2);
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu, {.tabs = {.names = kTabs, .shown = 1}});
  // Each name is in the middle of its tab, and the name of the tab shown is
  // bold.
  const auto names = fixture.TextBetween(0, 48);
  ASSERT_EQ(names.size(), 3U + 3U + 5U);
  EXPECT_EQ(names[0].x, (133 - 28) / 2);
  EXPECT_EQ(names[3].x, 133 + ((133 - 28) / 2));
  EXPECT_EQ(names[3].height, Fixture::kBoldHeight);
  EXPECT_NE(names[0].height, Fixture::kBoldHeight);
  EXPECT_NE(names[6].height, Fixture::kBoldHeight);
  EXPECT_TRUE(fixture.InkAlong(0, 48, Fixture::kWidth));
  // The drawer inverts only the whole tab, after it places the tab's name.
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
  // The tabs move the title bar and the rows down by their height.
  EXPECT_EQ(spots.parts.rows[0].top, kTabsBottom + Fixture::kRowsTop);
  EXPECT_EQ(spots.room.whole, Fixture::kHeight - kTabsBottom - Fixture::kRowsTop);
  // The tabs react to a tap down to the bottom of their line, and Back only
  // below it.
  for (const auto& [x, tab] : {std::pair{0, 0U}, {132, 0U}, {133, 1U}, {266, 2U}, {399, 2U}}) {
    EXPECT_EQ(spots.At(x, 0).kind, MenuTap::Kind::kTab) << x;
    EXPECT_EQ(spots.At(x, kTabsBottom - 1).index, tab) << x;
  }
  EXPECT_EQ(spots.At(0, kTabsBottom).kind, MenuTap::Kind::kBack);
}

TEST(MenuDrawer, LeavesOutTheTitleBarOfAPageWithTabsThatAsksForNone) {
  Fixture fixture;
  ListSource source("Menu", 2);
  Menu menu(source);
  menu.Open(0);
  const Frame frame{.tabs = {.names = kTabs}, .title = false};
  const MenuDrawer::Spots spots = fixture.Draw(menu, frame);
  EXPECT_EQ(spots.parts.rows[0].top, kTabsBottom);
  EXPECT_FALSE(spots.parts.Has(PartSpots::Part::kBack));
  EXPECT_EQ(fixture.drawer.ListRoom(fixture.panel, Fixture::kMargin, frame).whole, Fixture::kHeight - kTabsBottom);
  // A page of controls has the same tabs.
  const std::array<MenuDrawer::Row, 1> rows = {MenuDrawer::Row{.label = "Light"}};
  const PartSpots page = fixture.drawer.DrawRows("Controls", rows, 0, fixture.panel, Fixture::kMargin, frame);
  EXPECT_EQ(page.rows[0].top, kTabsBottom);
  EXPECT_EQ(page.At(399, 0).part, PartSpots::Part::kTab);
}

TEST(MenuDrawer, PutsTheTabsNamesOnOneBaselineAndCutsALongOneShortWithinItsTab) {
  // The baseline of bold is 3 pixels below the baseline of regular.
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
  // The name is at least a quarter of a line from each side of the tab.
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
  // "Back", "Pick", and "Tab" twice with an arrow.
  EXPECT_EQ(hints(2, false), 4U + 4U + 4U + 4U);
  // "Page" twice with an arrow, because the list has several pages.
  EXPECT_EQ(hints(30, false), 4U + 4U + 5U + 5U);
  // While the mark is on the tabs, the select button has no hint.
  EXPECT_EQ(hints(30, true), 4U + 4U + 4U);
  EXPECT_EQ(hints(2, true), 4U + 4U + 4U);

  // The source can name the screen to which Back leads.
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
  // Returns the strips of black ink in the tabs, and the number of strips below
  // the tabs that are the sides of an outline.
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
  // The outline is inside the black tab, with black on each side of it.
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
  const auto right = [&fixture, &menu](bool hints, bool back) {
    return fixture.Draw(menu, {.hints = hints, .back = back, .tabs = {.names = kTabs}, .title = false})
        .ForSwipe(bn::ui::Swipe::kRight)
        .kind;
  };
  EXPECT_EQ(right(false, true), MenuTap::Kind::kBack);
  EXPECT_EQ(right(false, false), MenuTap::Kind::kNothing);
  EXPECT_EQ(right(true, true), MenuTap::Kind::kNothing);
}

TEST(MenuDrawer, SaysWhatTheReaderCanDoAboutANoteUnderTabs) {
  Fixture fixture;
  const MenuDrawer::Note note{.title = "None", .text = "Copy some", .action = "Look again"};
  // The action is the hint above the select button, between the hints for the
  // tabs.
  const Frame frame{.hints = true, .tabs = {.names = kTabs}, .title = false};
  PartSpots spots = fixture.drawer.DrawNote(note, fixture.panel, Fixture::kMargin, frame);
  EXPECT_EQ(fixture.TextBetween(Fixture::kHeight - Fixture::kHints, Fixture::kHeight).size(), 9U + 4U + 4U);
  EXPECT_EQ(fixture.TextBetween(0, kTabsBottom).size(), 3U + 3U + 5U);
  EXPECT_EQ(fixture.TextBetween(kTabsBottom, Fixture::kHeight - Fixture::kHints).size(), 4U + 8U);
  EXPECT_EQ(spots.count, 0U);
  EXPECT_EQ(spots.At(399, 0).part, PartSpots::Part::kTab);
  // Without a row of buttons, the action is a row below the text.
  spots = fixture.drawer.DrawNote(note, fixture.panel, Fixture::kMargin, {.tabs = {.names = kTabs}});
  ASSERT_EQ(spots.count, 1U);
  EXPECT_EQ(fixture.TextBetween(spots.rows[0].top, spots.rows[0].bottom).size(), 9U);
  EXPECT_GT(spots.rows[0].top, kTabsBottom + Fixture::kRowsTop);
  EXPECT_EQ(spots.rows[0].bottom - spots.rows[0].top, Fixture::kRow) << "high enough for a finger";
  // A long note leaves room for the row.
  const std::string text = SampleOf(90);
  spots = fixture.drawer.DrawNote({.title = "None", .text = text, .action = "Look again"}, fixture.panel,
                                  Fixture::kMargin, {.tabs = {.names = kTabs}});
  ASSERT_EQ(spots.count, 1U);
  EXPECT_LE(spots.rows[0].bottom, Fixture::kHeight);
  EXPECT_EQ(fixture.TextBetween(spots.rows[0].top, spots.rows[0].bottom).size(), 9U);
  // A note without an action or tabs has nothing to tap.
  EXPECT_EQ(fixture.drawer.DrawNote({.title = "None", .text = text}, fixture.panel, Fixture::kMargin, {}).areaCount,
            0U);
}

TEST(MenuDrawer, HasADetailAtTheRightOfATitleBar) {
  Fixture fixture;
  ListSource source(std::string(60, 'a'), 1);
  source.detail = "12 books";
  Menu menu(source);
  menu.Open(0);
  MenuDrawer::Spots spots = fixture.Draw(menu, {.hints = true});
  // The drawer places the detail before the title, which ends a line's height
  // before it. The detail has no line under it, and does not react to a tap.
  auto bar = fixture.TextBetween(0, 45);
  EXPECT_EQ(bar[6].x + bar[6].width, Fixture::kRight);
  const std::int32_t left = bar[0].x;
  bar.erase(bar.begin(), bar.begin() + 7);
  EXPECT_LE(RightmostOf(bar), left - 24);
  EXPECT_GT(RightmostOf(bar), left - 24 - 10);
  EXPECT_EQ(spots.parts.areaCount, 0U);
  // For a finger, it is opposite Back.
  spots = fixture.Draw(menu);
  EXPECT_EQ(RightmostOf(fixture.TextBetween(0, 45)), Fixture::kRight);
  EXPECT_EQ(spots.parts.areaCount, 1U);
  EXPECT_EQ(spots.At(350, 10).kind, MenuTap::Kind::kNothing);
  EXPECT_FALSE(fixture.InkAlong(left, 12 + 17 + 2, 1));
}

TEST(MenuDrawer, ActsOnATitlesDetailOnlyOnTheWordAndALineBesideIt) {
  Fixture fixture;
  ListSource source("Menu", 1);
  source.detail = "12 books";
  source.detailActs = true;
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  constexpr std::int32_t kDetailLeft = Fixture::kRight - 73;
  EXPECT_TRUE(fixture.InkAlong(kDetailLeft, 12 + 17 + 2, 73));
  EXPECT_EQ(spots.At(399, 0).kind, MenuTap::Kind::kTitleDetail);
  EXPECT_EQ(spots.At(kDetailLeft - 24, Fixture::kRowsTop - 1).kind, MenuTap::Kind::kTitleDetail);
  EXPECT_EQ(spots.At(kDetailLeft - 25, 10).kind, MenuTap::Kind::kNothing);
  EXPECT_EQ(spots.At(199, 10).kind, MenuTap::Kind::kBack);
  // A row of buttons has no button for it.
  EXPECT_EQ(fixture.Draw(menu, {.hints = true}).parts.areaCount, 0U);
  EXPECT_FALSE(fixture.InkAlong(kDetailLeft, 12 + 17 + 2, 1));
}

TEST(MenuDrawer, PutsAHeadingOverTheRowThatBeginsAGroup) {
  Fixture fixture;
  ListSource source("Menu", 4);
  source.current = 9;
  source.headings = {{1, {.text = "Group", .detail = "Sort", .acts = true}}};
  Menu menu(source);
  menu.Open(0);
  // A heading is 46 pixels high: 12 above its text, 24 for the text, 9 below
  // it, and 1 for the line.
  constexpr std::int32_t kHeading = 46;
  constexpr std::int32_t kTop = Fixture::kRowsTop + Fixture::kRow;
  MenuDrawer::Spots spots = fixture.Draw(menu);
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
  // The detail has a line 2 pixels below its letters. It reacts to a tap in the
  // right half of the heading.
  const std::int32_t under = heading[0].y + heading[0].height + 2;
  EXPECT_TRUE(fixture.InkAlong(heading[0].x, under, Fixture::kRight - heading[0].x));
  EXPECT_FALSE(fixture.InkAlong(heading[0].x - 1, under, 1));
  EXPECT_EQ(spots.At(200, kTop).kind, MenuTap::Kind::kDetail);
  EXPECT_EQ(spots.At(399, kTop + kHeading - 1).index, 1U);
  EXPECT_EQ(spots.At(199, kTop).kind, MenuTap::Kind::kNothing);
  EXPECT_EQ(spots.At(200, kTop - 1).kind, MenuTap::Kind::kItem);
  EXPECT_EQ(spots.At(200, kTop + kHeading).kind, MenuTap::Kind::kItem);

  // With a row of buttons, the detail is plain text, and the row above the
  // heading is lower.
  spots = fixture.Draw(menu, {.hints = true});
  constexpr std::int32_t kHigher = Fixture::kRow - Fixture::kLowRow;
  EXPECT_EQ(spots.parts.rows[0].bottom, kTop - kHigher);
  EXPECT_EQ(spots.At(399, kTop - kHigher).kind, MenuTap::Kind::kNothing);
  EXPECT_FALSE(fixture.InkAlong(heading[0].x, under - kHigher, 1));
}

TEST(MenuDrawer, SaysWhichItemAHeadingIsOverOnALaterPageToo) {
  Fixture fixture;
  ListSource source("Menu", 30);
  source.headings = {{14, {.text = "Group", .detail = "Sort", .acts = true}}};
  Menu menu(source);
  menu.Open(0);
  menu.MarkAt(14);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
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
  // The heading has 9 pixels above its text, 3 fewer than a plain heading. It
  // is black from the row above it to the black line under it.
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
  // The drawer places the texts before it inverts the heading, so they are
  // white.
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
  menu.MarkAt(fixture.Draw(menu).after);
  const MenuDrawer::Spots spots = fixture.Draw(menu);
  ASSERT_GT(spots.first, 1U);
  // The repeated heading looks like the heading over the group's first row, and
  // moves the rows down.
  constexpr std::int32_t kHeading = 46;
  EXPECT_EQ(spots.parts.rows[0].top, Fixture::kRowsTop + kHeading);
  EXPECT_EQ(fixture.TextBetween(Fixture::kRowsTop, Fixture::kRowsTop + kHeading).size(), 4U + 5U);
  EXPECT_LE(spots.parts.rows.at(spots.parts.count - 1).bottom, Fixture::kRowsTop + spots.room.footed);
  // A tap on its detail returns the index of the row under it.
  EXPECT_EQ(spots.At(300, Fixture::kRowsTop).kind, MenuTap::Kind::kDetail);
  EXPECT_EQ(spots.At(300, Fixture::kRowsTop).index, spots.first);

  source.repeatsHeadings = false;
  EXPECT_EQ(fixture.Draw(menu).parts.rows[0].top, Fixture::kRowsTop);
}

TEST(MenuDrawer, UnderlinesOnlyADetailThatAFingerCanActOn) {
  // The page has one more heading than it has areas to tap, so the last detail is
  // plain text.
  constexpr std::size_t kHeadings = PartSpots::kMostAreas + 1;
  ListSource source("Menu", kHeadings);
  for (std::size_t item = 0; item < kHeadings; ++item) {
    source.headings[item] = {.text = "Group", .detail = "Sort", .acts = true};
  }
  Fixture tall(1200);
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = tall.Draw(menu, {.back = false});
  ASSERT_EQ(spots.parts.count, kHeadings);
  ASSERT_EQ(spots.parts.areaCount, PartSpots::kMostAreas);
  for (std::size_t item = 0; item < kHeadings; ++item) {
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
  const MenuDrawer::Spots spots = fixture.Draw(menu);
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
  const PartSpots spots = fixture.drawer.DrawRows("Controls", rows, 1, fixture.panel, Fixture::kMargin, {});
  EXPECT_TRUE(spots.Has(PartSpots::Part::kBack));
  ASSERT_EQ(spots.count, 3U);
  EXPECT_EQ(spots.rows[0].top, Fixture::kRowsTop);
  EXPECT_EQ(spots.rows[1].top, Fixture::kRowsTop + 67);
  EXPECT_EQ(spots.rows[2].top, Fixture::kRowsTop + 134);
  EXPECT_EQ(spots.rows[2].bottom, Fixture::kRowsTop + 134 + Fixture::kRow);
  EXPECT_EQ(spots.rows[0].from, 66);
  EXPECT_EQ(spots.rows[0].to, 334);
  EXPECT_EQ(spots.rows[0].buttonGap, 12);
  // Both buttons have a horizontal stroke. Only the plus has a vertical stroke.
  EXPECT_TRUE(fixture.InkAlong(16, 84, 32));
  EXPECT_TRUE(fixture.InkAlong(352, 84, 32));
  EXPECT_TRUE(fixture.InkAlong(26, 95, 12));
  EXPECT_TRUE(fixture.InkAlong(362, 95, 12));
  EXPECT_FALSE(fixture.InkAlong(31, 91, 2));
  EXPECT_TRUE(fixture.InkAlong(367, 91, 2));
  // A tap on the middle of a knob sets the value that the knob shows.
  EXPECT_EQ(spots.ValueAt(0, 200, 100), 50);
  // The knob's top is at 47 + 9 + 24 + 8 = 88. The knob is 16 pixels high, and
  // its middle is at 200. The track is 3 pixels thick before the knob, and 1
  // after it.
  EXPECT_TRUE(fixture.InkAlong(194, 88, 12));
  EXPECT_TRUE(fixture.InkAlong(194, 103, 12));
  EXPECT_FALSE(fixture.InkAlong(194, 104, 1));
  EXPECT_TRUE(fixture.InkAlong(60, 95, 140));
  EXPECT_TRUE(fixture.InkAlong(206, 96, 134));
  EXPECT_FALSE(fixture.InkAlong(206, 95, 1));
  // The second slider is at its maximum.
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
  // The hints leave less room for the rows.
  EXPECT_EQ(
      roomy.drawer
          .DrawRows("Controls", rows, 0, roomy.panel, Fixture::kMargin, {.hints = true}, MenuDrawer::kControlHints)
          .count,
      2U);
}

}  // namespace
