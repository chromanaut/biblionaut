#include "ui/controls.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <optional>

#include "core/input.h"
#include "ui/actions.h"
#include "ui/part_spots.h"

namespace {

using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::ui::Action;
using bn::ui::Control;
using bn::ui::ControlPage;
using bn::ui::PartSpots;
using Result = ControlPage::Result;

// A page 400 pixels wide. It has Back in a title bar that ends at 50, and two
// rows, from 50 to 150 and from 150 to 250. Each row has a track from 100 to
// 300.
PartSpots TwoRows() {
  PartSpots spots;
  EXPECT_TRUE(spots.Add({.part = PartSpots::Part::kBack, .left = 200, .right = 400, .bottom = 50}));
  spots.rows[0] = {.top = 50, .bottom = 150, .from = 100, .to = 300};
  spots.rows[1] = {.top = 150, .bottom = 250, .from = 100, .to = 300};
  spots.count = 2;
  return spots;
}

InputEvent Finger(InputEventKind kind) { return {.kind = kind}; }

TEST(PartSpots, FindsAnAreaUpToItsEdgesAndNoFurther) {
  const PartSpots spots = TwoRows();
  EXPECT_EQ(spots.At(200, 0).part, PartSpots::Part::kBack);
  EXPECT_EQ(spots.At(399, 49).part, PartSpots::Part::kBack);
  EXPECT_EQ(spots.At(199, 10).part, PartSpots::Part::kNothing);
  EXPECT_EQ(spots.At(400, 10).part, PartSpots::Part::kNothing);
  EXPECT_EQ(spots.At(300, 50).part, PartSpots::Part::kRow);
  EXPECT_TRUE(spots.Has(PartSpots::Part::kBack));
  EXPECT_FALSE(spots.Has(PartSpots::Part::kEarlier));
  EXPECT_FALSE(PartSpots{}.Has(PartSpots::Part::kBack));
}

TEST(PartSpots, FindsTheRowAFingerIsOnAnywhereAcrossIt) {
  const PartSpots spots = TwoRows();
  EXPECT_EQ(spots.RowAt(49), std::nullopt);
  EXPECT_EQ(spots.RowAt(50), std::optional<std::size_t>(0));
  EXPECT_EQ(spots.RowAt(149), std::optional<std::size_t>(0));
  EXPECT_EQ(spots.RowAt(150), std::optional<std::size_t>(1));
  EXPECT_EQ(spots.RowAt(250), std::nullopt);
}

TEST(PartSpots, FindsAnAreaBeforeTheRowUnderItAndSaysWhichOneItIs) {
  PartSpots spots = TwoRows();
  EXPECT_EQ(spots.At(10, 245).part, PartSpots::Part::kRow);
  EXPECT_EQ(spots.At(10, 245).which, 1U);
  EXPECT_TRUE(
      spots.Add({.part = PartSpots::Part::kDetail, .which = 7, .left = 200, .top = 240, .right = 400, .bottom = 260}));
  EXPECT_EQ(spots.At(200, 240).part, PartSpots::Part::kDetail);
  EXPECT_EQ(spots.At(200, 240).which, 7U);
  EXPECT_EQ(spots.At(200, 239).part, PartSpots::Part::kRow);
  EXPECT_EQ(spots.At(199, 245).part, PartSpots::Part::kRow);
}

TEST(PartSpots, KeepsNoMoreAreasThanItHasRoomFor) {
  PartSpots spots;
  for (std::size_t area = 0; area < PartSpots::kMostAreas; ++area) {
    EXPECT_TRUE(spots.Add({.part = PartSpots::Part::kTab, .right = 10, .bottom = 10}));
  }
  EXPECT_FALSE(spots.Add({.part = PartSpots::Part::kBack, .left = 20, .right = 30, .bottom = 10}));
  EXPECT_FALSE(spots.Has(PartSpots::Part::kBack));
  EXPECT_EQ(spots.At(25, 5).part, PartSpots::Part::kNothing);
}

TEST(PartSpots, KeepsAFingerAtThePagesFarEdgeOnItsLastPixel) {
  const auto middle = bn::ui::PixelUnder(500, 250, 480, 800);
  EXPECT_EQ(middle.x, 240);
  EXPECT_EQ(middle.y, 200);
  // A panel whose coordinates run backward reports its first pixel as 1000.
  const auto corner = bn::ui::PixelUnder(1000, 1000, 480, 800);
  EXPECT_EQ(corner.x, 479);
  EXPECT_EQ(corner.y, 799);
  // The page has no size before the first drawing.
  const auto none = bn::ui::PixelUnder(1000, 1000, 0, 0);
  EXPECT_EQ(none.x, 0);
  EXPECT_EQ(none.y, 0);
}

TEST(PartSpots, ReadsTheNearestValueAlongATrackAndItsEndsBeyondIt) {
  const PartSpots spots = TwoRows();
  EXPECT_EQ(spots.ValueAt(0, 100, 10), 0);
  EXPECT_EQ(spots.ValueAt(0, 0, 10), 0);
  EXPECT_EQ(spots.ValueAt(0, 300, 10), 10);
  EXPECT_EQ(spots.ValueAt(0, 399, 10), 10);
  // Two values are 20 pixels apart. 109 is nearer to the value 0, and 110, in
  // the middle, rounds up to 1.
  EXPECT_EQ(spots.ValueAt(0, 109, 10), 0);
  EXPECT_EQ(spots.ValueAt(0, 110, 10), 1);
  EXPECT_EQ(spots.ValueAt(1, 200, 100), 50);
  // The page has no third row.
  EXPECT_EQ(spots.ValueAt(2, 300, 10), 0);
}

TEST(ControlPage, MarksTheRowAboveOrBelowAndChangesTheMarkedOneByItsStepWithinItsEnds) {
  std::array<Control, 2> sliders{Control{.value = 50, .most = 100, .step = 5},
                                 Control{.value = 1, .most = 3, .step = 1}};
  ControlPage page(sliders);
  EXPECT_EQ(page.Mark(), 0U);
  EXPECT_EQ(page.Act(Action::kNextChapter), Result::kChanged);  // Right.
  EXPECT_EQ(sliders[0].value, 55);
  EXPECT_EQ(page.Act(Action::kPreviousChapter), Result::kChanged);  // Left.
  EXPECT_EQ(page.Act(Action::kPreviousChapter), Result::kChanged);
  EXPECT_EQ(sliders[0].value, 45);
  // Down, Up, and Confirm move the mark around the page, and change no value.
  EXPECT_EQ(page.Act(Action::kNext), Result::kMarked);
  EXPECT_EQ(page.Mark(), 1U);
  EXPECT_EQ(page.Act(Action::kNext), Result::kMarked);
  EXPECT_EQ(page.Mark(), 0U);
  EXPECT_EQ(page.Act(Action::kPrevious), Result::kMarked);
  EXPECT_EQ(page.Mark(), 1U);
  EXPECT_EQ(page.Act(Action::kSelect), Result::kMarked);
  EXPECT_EQ(page.Mark(), 0U);
  EXPECT_EQ(sliders[0].value, 45);
  EXPECT_EQ(sliders[1].value, 1);
  EXPECT_EQ(page.Act(Action::kSelect), Result::kMarked);
  EXPECT_EQ(page.Act(Action::kPreviousChapter), Result::kChanged);
  EXPECT_EQ(page.Act(Action::kPreviousChapter), Result::kNothing);  // At 0.
  for (int press = 0; press < 5; ++press) {
    static_cast<void>(page.Act(Action::kNextChapter));
  }
  EXPECT_EQ(sliders[1].value, 3);
  EXPECT_EQ(sliders[0].value, 45);
  EXPECT_EQ(page.Act(Action::kNone), Result::kNothing);
  // Only a list has pages to skip.
  EXPECT_EQ(page.Act(Action::kSkipBack), Result::kNothing);
  EXPECT_EQ(sliders[1].value, 3);
  EXPECT_EQ(page.Act(Action::kBack), Result::kLeft);
  EXPECT_EQ(page.Act(Action::kMenu), Result::kLeft);
}

TEST(ControlPage, RaisesAndLowersASingleControlWithUpAndDownToo) {
  std::array<Control, 1> sliders{Control{.value = 92, .most = 100, .step = 5}};
  ControlPage page(sliders);
  EXPECT_EQ(page.Act(Action::kNext), Result::kChanged);      // Down.
  EXPECT_EQ(page.Act(Action::kPrevious), Result::kChanged);  // Up.
  EXPECT_EQ(sliders[0].value, 92);
  EXPECT_EQ(page.Act(Action::kPrevious), Result::kChanged);
  // The step is larger than the distance to the end.
  EXPECT_EQ(page.Act(Action::kPrevious), Result::kChanged);
  EXPECT_EQ(sliders[0].value, 100);
  EXPECT_EQ(page.Act(Action::kPrevious), Result::kNothing);
  // The page has no other control to mark.
  EXPECT_EQ(page.Act(Action::kSelect), Result::kNothing);
}

TEST(ControlPage, GoesAroundAnOptionsChoicesAndChoosesTheNextWhereAFingerLands) {
  std::array<Control, 2> controls{Control{.value = 5, .most = 10},
                                  Control{.value = 0, .most = 2, .kind = Control::Kind::kOption}};
  ControlPage page(controls);
  EXPECT_EQ(page.Act(Action::kNext), Result::kMarked);
  EXPECT_EQ(page.Act(Action::kPreviousChapter), Result::kChanged);
  EXPECT_EQ(controls[1].value, 2);
  EXPECT_EQ(page.Act(Action::kNextChapter), Result::kChanged);
  EXPECT_EQ(controls[1].value, 0);
  EXPECT_EQ(page.Act(Action::kNextChapter), Result::kChanged);
  EXPECT_EQ(controls[1].value, 1);
  // A finger that lands anywhere in the option's row selects the next choice.
  // Its moves and its lift change nothing.
  EXPECT_EQ(page.Act(Action::kPrevious), Result::kMarked);
  const PartSpots spots = TwoRows();
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 20, 200, spots), Result::kChanged);
  EXPECT_EQ(page.Mark(), 1U);
  EXPECT_EQ(page.Held(), std::nullopt);
  EXPECT_EQ(controls[1].value, 2);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchMove), 300, 200, spots), Result::kNothing);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchLift), 300, 200, spots), Result::kNothing);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 390, 200, spots), Result::kChanged);
  EXPECT_EQ(controls[1].value, 0);
  controls[1].most = 0;
  EXPECT_EQ(page.Act(Action::kNextChapter), Result::kNothing);
  EXPECT_EQ(page.Act(Action::kPreviousChapter), Result::kNothing);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 390, 200, spots), Result::kNothing);
}

