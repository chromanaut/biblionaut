#include "ui/page_parts.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "display_fakes.h"
#include "draw/font.h"
#include "font_image.h"
#include "hw/plane_panel.h"
#include "ui/controls.h"
#include "ui/glyph_panel.h"
#include "ui/page_look.h"
#include "ui/row_picture.h"
#include "ui/screen_text.h"
#include "ui/shapes.h"

namespace {

using bn::ui::BarPlaces;
using bn::ui::Control;
using bn::ui::FootPlaces;
using bn::ui::GlyphPanel;
using bn::ui::HintPlaces;
using bn::ui::PageFoot;
using bn::ui::PageLook;
using bn::ui::PageRow;
using bn::ui::PicturePlaces;
using bn::ui::RowPicture;
using bn::ui::RowPictureSize;
using bn::ui::RowPlaces;
using bn::ui::ScreenText;
using bn::ui::SliderPlaces;
using bn::ui::SwitchPlaces;
using bn::ui::TabPlaces;
using bn::ui::TitlePlaces;
using Pixel = std::pair<std::int32_t, std::int32_t>;

class StillClock final : public bn::core::Clock {
 public:
  std::uint64_t NowUs() noexcept override { return 0; }
};

// A page of 64 by 48 pixels.
struct Page {
  Page() {
    image = bn::test::FontImageBytes({bn::test::EmptyFace(0, 0, 20)});
    EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
    display.present = true;
    display.levels = 4;
    display.Resize({.width = 64, .height = 48});
    EXPECT_TRUE(panel.Start());
    panel.Clear();
  }

  // Returns the pixels in rectangles with ink of `level`.
  std::set<Pixel> Ink(std::uint8_t level = GlyphPanel::kBlack) const {
    std::set<Pixel> pixels;
    for (const GlyphPanel::Placed& piece : panel.Glyphs()) {
      if (piece.kind != GlyphPanel::Placed::Kind::kInk || piece.ink != level) {
        continue;
      }
      for (std::int32_t y = piece.y; y < piece.y + piece.height; ++y) {
        for (std::int32_t x = piece.x; x < piece.x + piece.width; ++x) {
          pixels.emplace(x, y);
        }
      }
    }
    return pixels;
  }

