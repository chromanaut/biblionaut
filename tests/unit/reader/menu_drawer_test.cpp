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

namespace {

using bn::reader::ControlSpots;
using bn::reader::Menu;
using bn::reader::MenuAfter;
using bn::reader::MenuDrawer;
using bn::reader::MenuItem;
using bn::reader::MenuTap;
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

// One list of `count` actions, titled `title`, each labeled with its number,
// and with `sample` below them.
class ListSource final : public bn::reader::MenuSource {
 public:
  ListSource(std::string title, std::size_t count, std::string sample = "")
      : title_(std::move(title)), count_(count), sample_(std::move(sample)) {}

  std::string MenuTitle(std::uint16_t /*list*/) const override { return title_; }
  std::size_t MenuCount(std::uint16_t /*list*/) const override { return count_; }
  std::string MenuLabel(std::uint16_t /*list*/, std::size_t index) const override {
    return "item " + std::to_string(index);
  }
  MenuItem MenuItemAt(std::uint16_t /*list*/, std::size_t /*index*/) const override { return {}; }
  std::string_view MenuSample(std::uint16_t /*list*/) const override { return sample_; }
  MenuAfter MenuChoose(std::uint16_t /*list*/, std::size_t /*index*/) override { return MenuAfter::kStay; }

 private:
  std::string title_;
  std::size_t count_;
  std::string sample_;
};

// One list of items with the given labels, each nested as deep as its number.
class NestedSource final : public bn::reader::MenuSource {
 public:
  explicit NestedSource(std::vector<std::string> labels) : labels_(std::move(labels)) {}

  std::string MenuTitle(std::uint16_t /*list*/) const override { return "Contents"; }
  std::size_t MenuCount(std::uint16_t /*list*/) const override { return labels_.size(); }
  std::string MenuLabel(std::uint16_t /*list*/, std::size_t index) const override { return labels_[index]; }
  MenuItem MenuItemAt(std::uint16_t /*list*/, std::size_t /*index*/) const override { return {}; }
  std::size_t MenuIndent(std::uint16_t /*list*/, std::size_t index) const override { return index; }
  MenuAfter MenuChoose(std::uint16_t /*list*/, std::size_t /*index*/) override { return MenuAfter::kStay; }

 private:
  std::vector<std::string> labels_;
};

// A sample of `words` words of nine characters each. A word reaches 88
// pixels from its pen, and a space and the next word reach 95 more, so four
// words fill a line of the 380 pixels between the page's margins.
std::string SampleOf(std::size_t words) {
  std::string sample;
  for (std::size_t word = 0; word < words; ++word) {
    sample += word == 0 ? "" : " ";
    sample += "abcdefghi";
  }
  return sample;
}

// A page 400 by 600 pixels drawn with a margin of 10, in a face at size 20,
// plain and bold, whose lines are 24 pixels tall, so a menu's rows are 36
// apart. Each printable character is a block of ink 8 pixels wide that
// advances the pen 10, an ellipsis is one 6 wide that advances it as far, and
// a space advances it 5. The first row's text is two
// rows below the title's top, at 82, so its row begins halfway between the
// two texts above it, at 76; and 14 rows fit on the page.
//
// On a touch screen, the same 14 rows fit. A long list gives up the last of
// them to its foot, whose text runs from 566 to the bottom margin, at 590,
// and whose tap area begins half the space between two rows' text above
// that, at 560.
struct Fixture {
  static constexpr std::uint16_t kMargin = 10;
  static constexpr std::uint16_t kHeight = 600;
  static constexpr std::int32_t kRowsTop = 76;
  static constexpr std::int32_t kPitch = 36;
  static constexpr std::int32_t kTitleBottom = 34;  // The title's top, 10, and a line.
  static constexpr std::int32_t kFootText = 566;
  static constexpr std::int32_t kFootTop = 560;
  static constexpr std::uint8_t kEllipsisWidth = 6;

