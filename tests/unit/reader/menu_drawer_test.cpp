#include "reader/menu_drawer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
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

// One list of `count` actions, titled `title`, each labeled with its number.
class ListSource final : public bn::reader::MenuSource {
 public:
  ListSource(std::string title, std::size_t count) : title_(std::move(title)), count_(count) {}

  std::string MenuTitle(std::uint16_t /*list*/) const override { return title_; }
  std::size_t MenuCount(std::uint16_t /*list*/) const override { return count_; }
  std::string MenuLabel(std::uint16_t /*list*/, std::size_t index) const override {
    return "item " + std::to_string(index);
  }
  MenuItem MenuItemAt(std::uint16_t /*list*/, std::size_t /*index*/) const override { return {}; }
  MenuAfter MenuChoose(std::uint16_t /*list*/, std::size_t /*index*/) override { return MenuAfter::kStay; }

 private:
  std::string title_;
  std::size_t count_;
};

// A page 400 by 600 pixels drawn with a margin of 10, in a face at size 20,
// plain and bold, whose lines are 24 pixels tall, so a menu's rows are 36
// apart. Each printable character is a block of ink 8 pixels wide that
// advances the pen 10, and a space advances it 5. The first row's text is two
// rows below the title's top, at 82, so its row begins halfway between the
// two texts above it, at 76; and 14 rows fit on the page.
//
// On a touch screen, the list keeps 6 pixels, half the space between two
// rows' text, clear of the bands across the top and the bottom of the page,
// where a touch acts on something else: the band above 48, and the one from
// 552 on. So the title's top is at 54, the first row begins at 120, 11 rows
// fit, and a long list's foot has its text from 522 to 546 and its tap area
// from 516.
struct Fixture {
  static constexpr std::uint16_t kMargin = 10;
  static constexpr std::int32_t kRowsTop = 76;
  static constexpr std::int32_t kPitch = 36;
  static constexpr std::int32_t kTitleBottom = 34;  // The title's top, 10, and a line.
  static constexpr std::int32_t kLightBandEnd = 48;
  static constexpr std::int32_t kConfirmBandFrom = 552;
  static constexpr std::int32_t kTouchTitleTop = 54;
  static constexpr std::int32_t kTouchTitleBottom = 78;
  static constexpr std::int32_t kTouchRowsTop = 120;
  static constexpr std::int32_t kTouchFootText = 522;
  static constexpr std::int32_t kTouchFootTop = 516;

  // A page `width` pixels wide.
  explicit Fixture(std::uint16_t width = 400) {
    std::vector<bn::test::ImageFace> faces;
    for (const std::uint8_t style : {std::uint8_t{0}, bn::draw::kBold}) {
      bn::test::ImageFace face = bn::test::EmptyFace(0, style, 20);
      for (std::uint32_t letter = '!'; letter <= '~'; ++letter) {
        face.glyphs[letter] = bn::test::Block(40, 8, 12, 3);
      }
      face.glyphs[' '] = bn::test::Blank(20);
      faces.push_back(face);
    }
    image = bn::test::FontImageBytes(faces);
    EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
    bn::layout::ReadingChoices choices;
    choices.size = 20;
    choices.pageWidth = width;
    choices.pageHeight = 600;
    choices.pageMargin = kMargin;
    EXPECT_TRUE(setting.Choose(choices));
    display.present = true;
    display.levels = 4;
    display.Resize({.width = width, .height = 600});
    EXPECT_TRUE(panel.Start());
    panel.UseOwnPictures(own);
  }

  MenuDrawer::Spots Draw(const Menu& menu, bool touch) { return drawer.Draw(menu, panel, own, kMargin, touch); }