TEST(ControlPage, ChangesTheMarkedControlWithEveryButtonIfOnlyAFingerMovesTheMark) {
  std::array<Control, 2> controls{Control{.value = 92, .most = 100, .step = 5},
                                  Control{.value = 2, .most = 2, .kind = Control::Kind::kOption}};
  ControlPage page(controls, ControlPage::MarkedBy::kFinger);
  EXPECT_EQ(page.Act(Action::kNext), Result::kChanged);
  EXPECT_EQ(controls[0].value, 87);
  EXPECT_EQ(page.Act(Action::kPrevious), Result::kChanged);
  EXPECT_EQ(controls[0].value, 92);
  EXPECT_EQ(page.Act(Action::kPreviousChapter), Result::kChanged);
  EXPECT_EQ(controls[0].value, 87);
  EXPECT_EQ(page.Act(Action::kNextChapter), Result::kChanged);
  EXPECT_EQ(page.Act(Action::kPrevious), Result::kChanged);
  EXPECT_EQ(page.Act(Action::kPrevious), Result::kChanged);
  EXPECT_EQ(controls[0].value, 100);
  EXPECT_EQ(page.Act(Action::kPrevious), Result::kNothing) << "a slider stops at its end";
  // Select sets the slider to 0 after its maximum, because the device may have
  // no button to lower it.
  EXPECT_EQ(page.Act(Action::kSelect), Result::kChanged);
  EXPECT_EQ(controls[0].value, 0);
  EXPECT_EQ(page.Mark(), 0U);
  // A finger marks the other control.
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 200, 200, TwoRows()), Result::kChanged);
  EXPECT_EQ(page.Mark(), 1U);
  EXPECT_EQ(controls[1].value, 0);
  EXPECT_EQ(page.Act(Action::kPrevious), Result::kChanged);
  EXPECT_EQ(controls[1].value, 1);
  EXPECT_EQ(page.Act(Action::kNext), Result::kChanged);
  EXPECT_EQ(page.Act(Action::kNext), Result::kChanged);
  EXPECT_EQ(controls[1].value, 2) << "an option wraps around";
  EXPECT_EQ(page.Act(Action::kSelect), Result::kChanged);
  EXPECT_EQ(controls[1].value, 0);
}