  // A page `width` pixels wide and `height` tall.
  explicit Fixture(std::uint16_t width = 400, std::uint16_t height = kHeight) {
    std::vector<bn::test::ImageFace> faces;
    for (const std::uint8_t style : {std::uint8_t{0}, bn::draw::kBold}) {
      bn::test::ImageFace face = bn::test::EmptyFace(0, style, 20);
      for (std::uint32_t letter = '!'; letter <= '~'; ++letter) {
        face.glyphs[letter] = bn::test::Block(40, 8, 12, 3);
      }
      face.glyphs[' '] = bn::test::Blank(20);
      face.glyphs[0x2026] = bn::test::Block(40, kEllipsisWidth, 12, 3);
      faces.push_back(face);
    }
    image = bn::test::FontImageBytes(faces);
    EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
    bn::layout::ReadingChoices choices;
    choices.size = 20;
    choices.pageWidth = width;
    choices.pageHeight = height;
    choices.pageMargin = kMargin;
    EXPECT_TRUE(setting.Choose(choices));
    display.present = true;
    display.levels = 4;
    display.Resize({.width = width, .height = height});
    EXPECT_TRUE(panel.Start());
  }

  MenuDrawer::Spots Draw(const Menu& menu, bool touch) { return drawer.Draw(menu, panel, kMargin, touch); }