  // The glyphs of text placed with their tops from `top` to before `bottom`,
  // leaving out the ink of the line and the square.
  std::vector<Placed> TextBetween(std::int32_t top, std::int32_t bottom) const {
    std::vector<Placed> found;
    for (const Placed& glyph : panel.Glyphs()) {
      if (!glyph.own && glyph.y >= top && glyph.y < bottom) {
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
  std::vector<std::uint8_t> own = std::vector<std::uint8_t>(16384);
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
  EXPECT_EQ(RightmostOf(fixture.TextBetween(Fixture::kTouchTitleTop, Fixture::kTouchTitleBottom)), 390);
  // A tap on the right half of the bar is on Back; on the left half, on nothing.
  EXPECT_EQ(spots.At(300, 60).kind, MenuTap::Kind::kBack);
  EXPECT_EQ(spots.At(200, Fixture::kTouchRowsTop - 1).kind, MenuTap::Kind::kBack);
  EXPECT_EQ(spots.At(100, 60).kind, MenuTap::Kind::kNothing);
  // The rows begin below the title, which keeps clear of the band across the
  // top.
  EXPECT_EQ(spots.rowsTop, Fixture::kTouchRowsTop);
  EXPECT_EQ(spots.At(300, Fixture::kTouchRowsTop).kind, MenuTap::Kind::kItem);
}

TEST(MenuDrawer, CutsOffATitleBeforeBack) {
  Fixture fixture;
  ListSource source(std::string(40, 'T'), 4);
  Menu menu(source);
  menu.Open(0);
  static_cast<void>(fixture.Draw(menu, true));
  // Back is 4 glyphs, from 352 to 390; the title stops a line height, 24, before.
  const std::vector<Placed> bar = fixture.TextBetween(Fixture::kTouchTitleTop, Fixture::kTouchTitleBottom);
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
  // Of the 11 rows that fit, the foot takes the last: 10 items a window.
  MenuDrawer::Spots spots = fixture.Draw(menu, true);
  EXPECT_EQ(spots.first, 0U);
  EXPECT_EQ(spots.shown, 10U);
  EXPECT_FALSE(spots.earlier);
  EXPECT_TRUE(spots.later);
  // The foot's text ends half the space between two rows' text above the
  // band across the bottom, and its tap area begins as far above the text.
  EXPECT_EQ(spots.footTop, Fixture::kTouchFootTop);
  const std::vector<Placed> foot = fixture.TextBetween(Fixture::kTouchFootText, Fixture::kConfirmBandFrom);
  EXPECT_EQ(RightmostOf(foot), 390);  // Next ends at the right margin.
  EXPECT_EQ(foot.size(), 4U + 4U);    // "Next" and "1 of 3", whose spaces place no glyph.
  EXPECT_EQ(spots.At(100, 530).kind, MenuTap::Kind::kNothing);
  const MenuTap later = spots.At(300, 530);
  EXPECT_EQ(later.kind, MenuTap::Kind::kLater);
  EXPECT_EQ(later.index, 10U);

  EXPECT_EQ(menu.Tap(later), Menu::Result::kMoved);
  spots = fixture.Draw(menu, true);
  EXPECT_EQ(spots.first, 10U);
  EXPECT_EQ(spots.shown, 10U);
  EXPECT_TRUE(spots.earlier);
  EXPECT_EQ(spots.earlierFirst, 0U);
  EXPECT_EQ(spots.laterFirst, 20U);
  // "Previous", "2 of 3" and "Next".
  EXPECT_EQ(fixture.TextBetween(Fixture::kTouchFootText, Fixture::kConfirmBandFrom).size(), 8U + 4U + 4U);
  const MenuTap first = spots.At(Fixture::kMargin, Fixture::kTouchRowsTop);
  EXPECT_EQ(first.kind, MenuTap::Kind::kItem);
  EXPECT_EQ(first.index, 10U);

  EXPECT_EQ(menu.Tap(spots.At(300, 530)), Menu::Result::kMoved);
  spots = fixture.Draw(menu, true);
  EXPECT_EQ(spots.first, 20U);
  EXPECT_EQ(spots.shown, 10U);
  EXPECT_FALSE(spots.later);
  EXPECT_EQ(spots.At(300, 530).kind, MenuTap::Kind::kNothing);
  EXPECT_EQ(menu.Tap(spots.At(100, 530)), Menu::Result::kMoved);
  EXPECT_EQ(menu.Mark(), 10U);
}

TEST(MenuDrawer, KeepsAListClearOfTheTouchBandsAcrossTheTopAndTheBottomOfThePage) {
  Fixture fixture;
  ListSource source("Books", 30);
  Menu menu(source);
  menu.Open(0);
  MenuDrawer::Spots spots = fixture.Draw(menu, true);
  ASSERT_EQ(menu.Tap(spots.At(300, 530)), Menu::Result::kMoved);  // The second window, with Previous and Next.
  spots = fixture.Draw(menu, true);
  ASSERT_TRUE(spots.earlier && spots.later);
  // Every glyph and every stroke of ink: the title and Back, the line under
  // them, the square, the items and the foot.
  ASSERT_FALSE(fixture.panel.Glyphs().empty());
  for (const Placed& glyph : fixture.panel.Glyphs()) {
    EXPECT_GE(glyph.y, Fixture::kLightBandEnd);
    EXPECT_LE(glyph.y + glyph.height, Fixture::kConfirmBandFrom);
  }
}

TEST(MenuDrawer, LeavesOutWhichWindowIsShownWhereItWouldComeNearPreviousOrNext) {
  Fixture fixture(260);
  ListSource source("Books", 30);
  Menu menu(source);
  menu.Open(0);
  MenuDrawer::Spots spots = fixture.Draw(menu, true);
  ASSERT_EQ(menu.Tap(spots.At(250, 530)), Menu::Result::kMoved);
  spots = fixture.Draw(menu, true);
  ASSERT_TRUE(spots.earlier && spots.later);
  // Previous runs from 10 to 88 and Next from 212 to 250. Kept a line height,
  // 24, from each, "2 of 3", 48 pixels wide, has only 36 around the page's
  // middle, at 130: from 112 to 148.
  const std::vector<Placed> foot = fixture.TextBetween(Fixture::kTouchFootText, Fixture::kConfirmBandFrom);
  EXPECT_EQ(foot.size(), 8U + 4U);
  for (const Placed& glyph : foot) {
    EXPECT_TRUE(glyph.x + glyph.width <= 88 || glyph.x >= 212) << glyph.x;
  }
}

TEST(MenuDrawer, GivesNoFootToAListThatFitsOrToAScreenWithoutTouch) {
  Fixture fixture;
  ListSource fits("Books", 11);
  Menu menu(fits);
  menu.Open(0);
  MenuDrawer::Spots spots = fixture.Draw(menu, true);
  EXPECT_EQ(spots.shown, 11U);
  EXPECT_FALSE(spots.earlier || spots.later);
  EXPECT_EQ(spots.At(300, 530).kind, MenuTap::Kind::kNothing);

  ListSource longer("Books", 30);
  Menu buttons(longer);
  buttons.Open(0);
  spots = fixture.Draw(buttons, false);
  EXPECT_EQ(spots.shown, 14U);
  EXPECT_FALSE(spots.earlier || spots.later);
}

}  // namespace