TEST(ControlPage, SliderButtonsStepByOneOncePerTouchAndStopAtTheEnds) {
  std::array<Control, 2> sliders{Control{.value = 50}, Control{.most = 2, .step = 5}};
  ControlPage page(sliders);
  PartSpots spots = TwoRows();
  spots.rows[1].buttonGap = 10;
  const auto tap = [&](int x) { return page.Finger(Finger(InputEventKind::kTouch), x, 200, spots); };
  EXPECT_EQ(tap(89), Result::kMarked);
  EXPECT_EQ(page.Mark(), 1U);
  EXPECT_EQ(tap(89), Result::kNothing);
  EXPECT_EQ(tap(311), Result::kChanged);
  EXPECT_EQ(sliders[1].value, 1);
  EXPECT_FALSE(page.Held());
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchMove), 0, 100, spots), Result::kNothing);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchLift), 0, 100, spots), Result::kNothing);
  EXPECT_EQ(sliders[1].value, 1);
  EXPECT_EQ(tap(399), Result::kChanged);
  EXPECT_EQ(tap(399), Result::kNothing);
  EXPECT_EQ(sliders[1].value, 2);
  EXPECT_EQ(tap(0), Result::kChanged);
  EXPECT_EQ(sliders[1].value, 1);
  EXPECT_EQ(sliders[0].value, 50);

  // At either end of the track, the finger is on the track. It can drag across
  // a button.
  EXPECT_EQ(tap(90), Result::kChanged);
  EXPECT_TRUE(page.Held());
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchLift), 399, 200, spots), Result::kChanged);
  EXPECT_EQ(sliders[1].value, 2);
  EXPECT_EQ(tap(310), Result::kNothing);
  EXPECT_TRUE(page.Held());
}