  // The glyphs of text placed with their tops from `top` to before `bottom`,
  // leaving out the ink of the line and the square.
  std::vector<Placed> TextBetween(std::int32_t top, std::int32_t bottom) const {
    std::vector<Placed> found;
    for (const Placed& glyph : panel.Glyphs()) {
      if (glyph.kind == Placed::Kind::kGlyph && glyph.y >= top && glyph.y < bottom) {
        found.push_back(glyph);
      }
    }
    return found;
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

std::int32_t RightmostOf(const std::vector<Placed>& glyphs) {
  std::int32_t right = 0;
  for (const Placed& glyph : glyphs) {
    right = std::max<std::int32_t>(right, glyph.x + glyph.width);
  }
  return right;
}

TEST(MenuDrawer, FindsTheItemATapLandsOnAnywhereAcrossItsRow) {
  Fixture fixture;
  ListSource source("Menu", 4);
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu, false);
  EXPECT_EQ(spots.rowsTop, Fixture::kRowsTop);
  EXPECT_EQ(spots.pitch, Fixture::kPitch);
  EXPECT_EQ(spots.shown, 4U);
  constexpr std::int32_t kTop = Fixture::kRowsTop;
  const MenuTap first = spots.At(0, kTop);
  EXPECT_EQ(first.kind, MenuTap::Kind::kItem);
  EXPECT_EQ(first.index, 0U);
  // The tap names the list drawn.
  EXPECT_EQ(first.list, 0U);
  EXPECT_EQ(first.depth, 1U);
  EXPECT_EQ(spots.At(399, kTop + Fixture::kPitch - 1).kind, MenuTap::Kind::kItem);
  EXPECT_EQ(spots.At(399, kTop + Fixture::kPitch - 1).index, 0U);
  EXPECT_EQ(spots.At(200, kTop + Fixture::kPitch).index, 1U);
  EXPECT_EQ(spots.At(200, kTop + (4 * Fixture::kPitch) - 1).index, 3U);
  // Below the last item, and in the title bar, which has no Back without
  // touch, a tap lands on nothing.
  EXPECT_EQ(spots.At(200, kTop + (4 * Fixture::kPitch)).kind, MenuTap::Kind::kNothing);
  EXPECT_EQ(spots.At(390, 20).kind, MenuTap::Kind::kNothing);
  EXPECT_FALSE(spots.back);
  EXPECT_LT(RightmostOf(fixture.TextBetween(0, Fixture::kTitleBottom)), 200);
}

TEST(MenuDrawer, PutsBackAtTheRightOfTheTitleBarOnATouchScreen) {
  Fixture fixture;
  ListSource source("Menu", 4);
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu, true);
  EXPECT_TRUE(spots.back);
  // Back's last glyph ends at the right margin.
  EXPECT_EQ(RightmostOf(fixture.TextBetween(0, Fixture::kTitleBottom)), 390);
  // A tap on the right half of the bar is on Back; on the left half, on nothing.
  EXPECT_EQ(spots.At(300, 20).kind, MenuTap::Kind::kBack);
  EXPECT_EQ(spots.At(200, Fixture::kRowsTop - 1).kind, MenuTap::Kind::kBack);
  EXPECT_EQ(spots.At(100, 20).kind, MenuTap::Kind::kNothing);
  // The rows begin where they do without touch.
  EXPECT_EQ(spots.rowsTop, Fixture::kRowsTop);
  EXPECT_EQ(spots.At(300, Fixture::kRowsTop).kind, MenuTap::Kind::kItem);
}

TEST(MenuDrawer, IndentsANestedItemByHalfALineForEachLevelUpToItsMost) {
  // Eight items, each nested one level deeper than the one before.
  Fixture fixture;
  const std::vector<std::string> labels(8, "xx");
  NestedSource source(labels);
  Menu menu(source);
  menu.Open(0);
  static_cast<void>(fixture.Draw(menu, false));
  std::int32_t first = 0;
  for (std::int32_t row = 0; row < 8; ++row) {
    const std::int32_t top = Fixture::kRowsTop + (row * Fixture::kPitch);
    const std::vector<Placed> glyphs = fixture.TextBetween(top, top + Fixture::kPitch);
    ASSERT_EQ(glyphs.size(), 2U) << "row " << row;
    const std::int32_t left = std::min<std::int32_t>(glyphs[0].x, glyphs[1].x);
    if (row == 0) {
      first = left;
    }
    // Half of a line's 24 pixels for each level.
    EXPECT_EQ(left, first + (12 * std::min<std::int32_t>(row, MenuDrawer::kMostIndent))) << "row " << row;
  }
}

TEST(MenuDrawer, CutsALabelTooLongForThePageShort) {
  // Labels longer than their rows have room for, the last one longer than the
  // drawer reads, each nested one level deeper than the one before.
  Fixture fixture;
  NestedSource source({std::string(80, 'x'), std::string(80, 'x'), std::string(400, 'x')});
  Menu menu(source);
  menu.Open(0);
  static_cast<void>(fixture.Draw(menu, false));
  std::vector<std::size_t> counts;
  for (std::int32_t row = 0; row < 3; ++row) {
    const std::int32_t top = Fixture::kRowsTop + (row * Fixture::kPitch);
    const std::vector<Placed> glyphs = fixture.TextBetween(top, top + Fixture::kPitch);
    EXPECT_LE(RightmostOf(glyphs), 390) << "row " << row;
    counts.push_back(glyphs.size());
    // The last glyph is the ellipsis, and the only one.
    const auto last = std::ranges::max_element(glyphs, {}, &Placed::x);
    ASSERT_NE(last, glyphs.end());
    EXPECT_EQ(last->width, Fixture::kEllipsisWidth) << "row " << row;
    EXPECT_EQ(std::ranges::count(glyphs, Fixture::kEllipsisWidth, &Placed::width), 1) << "row " << row;
  }
  // The text of an item begins a line's height, 24, after the margin. The 356
  // pixels from there to the other margin hold 35 characters, 10 apart, and
  // the ellipsis. Each level leaves 12 pixels fewer.
  EXPECT_EQ(counts[0], 36U);
  EXPECT_LT(counts[1], counts[0]);
  EXPECT_LT(counts[2], counts[1]);
}

TEST(MenuDrawer, CutsOffATitleBeforeBack) {
  Fixture fixture;
  ListSource source(std::string(40, 'T'), 4);
  Menu menu(source);
  menu.Open(0);
  static_cast<void>(fixture.Draw(menu, true));
  // Back is 4 glyphs, from 352 to 390; the title stops a line height, 24, before.
  const std::vector<Placed> bar = fixture.TextBetween(0, Fixture::kTitleBottom);
  std::size_t back = 0;
  for (const Placed& glyph : bar) {
    if (glyph.x >= 352) {
      ++back;
    } else {
      EXPECT_LE(glyph.x + glyph.width, 328) << glyph.x;
    }
  }
  EXPECT_EQ(back, 4U);
}

TEST(MenuDrawer, ShowsALongListAWindowAtATimeWithPreviousAndNextAtItsFootOnATouchScreen) {
  Fixture fixture;
  ListSource source("Books", 30);
  Menu menu(source);
  menu.Open(0);
  // Of the 14 rows that fit, the foot takes the last: 13 items a window.
  MenuDrawer::Spots spots = fixture.Draw(menu, true);
  EXPECT_EQ(spots.first, 0U);
  EXPECT_EQ(spots.shown, 13U);
  EXPECT_FALSE(spots.earlier);
  EXPECT_TRUE(spots.later);
  // The foot's text ends at the bottom margin, and its tap area begins half
  // the space between two rows' text above the text.
  EXPECT_EQ(spots.footTop, Fixture::kFootTop);
  const std::vector<Placed> foot = fixture.TextBetween(Fixture::kFootText, Fixture::kHeight);
  EXPECT_EQ(RightmostOf(foot), 390);  // Next ends at the right margin.
  EXPECT_EQ(foot.size(), 4U + 4U);    // "Next" and "1 of 3", whose spaces place no glyph.
  EXPECT_EQ(spots.At(100, 570).kind, MenuTap::Kind::kNothing);
  const MenuTap later = spots.At(300, 570);
  EXPECT_EQ(later.kind, MenuTap::Kind::kLater);
  EXPECT_EQ(later.index, 13U);

  EXPECT_EQ(menu.Tap(later), Menu::Result::kMoved);
  spots = fixture.Draw(menu, true);
  EXPECT_EQ(spots.first, 13U);
  EXPECT_EQ(spots.shown, 13U);
  EXPECT_TRUE(spots.earlier);
  EXPECT_EQ(spots.earlierFirst, 0U);
  EXPECT_EQ(spots.laterFirst, 26U);
  // "Previous", "2 of 3" and "Next".
  EXPECT_EQ(fixture.TextBetween(Fixture::kFootText, Fixture::kHeight).size(), 8U + 4U + 4U);
  const MenuTap first = spots.At(Fixture::kMargin, Fixture::kRowsTop);
  EXPECT_EQ(first.kind, MenuTap::Kind::kItem);
  EXPECT_EQ(first.index, 13U);

  EXPECT_EQ(menu.Tap(spots.At(300, 570)), Menu::Result::kMoved);
  spots = fixture.Draw(menu, true);
  EXPECT_EQ(spots.first, 26U);
  EXPECT_EQ(spots.shown, 4U);
  EXPECT_FALSE(spots.later);
  EXPECT_EQ(spots.At(300, 570).kind, MenuTap::Kind::kNothing);
  EXPECT_EQ(menu.Tap(spots.At(100, 570)), Menu::Result::kMoved);
  EXPECT_EQ(menu.Mark(), 13U);
}

TEST(MenuDrawer, LeavesOutWhichWindowIsShownWhereItWouldComeNearPreviousOrNext) {
  Fixture fixture(260);
  ListSource source("Books", 30);
  Menu menu(source);
  menu.Open(0);
  MenuDrawer::Spots spots = fixture.Draw(menu, true);
  ASSERT_EQ(menu.Tap(spots.At(250, 570)), Menu::Result::kMoved);
  spots = fixture.Draw(menu, true);
  ASSERT_TRUE(spots.earlier && spots.later);
  // Previous runs from 10 to 88 and Next from 212 to 250. Kept a line height,
  // 24, from each, "2 of 3", 48 pixels wide, has only 36 around the page's
  // middle, at 130: from 112 to 148.
  const std::vector<Placed> foot = fixture.TextBetween(Fixture::kFootText, Fixture::kHeight);
  EXPECT_EQ(foot.size(), 8U + 4U);
  for (const Placed& glyph : foot) {
    EXPECT_TRUE(glyph.x + glyph.width <= 88 || glyph.x >= 212) << glyph.x;
  }
}

TEST(MenuDrawer, GivesNoFootToAListThatFitsOrToAScreenWithoutTouch) {
  Fixture fixture;
  ListSource fits("Books", 14);
  Menu menu(fits);
  menu.Open(0);
  MenuDrawer::Spots spots = fixture.Draw(menu, true);
  EXPECT_EQ(spots.shown, 14U);
  EXPECT_FALSE(spots.earlier || spots.later);
  // Below the last row, a tap lands on nothing.
  EXPECT_EQ(spots.At(300, 590).kind, MenuTap::Kind::kNothing);

  ListSource longer("Books", 30);
  Menu buttons(longer);
  buttons.Open(0);
  spots = fixture.Draw(buttons, false);
  EXPECT_EQ(spots.shown, 14U);
  EXPECT_FALSE(spots.earlier || spots.later);
}

// Whether the panel holds a piece of the line or the square with its top at
// `y`.
bool InkAt(const Fixture& fixture, std::int32_t y) {
  return std::ranges::any_of(fixture.panel.Glyphs(),
                             [y](const Placed& glyph) { return glyph.kind == Placed::Kind::kInk && glyph.y == y; });
}

// The glyphs of text that the panel holds, leaving out the ink.
std::size_t TextGlyphs(const Fixture& fixture) {
  return static_cast<std::size_t>(std::ranges::count(fixture.panel.Glyphs(), Placed::Kind::kGlyph, &Placed::kind));
}

TEST(MenuDrawer, DrawsAListsSampleBelowItsItemsUnderALineInAsManyLinesAsFit) {
  // The last of four items has its text's top at 190, so the line under the
  // items has its top at 220, as the line under the title does 30 below the
  // title's top. The sample's first line has its top two rows below the last
  // item's, at 262, and each of its lines is 24 below the one before, down to
  // the last whose bottom is within the margin: its 13th, at 550.
  Fixture fixture;
  ListSource source("Size", 4, SampleOf(60));
  Menu menu(source);
  menu.Open(0);
  const MenuDrawer::Spots spots = fixture.Draw(menu, false);
  EXPECT_EQ(spots.shown, 4U);
  EXPECT_TRUE(InkAt(fixture, 40));
  EXPECT_TRUE(InkAt(fixture, 220));
  EXPECT_TRUE(fixture.TextBetween(214, 262).empty());
  for (std::int32_t line = 0; line < 13; ++line) {
    const std::int32_t top = 262 + (line * 24);
    EXPECT_EQ(fixture.TextBetween(top, top + 24).size(), 4U * 9U) << line;
  }
  EXPECT_TRUE(fixture.TextBetween(574, 600).empty());
  // A tap on the sample lands on nothing.
  EXPECT_EQ(spots.At(200, 300).kind, MenuTap::Kind::kNothing);

  // A sample shorter than a line is one line.
  ListSource shorter("Size", 4, SampleOf(2));
  Menu small(shorter);
  small.Open(0);
  static_cast<void>(fixture.Draw(small, false));
  EXPECT_EQ(fixture.TextBetween(262, 286).size(), 2U * 9U);
  EXPECT_TRUE(fixture.TextBetween(286, 600).empty());
}

TEST(MenuDrawer, LeavesOutTheSampleOfAListThatLeavesNoRoomForALineOfIt) {
  // With 13 items, the sample's first line would begin at 586, and its bottom
  // would be below the margin. A list longer than the page fills it, with or
  // without a foot.
  struct Case {
    std::size_t count;
    bool touch;
  };
  for (const auto& [count, touch] : {Case{13, false}, Case{30, false}, Case{30, true}}) {
    Fixture fixture;
    ListSource plain("Size", count);
    Menu without(plain);
    without.Open(0);
    static_cast<void>(fixture.Draw(without, touch));
    const std::size_t glyphs = TextGlyphs(fixture);
    const std::size_t pieces = fixture.panel.Glyphs().size() - glyphs;

    ListSource sampled("Size", count, SampleOf(60));
    Menu with(sampled);
    with.Open(0);
    static_cast<void>(fixture.Draw(with, touch));
    EXPECT_EQ(TextGlyphs(fixture), glyphs) << count << (touch ? " with touch" : "");
    EXPECT_EQ(fixture.panel.Glyphs().size() - TextGlyphs(fixture), pieces) << count << (touch ? " with touch" : "");
  }
}

// A page of controls on the same page: its title bar as a list's, and then a
// row for each slider, three rows of a list (108 pixels) tall, the first
// beginning where a list's first row does. A slider's label stands a line
// height in from the margin, at 34, where its track starts; the track ends
// the knob's half width, the strip's thickness of 8, before the right
// margin, at 382.
TEST(MenuDrawer, DrawsAPageOfControlsARowForEachSliderWithItsTrack) {
  Fixture fixture;
  const std::array<MenuDrawer::ControlRow, 2> rows = {
      MenuDrawer::ControlRow{.label = "Light", .text = "50", .slider = {.value = 50, .most = 100, .step = 5}},
      MenuDrawer::ControlRow{.label = "Warmth", .text = "10", .slider = {.value = 10, .most = 10, .step = 1}}};
  const ControlSpots spots = fixture.drawer.DrawControls("Controls", rows, 1, fixture.panel, Fixture::kMargin, true);
  EXPECT_TRUE(spots.back);
  EXPECT_EQ(spots.width, 400);
  EXPECT_EQ(spots.barBottom, Fixture::kRowsTop);
  ASSERT_EQ(spots.count, 2U);
  EXPECT_EQ(spots.rows[0].top, Fixture::kRowsTop);
  EXPECT_EQ(spots.rows[0].bottom, Fixture::kRowsTop + 108);
  EXPECT_EQ(spots.rows[1].top, Fixture::kRowsTop + 108);
  EXPECT_EQ(spots.rows[1].bottom, Fixture::kRowsTop + 216);
  for (const ControlSpots::Row& row : spots.rows) {
    if (&row - spots.rows.data() < 2) {
      EXPECT_EQ(row.from, 34);
      EXPECT_EQ(row.to, 382);
    }
  }
  // Back at the right of the bar, as on a list.
  EXPECT_EQ(RightmostOf(fixture.TextBetween(0, Fixture::kTitleBottom)), 390);
  // Each row's line of text: the label from 34, and the value ending at the
  // right margin.
  const std::vector<Placed> light = fixture.TextBetween(Fixture::kRowsTop, Fixture::kRowsTop + 36);
  ASSERT_EQ(light.size(), 7U);  // "Light" and "50".
  EXPECT_EQ(std::ranges::min(light, {}, &Placed::x).x, 34);
  EXPECT_EQ(RightmostOf(light), 390);
  // The ink: the square before the marked row's label, and each track's
  // thin line, its thick part and its knob, a line (24) tall around the
  // track's middle, a row below the text.
  const auto ink = [&](std::int32_t top, std::int32_t bottom) {
    std::vector<Placed> found;
    for (const Placed& glyph : fixture.panel.Glyphs()) {
      if (glyph.kind == Placed::Kind::kInk && glyph.y >= top && glyph.y < bottom) {
        found.push_back(glyph);
      }
    }
    return found;
  };
  const std::int32_t lightTrack = 82 + 36 + 12;  // The first row's text top, a row, and half a line.
  std::int32_t knobLeft = -1;
  std::int32_t knobInk = 0;
  for (const Placed& piece : ink(lightTrack - 12, lightTrack + 12)) {
    if (piece.width == 16) {
      knobLeft = piece.x;
      knobInk += piece.height;
    }
  }
  // At 50 of 100, the knob's middle is halfway along the track, at 208.
  EXPECT_EQ(knobLeft, 200);
  EXPECT_EQ(knobInk, 24);
  // The square stands only before the marked row's label.
  EXPECT_TRUE(ink(82, 82 + 24).empty());
  const std::vector<Placed> square = ink(82 + 108, 82 + 108 + 24);
  ASSERT_EQ(square.size(), 1U);
  EXPECT_EQ(square.front().x, Fixture::kMargin);
}

TEST(MenuDrawer, DrawsAtMostItsMostSlidersAndNoMarkForOne) {
  Fixture fixture;
  std::vector<MenuDrawer::ControlRow> rows(ControlSpots::kMostSliders + 1,
                                           MenuDrawer::ControlRow{.label = "A", .text = "1", .slider = {}});
  ControlSpots spots = fixture.drawer.DrawControls("Controls", rows, 0, fixture.panel, Fixture::kMargin);
  EXPECT_EQ(spots.count, ControlSpots::kMostSliders);
  EXPECT_FALSE(spots.back);
  // One slider: no square before its label, and with no Back the title bar
  // ends where it does with it.
  spots = fixture.drawer.DrawControls("Controls", std::span(rows).first(1), 0, fixture.panel, Fixture::kMargin);
  EXPECT_EQ(spots.count, 1U);
  EXPECT_EQ(spots.barBottom, Fixture::kRowsTop);
  for (const Placed& glyph : fixture.panel.Glyphs()) {
    EXPECT_FALSE(glyph.kind == Placed::Kind::kInk && glyph.x == Fixture::kMargin && glyph.y >= 82 && glyph.y < 82 + 24)
        << glyph.x;
  }
}

// The rows' text begins at 82, 190 and 298, and each track's knob reaches a
// row and a line below its text: to 142, 250 and 358. On a page 368 tall, the
// third knob ends at the bottom margin, at 358; a pixel less, and the drawer
// leaves that row out, with nothing of it on the page.
TEST(MenuDrawer, LeavesOutASliderWhoseTrackWouldNotFitOnThePage) {
  const std::vector<MenuDrawer::ControlRow> rows(
      3, MenuDrawer::ControlRow{.label = "A", .text = "1", .slider = {.value = 1, .most = 1, .step = 1}});
  Fixture roomy(400, 368);
  EXPECT_EQ(roomy.drawer.DrawControls("Controls", rows, 0, roomy.panel, Fixture::kMargin).count, 3U);
  Fixture tight(400, 367);
  const ControlSpots spots = tight.drawer.DrawControls("Controls", rows, 0, tight.panel, Fixture::kMargin);
  EXPECT_EQ(spots.count, 2U);
  for (const Placed& glyph : tight.panel.Glyphs()) {
    EXPECT_LT(glyph.y, spots.rows[1].bottom) << glyph.x;
  }
}

}  // namespace