  std::vector<std::uint8_t> image;
  bn::draw::FontImage fonts;
  StillClock clock;
  bn::test::FakeDisplay display;
  bn::hw::PlanePanel planes{display, clock};
  GlyphPanel panel{planes, clock, fonts};
};

// Returns the pixels for which `drawing` has a character other than '.'. Each
// string is a row. The first character of the first row is at `left`, `top`.
std::set<Pixel> Marked(const std::vector<std::string_view>& drawing, std::int32_t left, std::int32_t top) {
  std::set<Pixel> pixels;
  for (std::size_t y = 0; y < drawing.size(); ++y) {
    for (std::size_t x = 0; x < drawing[y].size(); ++x) {
      if (drawing[y][x] != '.') {
        pixels.emplace(left + static_cast<std::int32_t>(x), top + static_cast<std::int32_t>(y));
      }
    }
  }
  return pixels;
}

TEST(Shapes, DrawsALineAcrossTheWholePageAtItsLevelOfInk) {
  Page page;
  PlaceLineAcross(page.panel, 5, 2, 1);
  EXPECT_EQ(page.Ink(1).size(), 128U);
  EXPECT_TRUE(page.Ink(1).contains({0, 5}));
  EXPECT_TRUE(page.Ink(1).contains({63, 6}));
  EXPECT_TRUE(page.Ink().empty());
}

TEST(Shapes, DrawsAnOutlineInsideItsArea) {
  Page page;
  PlaceOutline(page.panel, {.left = 10, .top = 20, .width = 7, .height = 6}, 2);
  EXPECT_EQ(page.Ink(), Marked({"#######", "#######", "##...##", "##...##", "#######", "#######"}, 10, 20));
}

TEST(Shapes, DrawsAMinusAndAPlusAroundTheirMiddle) {
  Page page;
  PlaceMinus(page.panel, 20, 10, 3, 1);
  EXPECT_EQ(page.Ink(), Marked({"######", "######"}, 17, 9));
  page.panel.Clear();
  PlacePlus(page.panel, 20, 10, 3, 1);
  EXPECT_EQ(page.Ink(), Marked({"..##..", "..##..", "######", "######", "..##..", "..##.."}, 17, 7));
}

// Returns the look of a page of 400 by 600 pixels. `text` and `title` are the
// heights of a line of the page's text and of its title.
PageLook LookWith(std::int32_t text, std::int32_t title, std::uint16_t margin = 10) {
  const PageLook::Styles styles{.title = {.number = 0, .lineHeight = title, .baseline = title - 6},
                                .plain = {.number = 1, .lineHeight = text, .baseline = text - 5},
                                .bold = {.number = 2, .lineHeight = text, .baseline = text - 5},
                                .textSize = 20};
  return {styles, 400, 600, margin};
}

TEST(PageLook, KeepsTextTheMarginFromTheSidesOrTwoThirdsOfALineWhereThatIsMore) {
  EXPECT_EQ(LookWith(24, 30).across.left, 16);
  EXPECT_EQ(LookWith(24, 30).across.right, 384);
  EXPECT_EQ(LookWith(24, 30, 40).across.left, 40);
  EXPECT_EQ(LookWith(24, 30, 40).across.right, 360);
}

TEST(PageLook, DrawsLinesNoThinnerAndNoThickerThanItsLimits) {
  const PageLook smallest = LookWith(12, 14);
  EXPECT_EQ(smallest.thin, 1);
  EXPECT_EQ(smallest.thick, 2);
  const PageLook usual = LookWith(45, 50);
  EXPECT_EQ(usual.thin, 3);
  EXPECT_EQ(usual.thick, 4);
  const PageLook largest = LookWith(90, 100);
  EXPECT_EQ(largest.thin, 4);
  EXPECT_EQ(largest.thick, 6);
}

TEST(PageParts, KeepsADetailOnItsTitlesBaselineAndMakesRoomForEachLineOfATitle) {
  const PageLook look = LookWith(24, 30);
  const TitlePlaces bar = TitlePlaces::OfBar(look, 0);
  EXPECT_EQ(bar.textTop, look.aboveTitle);
  EXPECT_EQ(bar.detailTop + look.styles.plain.baseline, bar.textTop + look.styles.title.baseline);
  EXPECT_EQ(bar.lineTop, bar.textTop + look.title + look.belowTitle);
  EXPECT_EQ(bar.bottom, bar.lineTop + look.thick);
  EXPECT_EQ(TitlePlaces::OfBar(look, 0, 3).bottom, bar.bottom + (2 * look.title));
}

TEST(PageParts, MakesATitleAsHighWhereverItIsAndAHeadingLowerThanATitleBar) {
  const PageLook look = LookWith(24, 30);
  const TitlePlaces bar = TitlePlaces::OfBar(look, 100);
  EXPECT_EQ(bar.top, 100);
  EXPECT_EQ(bar.textTop, 100 + look.aboveTitle);
  EXPECT_EQ(bar.Height(), TitlePlaces::OfBar(look, 0).bottom);
  const TitlePlaces heading = TitlePlaces::OfHeading(look, 100, false);
  EXPECT_EQ(heading.top, 100);
  EXPECT_EQ(heading.textTop, 100 + look.aboveHeading);
  EXPECT_EQ(heading.detailTop, heading.textTop);
  EXPECT_EQ(heading.lineTop, heading.textTop + look.text + look.belowHeading);
  EXPECT_EQ(heading.bottom, heading.lineTop + look.thin);
  EXPECT_EQ(heading.Height(), TitlePlaces::OfHeading(look, 0, false).bottom);
  // The text of an inverted heading is in the middle of the black area.
  const TitlePlaces band = TitlePlaces::OfHeading(look, 100, true);
  EXPECT_EQ(band.textTop - band.top, band.lineTop - (band.textTop + look.text));
  EXPECT_LT(band.Height(), heading.Height());
  EXPECT_LT(heading.Height(), bar.Height());
}

TEST(PageParts, CentersTheTabsNamesAboveTheirLine) {
  const PageLook look = LookWith(24, 30);
  const TabPlaces tabs(look);
  EXPECT_EQ(tabs.textTop, look.tabPad);
  EXPECT_EQ(tabs.lineTop - (tabs.textTop + look.text), tabs.textTop);
  EXPECT_EQ(tabs.bottom, tabs.lineTop + look.thick);
}

TEST(PageParts, MakesARowAsHighAsItsPiecesWhereverItIs) {
  const PageLook look = LookWith(24, 30);
  const PageRow plain{.label = "a"};
  const PageRow two{.label = "a", .second = "b"};
  const PageRow slider{.label = "a", .control = Control{}};
  const PageRow option{.label = "a", .control = Control{.kind = Control::Kind::kOption}};
  EXPECT_EQ(RowPlaces(look, plain, 0).Height(), (2 * look.rowPad) + look.text + look.thin);
  EXPECT_EQ(RowPlaces(look, two, 0).Height(), RowPlaces(look, plain, 0).Height() + look.text);
  EXPECT_EQ(RowPlaces(look, slider, 0).Height(), RowPlaces(look, plain, 0).Height() + look.aboveKnob + look.knobHeight);
  EXPECT_EQ(RowPlaces(look, option, 0).Height(), RowPlaces(look, plain, 0).Height());
  for (const PageRow& row : {plain, two, slider, option}) {
    const RowPlaces places(look, row, 100);
    EXPECT_EQ(places.top, 100);
    EXPECT_EQ(places.Height(), RowPlaces(look, row, 0).Height());
    EXPECT_EQ(places.contentTop, 100 + look.rowPad);
    EXPECT_EQ(places.contentTop + places.contentHeight + look.rowPad, places.lineTop);
    EXPECT_EQ(places.lineTop + look.thin, places.bottom);
  }
  // The knob ends where the row's content does.
  const RowPlaces places(look, slider, 100);
  EXPECT_EQ(places.knobTop + look.knobHeight, places.contentTop + places.contentHeight);
}

TEST(PageParts, MakesALowRowHigherForAFingerWithWhatItShowsInTheMiddle) {
  const PageLook look = LookWith(24, 30);
  PageRow plain{.label = "a", .value = "b"};
  EXPECT_LT(RowPlaces(look, plain, 0).Height(), look.touchRow);
  plain.touch = true;
  const RowPlaces places(look, plain, 100);
  EXPECT_EQ(places.Height(), look.touchRow);
  EXPECT_EQ(places.lineTop + look.thin, places.bottom);
  EXPECT_EQ(places.contentTop - places.top, places.lineTop - (places.contentTop + look.text));
  EXPECT_EQ(places.labelTop, places.contentTop);
  EXPECT_EQ(places.valueTop, places.contentTop);
  // A tall row is twice as high.
  PageRow tall = plain;
  tall.tall = true;
  const RowPlaces twice(look, tall, 100);
  EXPECT_EQ(twice.Height(), 2 * look.touchRow);
  const std::int32_t above = twice.contentTop - twice.top;
  const std::int32_t below = twice.lineTop - (twice.contentTop + look.text);
  EXPECT_LE(above, below);
  EXPECT_LE(below, above + 1) << "an odd pixel goes below";
  // These rows are already higher than touchRow.
  PageRow two{.label = "a", .second = "b"};
  PageRow slider{.label = "a", .control = Control{}};
  for (PageRow* const row : {&two, &slider}) {
    const std::int32_t height = RowPlaces(look, *row, 0).Height();
    EXPECT_GT(height, look.touchRow);
    row->touch = true;
    EXPECT_EQ(RowPlaces(look, *row, 0).Height(), height);
    EXPECT_EQ(RowPlaces(look, *row, 0).labelTop, look.rowPad);
  }
}

TEST(PageParts, CentersALabelAndAValueInTheRoomForTwoLines) {
  const PageLook look = LookWith(24, 30);
  const RowPlaces two(look, {.label = "a", .second = "b", .value = "c"}, 100);
  EXPECT_EQ(two.labelTop, two.contentTop);
  EXPECT_EQ(two.secondTop, two.contentTop + look.text);
  EXPECT_EQ(two.valueTop, two.contentTop + (look.text / 2));
  const RowPlaces empty(look, {.label = "a", .value = "c", .lines = 2}, 100);
  EXPECT_EQ(empty.labelTop, empty.contentTop + (look.text / 2));
  EXPECT_EQ(empty.valueTop, empty.labelTop);
}

TEST(PageParts, PutsTheLinesThatARowHasInTheMiddleOfTheRoomForThree) {
  const PageLook look = LookWith(24, 30);
  const std::int32_t top = 100 + look.rowPad;
  const RowPlaces three(look, {.label = "a", .second = "b", .third = "c", .value = "d"}, 100);
  EXPECT_EQ(three.labelTop, top);
  EXPECT_EQ(three.secondTop, top + look.text);
  EXPECT_EQ(three.thirdTop, top + (2 * look.text));
  EXPECT_EQ(three.valueTop, three.secondTop);
  // Two lines are next to each other, with half a line free above and below.
  const RowPlaces second(look, {.label = "a", .second = "b", .value = "d", .lines = 3}, 100);
  EXPECT_EQ(second.labelTop, top + (look.text / 2));
  EXPECT_EQ(second.secondTop, second.labelTop + look.text);
  const RowPlaces third(look, {.label = "a", .third = "c", .value = "d", .lines = 3}, 100);
  EXPECT_EQ(third.labelTop, second.labelTop);
  EXPECT_EQ(third.thirdTop, second.secondTop);
  const RowPlaces label(look, {.label = "a", .value = "d", .lines = 3}, 100);
  EXPECT_EQ(label.labelTop, label.valueTop);
  for (const RowPlaces& places : {second, third, label}) {
    EXPECT_EQ(places.valueTop, three.valueTop);
    EXPECT_EQ(places.Height(), three.Height());
  }
}

TEST(PageParts, HasABarUnderARowsTextAndASliderUnderTheBar) {
  const PageLook look = LookWith(24, 30);
  const PageRow plain{.label = "a", .lines = 3};
  PageRow barred = plain;
  barred.bar = true;
  const RowPlaces places(look, barred, 100);
  EXPECT_EQ(places.Height(), RowPlaces(look, plain, 0).Height() + look.aboveBar + look.barHeight);
  EXPECT_EQ(places.barTop, places.contentTop + (3 * look.text) + look.aboveBar);
  EXPECT_EQ(places.barTop + look.barHeight, places.contentTop + places.contentHeight);
  barred.percent = 42;
  EXPECT_EQ(RowPlaces(look, barred, 0).Height(), places.Height());
  barred.control = Control{};
  const RowPlaces both(look, barred, 100);
  EXPECT_EQ(both.knobTop, both.barTop + look.barHeight + look.aboveKnob);
  EXPECT_EQ(both.knobTop + look.knobHeight, both.contentTop + both.contentHeight);
}

TEST(PageParts, CentersASwitchOnItsLineWithTheKnobAtTheRightIfOnAndAtTheLeftIfOff) {
  for (const std::int32_t text : {12, 24, 31, 45, 90}) {
    const PageLook look = LookWith(text, text + 6);
    const SwitchPlaces on(look, true, 300, 50);
    const SwitchPlaces off(look, false, 300, 50);
    for (const SwitchPlaces& places : {on, off}) {
      EXPECT_EQ(places.track.left + places.track.width, 300) << text;
      EXPECT_EQ(places.track.width, look.switchWidth) << text;
      EXPECT_EQ(places.touchLeft, places.track.left - text) << text;
      // The space above the track equals the space below it, or is a pixel less.
      const std::int32_t above = places.track.top - 50;
      const std::int32_t below = 50 + text - (places.track.top + places.track.height);
      EXPECT_GT(above, 0) << text;
      EXPECT_TRUE(below == above || below == above + 1) << text;
      // The knob is a square, centered between the top and the bottom of the track.
      EXPECT_EQ(places.knob.width, places.knob.height) << text;
      EXPECT_EQ(places.knob.top - places.track.top, look.aroundKnob) << text;
      EXPECT_EQ(places.knob.height + (2 * look.aroundKnob), places.track.height) << text;
    }
    EXPECT_EQ(on.track.left + on.track.width - (on.knob.left + on.knob.width), look.aroundKnob) << text;
    EXPECT_EQ(off.knob.left - off.track.left, look.aroundKnob) << text;
    EXPECT_GT(on.knob.left, off.knob.left + off.knob.width) << "the two positions of the knob do not overlap, " << text;
  }
}

TEST(PageParts, KeepsTheHeightOfARowThatHasASwitch) {
  const PageLook look = LookWith(24, 30);
  for (const bool touch : {false, true}) {
    EXPECT_EQ(RowPlaces(look, {.label = "a", .switchOn = true, .touch = touch}, 0).Height(),
              RowPlaces(look, {.label = "a", .touch = touch}, 0).Height());
  }
}

TEST(PageParts, HasRoomForAPictureAsHighAsARowsContentAndTwoThirdsAsWide) {
  const PageLook look = LookWith(24, 30);
  PageRow row{.label = "a", .lines = 3, .bar = true};
  const RowPictureSize room = PicturePlaces::RoomIn(look, row);
  EXPECT_EQ(room.height, RowPlaces(look, row, 0).contentHeight);
  EXPECT_EQ(room.width, room.height * 2 / 3);
  row.picture = RowPicture{.at = 0, .size = {.width = 10, .height = 20}};
  EXPECT_EQ(PicturePlaces::RoomIn(look, row), room);
  EXPECT_EQ(RowPlaces(look, row, 0).contentHeight, room.height);
  // GlyphPanel::PlaceBitmap() accepts at most 255 pixels on a side.
  EXPECT_EQ(PicturePlaces::RoomIn(LookWith(120, 130), row), (RowPictureSize{.width = 170, .height = 255}));
}

TEST(PageParts, PutsAPictureInTheMiddleOfItsRoomAndTheTextBesideTheRoom) {
  const PageLook look = LookWith(24, 30);
  PageRow row{.label = "a", .lines = 3};
  const RowPictureSize room = PicturePlaces::RoomIn(look, row);
  const auto same = [](const GlyphPanel::Area& a, const GlyphPanel::Area& b) {
    return a.left == b.left && a.top == b.top && a.width == b.width && a.height == b.height;
  };
  row.picture = RowPicture{};
  const PicturePlaces frame(look, row, 16, 50);
  EXPECT_TRUE(same(frame.room, {.left = 16, .top = 50, .width = room.width, .height = room.height}));
  EXPECT_TRUE(same(frame.picture, frame.room));
  EXPECT_EQ(frame.textLeft, 16 + room.width + 12);
  row.picture->size = {.width = static_cast<std::uint8_t>(room.width - 8),
                       .height = static_cast<std::uint8_t>(room.height - 20)};
  const PicturePlaces picture(look, row, 16, 50);
  EXPECT_TRUE(same(picture.room, frame.room));
  EXPECT_TRUE(same(picture.picture, {.left = 20, .top = 60, .width = room.width - 8, .height = room.height - 20}));
  EXPECT_EQ(picture.textLeft, frame.textLeft);
}

TEST(PageParts, DividesABarAtItsPercentage) {
  const PageLook look = LookWith(24, 30);
  const ScreenText::Room across{.left = 20, .right = 220};
  for (const auto& [percent, black] : {std::pair{0, 0}, {1, 2}, {42, 84}, {100, 200}, {255, 200}}) {
    const BarPlaces bar(look, static_cast<std::uint8_t>(percent), across, 50);
    EXPECT_EQ(bar.filled.left, 20);
    EXPECT_EQ(bar.filled.width, black) << percent;
    EXPECT_EQ(bar.rest.left, 20 + black) << percent;
    EXPECT_EQ(bar.rest.width, 200 - black) << percent;
    for (const auto& part : {bar.filled, bar.rest}) {
      EXPECT_EQ(part.top, 50);
      EXPECT_EQ(part.height, look.barHeight);
    }
  }
}

TEST(PageParts, LeavesOutASlidersButtonsWhereItsTrackWouldBeTooShort) {
  const PageLook look = LookWith(24, 30);
  const Control control{.value = 5, .most = 10};
  // Two boxes of 32 pixels, two gaps of 12, and a track of 24 need 112 pixels.
  const SliderPlaces fits(look, control, {.left = 20, .right = 132}, 50, true);
  ASSERT_TRUE(fits.hasSteps);
  EXPECT_EQ(fits.minus.left, 20);
  EXPECT_EQ(fits.track.left, 64);
  EXPECT_EQ(fits.track.width, 24);
  EXPECT_EQ(fits.plus.left, 100);
  EXPECT_EQ(fits.plus.width, 32);
  EXPECT_GT(fits.stepReach, 0);
  const SliderPlaces narrow(look, control, {.left = 20, .right = 131}, 50, true);
  EXPECT_FALSE(narrow.hasSteps);
  EXPECT_EQ(narrow.track.left, 20);
  EXPECT_EQ(narrow.track.width, 111);
  EXPECT_EQ(narrow.stepReach, 0);
  // `steps` is false.
  EXPECT_FALSE(SliderPlaces(look, control, {.left = 20, .right = 380}, 50, false).hasSteps);
}

TEST(PageParts, KeepsASlidersKnobWithinItsTrackFromOneEndToTheOther) {
  const PageLook look = LookWith(24, 30);
  const ScreenText::Room across{.left = 20, .right = 380};
  const SliderPlaces least(look, {.value = 0, .most = 10}, across, 50, false);
  EXPECT_EQ(least.knob.left, 20);
  EXPECT_EQ(least.knob.left + look.knobHalf, least.from);
  const SliderPlaces most(look, {.value = 10, .most = 10}, across, 50, false);
  EXPECT_EQ(most.knob.left + most.knob.width, 380);
  EXPECT_EQ(most.knob.left + look.knobHalf, most.to);
  EXPECT_EQ(most.filled.left + most.filled.width, most.to);
  // A value above the largest, and a control without a range.
  EXPECT_EQ(SliderPlaces(look, {.value = 99, .most = 10}, across, 50, false).knob.left, most.knob.left);
  EXPECT_EQ(SliderPlaces(look, {.value = 0, .most = 0}, across, 50, false).knob.left, least.knob.left);
  // A control with only two values.
  EXPECT_EQ(SliderPlaces(look, {.value = 1, .most = 1}, across, 50, false).knob.left, most.knob.left);
  // A room that is narrower than the knob.
  const SliderPlaces tiny(look, {.value = 1, .most = 1}, {.left = 20, .right = 25}, 50, false);
  EXPECT_EQ(tiny.to, tiny.from + 1);
}

TEST(PageParts, MakesAFootHigherForAFingerAndEndsItWhereItIsTold) {
  const PageLook look = LookWith(24, 30);
  const FootPlaces buttons(look, 500, false);
  EXPECT_EQ(buttons.textTop - buttons.top, look.thin + look.footPad);
  EXPECT_EQ(buttons.textTop + look.text + look.footPad, 500);
  const FootPlaces touch(look, 500, true);
  EXPECT_LT(touch.top, buttons.top);
  EXPECT_EQ(touch.textTop - touch.top, look.thin + look.touchFootPad);
  EXPECT_EQ(touch.textTop + look.text + look.touchFootPad, 500);
}

TEST(PageParts, EndsTheHintsAtThePagesFoot) {
  const PageLook look = LookWith(24, 30);
  const HintPlaces hints(look);
  EXPECT_EQ(hints.textTop - hints.top, look.thick + look.hintPad);
  EXPECT_EQ(hints.textTop + look.text + look.hintPad, look.height);
}

TEST(PageParts, OffersPreviousAndNextOnlyToAFingerAndOnlyWhereThereIsAPage) {
  const PageFoot first{.number = 0, .pages = 3, .touch = true};
  EXPECT_FALSE(first.HasEarlier());
  EXPECT_TRUE(first.HasLater());
  const PageFoot last{.number = 2, .pages = 3, .touch = true};
  EXPECT_TRUE(last.HasEarlier());
  EXPECT_FALSE(last.HasLater());
  const PageFoot buttons{.number = 1, .pages = 3, .touch = false};
  EXPECT_FALSE(buttons.HasEarlier());
  EXPECT_FALSE(buttons.HasLater());
}

}  // namespace