TEST(ControlPage, CancellingADragReleasesTheSliderAtItsLastValue) {
  std::array<Control, 2> sliders{Control{.most = 10}, Control{.most = 10}};
  ControlPage page(sliders);
  const PartSpots spots = TwoRows();
  ASSERT_EQ(page.Finger(Finger(InputEventKind::kTouch), 150, 200, spots), Result::kChanged);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchCancel), 390, 200, spots), Result::kNothing);
  EXPECT_FALSE(page.Held());
  EXPECT_EQ(sliders[1].value, 3);
}

TEST(ControlPage, AFingerSetsTheSliderItLandsOnAndFollowsItUntilItLifts) {
  std::array<Control, 2> sliders{Control{.value = 0, .most = 10, .step = 1},
                                 Control{.value = 5, .most = 10, .step = 1}};
  ControlPage page(sliders);
  const PartSpots spots = TwoRows();
  // The finger lands a quarter of the way along the second slider's track.
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 150, 200, spots), Result::kChanged);
  EXPECT_EQ(page.Mark(), 1U);
  EXPECT_EQ(page.Held(), std::optional<std::size_t>(1));
  EXPECT_EQ(sliders[1].value, 3);
  // The finger leaves the row, and passes the end of the track.
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchMove), 250, 100, spots), Result::kChanged);
  EXPECT_EQ(sliders[1].value, 8);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchMove), 390, 400, spots), Result::kChanged);
  EXPECT_EQ(sliders[1].value, 10);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchMove), 395, 400, spots), Result::kNothing);
  EXPECT_EQ(sliders[0].value, 0);
  // The finger has moved back, and lifts there.
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchLift), 270, 0, spots), Result::kChanged);
  EXPECT_EQ(sliders[1].value, 10 - 1);
  EXPECT_EQ(page.Held(), std::nullopt);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchMove), 100, 100, spots), Result::kNothing);
  EXPECT_EQ(sliders[0].value, 0);
}

TEST(ControlPage, AFingerOnTheSliderAlreadyAtItsPlaceMarksItAndChangesNothing) {
  std::array<Control, 2> sliders{Control{.value = 0, .most = 10, .step = 1},
                                 Control{.value = 5, .most = 10, .step = 1}};
  ControlPage page(sliders);
  const PartSpots spots = TwoRows();
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 200, 200, spots), Result::kMarked);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchLift), 200, 200, spots), Result::kNothing);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 200, 200, spots), Result::kNothing);
}

TEST(ControlPage, AFingerOnBackLeavesThePageAndOneElsewhereDoesNothing) {
  std::array<Control, 1> sliders{Control{.value = 5, .most = 10, .step = 1}};
  ControlPage page(sliders);
  PartSpots spots = TwoRows();
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 300, 20, spots), Result::kLeft);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchLift), 300, 20, spots), Result::kNothing);
  // The left half of the title bar, and below the rows.
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 100, 20, spots), Result::kNothing);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 300, 300, spots), Result::kNothing);
  // The second row, for which the page has no control.
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 300, 200, spots), Result::kNothing);
  EXPECT_EQ(page.Held(), std::nullopt);
  // A title bar without Back.
  spots.areaCount = 0;
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 300, 20, spots), Result::kNothing);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kPress), 300, 100, spots), Result::kNothing);
  EXPECT_EQ(sliders[0].value, 5);
}

TEST(ControlPage, UsesAtMostItsMostControls) {
  std::array<Control, ControlPage::kMostControls + 2> sliders{};
  const ControlPage page(sliders);
  EXPECT_EQ(page.Controls().size(), ControlPage::kMostControls);
}

}  // namespace
