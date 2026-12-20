#include "reader/controls.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <optional>

#include "core/input.h"
#include "reader/actions.h"
#include "reader/row_spots.h"

namespace {

using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::reader::Action;
using bn::reader::Control;
using bn::reader::ControlPage;
using bn::reader::RowSpots;
using Result = ControlPage::Result;

// A page 400 pixels wide with Back, its title bar down to 50, and two rows:
// the first from 50 to 150, the second from 150 to 250, each with a track
// from 100 to 300.
RowSpots TwoRows() {
  RowSpots spots;
  spots.width = 400;
  spots.back = true;
  spots.barBottom = 50;
  spots.rows[0] = {.top = 50, .bottom = 150, .from = 100, .to = 300};
  spots.rows[1] = {.top = 150, .bottom = 250, .from = 100, .to = 300};
  spots.count = 2;
  return spots;
}

InputEvent Finger(InputEventKind kind) { return {.kind = kind}; }

TEST(RowSpots, FindsBackOnTheRightHalfOfTheTitleBar) {
  RowSpots spots = TwoRows();
  EXPECT_EQ(spots.At(200, 0).part, RowSpots::Part::kBack);
  EXPECT_EQ(spots.At(399, 49).part, RowSpots::Part::kBack);
  EXPECT_NE(spots.At(199, 10).part, RowSpots::Part::kBack);
  EXPECT_NE(spots.At(300, 50).part, RowSpots::Part::kBack);
  spots.back = false;
  EXPECT_NE(spots.At(300, 10).part, RowSpots::Part::kBack);
}

TEST(RowSpots, FindsTheRowAFingerIsOnAnywhereAcrossIt) {
  const RowSpots spots = TwoRows();
  EXPECT_EQ(spots.RowAt(49), std::nullopt);
  EXPECT_EQ(spots.RowAt(50), std::optional<std::size_t>(0));
  EXPECT_EQ(spots.RowAt(149), std::optional<std::size_t>(0));
  EXPECT_EQ(spots.RowAt(150), std::optional<std::size_t>(1));
  EXPECT_EQ(spots.RowAt(250), std::nullopt);
}

TEST(RowSpots, FindsTheHalfOfTheFootThatHasPreviousOrNext) {
  RowSpots spots = TwoRows();
  spots.footTop = 240;
  // With neither, the rows reach as far down as they go.
  EXPECT_EQ(spots.At(10, 245).part, RowSpots::Part::kRow);
  EXPECT_EQ(spots.At(10, 245).row, 1U);
  spots.later = true;
  EXPECT_EQ(spots.At(200, 240).part, RowSpots::Part::kLater);
  EXPECT_EQ(spots.At(199, 240).part, RowSpots::Part::kNothing);
  spots.earlier = true;
  EXPECT_EQ(spots.At(199, 600).part, RowSpots::Part::kEarlier);
  EXPECT_EQ(spots.At(199, 239).part, RowSpots::Part::kRow);
}

TEST(RowSpots, ReadsTheNearestValueAlongATrackAndItsEndsBeyondIt) {
  const RowSpots spots = TwoRows();
  EXPECT_EQ(spots.ValueAt(0, 100, 10), 0);
  EXPECT_EQ(spots.ValueAt(0, 0, 10), 0);
  EXPECT_EQ(spots.ValueAt(0, 300, 10), 10);
  EXPECT_EQ(spots.ValueAt(0, 399, 10), 10);
  // A step of 10 is 20 pixels: 109 is nearer 0, 110 nearer 1.
  EXPECT_EQ(spots.ValueAt(0, 109, 10), 0);
  EXPECT_EQ(spots.ValueAt(0, 110, 10), 1);
  EXPECT_EQ(spots.ValueAt(1, 200, 100), 50);
  // A slider the page did not draw has no track.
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
  // Down, up and select mark another, around the page, and change nothing.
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
  // The buttons act on the marked one, up to its ends.
  EXPECT_EQ(page.Act(Action::kSelect), Result::kMarked);
  EXPECT_EQ(page.Act(Action::kPreviousChapter), Result::kChanged);
  EXPECT_EQ(page.Act(Action::kPreviousChapter), Result::kNothing);  // At 0.
  for (int press = 0; press < 5; ++press) {
    static_cast<void>(page.Act(Action::kNextChapter));
  }
  EXPECT_EQ(sliders[1].value, 3);
  EXPECT_EQ(sliders[0].value, 45);
  EXPECT_EQ(page.Act(Action::kNone), Result::kNothing);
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
  // A step past an end stops at it.
  EXPECT_EQ(page.Act(Action::kPrevious), Result::kChanged);
  EXPECT_EQ(sliders[0].value, 100);
  EXPECT_EQ(page.Act(Action::kPrevious), Result::kNothing);
  // It has no other to mark.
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
  // A finger anywhere on its row goes one on, and its moves and its lift do
  // nothing more.
  EXPECT_EQ(page.Act(Action::kPrevious), Result::kMarked);
  const RowSpots spots = TwoRows();
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 20, 200, spots), Result::kChanged);
  EXPECT_EQ(page.Mark(), 1U);
  EXPECT_EQ(page.Held(), std::nullopt);
  EXPECT_EQ(controls[1].value, 2);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchMove), 300, 200, spots), Result::kNothing);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchLift), 300, 200, spots), Result::kNothing);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 390, 200, spots), Result::kChanged);
  EXPECT_EQ(controls[1].value, 0);
  // An option with a single choice has no other.
  controls[1].most = 0;
  EXPECT_EQ(page.Act(Action::kNextChapter), Result::kNothing);
  EXPECT_EQ(page.Act(Action::kPreviousChapter), Result::kNothing);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 390, 200, spots), Result::kNothing);
}

TEST(ControlPage, ChangesTheMarkedControlAtSelectWhereItIsAskedToAroundItsEnds) {
  std::array<Control, 2> controls{Control{.value = 92, .most = 100, .step = 5},
                                  Control{.value = 2, .most = 2, .kind = Control::Kind::kOption}};
  ControlPage page(controls, ControlPage::Select::kChange);
  EXPECT_EQ(page.Act(Action::kSelect), Result::kChanged);
  EXPECT_EQ(page.Act(Action::kSelect), Result::kChanged);
  EXPECT_EQ(controls[0].value, 100);
  // A slider too begins again, since the device may have no button to lower it.
  EXPECT_EQ(page.Act(Action::kSelect), Result::kChanged);
  EXPECT_EQ(controls[0].value, 0);
  EXPECT_EQ(page.Mark(), 0U);
  EXPECT_EQ(page.Act(Action::kNext), Result::kMarked);
  EXPECT_EQ(page.Act(Action::kSelect), Result::kChanged);
  EXPECT_EQ(controls[1].value, 0);
}

TEST(ControlPage, SliderButtonsStepByOneOncePerTouchAndStopAtTheEnds) {
  std::array<Control, 2> sliders{Control{.value = 50}, Control{.most = 2, .step = 5}};
  ControlPage page(sliders);
  RowSpots spots = TwoRows();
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

  // The track still owns both endpoints and a drag across a button.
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
  const RowSpots spots = TwoRows();
  ASSERT_EQ(page.Finger(Finger(InputEventKind::kTouch), 150, 200, spots), Result::kChanged);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchCancel), 390, 200, spots), Result::kNothing);
  EXPECT_FALSE(page.Held());
  EXPECT_EQ(sliders[1].value, 3);
}

TEST(ControlPage, AFingerSetsTheSliderItLandsOnAndFollowsItUntilItLifts) {
  std::array<Control, 2> sliders{Control{.value = 0, .most = 10, .step = 1},
                                 Control{.value = 5, .most = 10, .step = 1}};
  ControlPage page(sliders);
  const RowSpots spots = TwoRows();
  // It lands on the second row, a quarter of the way along: that slider is
  // marked, held and set there.
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 150, 200, spots), Result::kChanged);
  EXPECT_EQ(page.Mark(), 1U);
  EXPECT_EQ(page.Held(), std::optional<std::size_t>(1));
  EXPECT_EQ(sliders[1].value, 3);
  // It slides off the row, and past the track's end: the slider follows.
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchMove), 250, 100, spots), Result::kChanged);
  EXPECT_EQ(sliders[1].value, 8);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchMove), 390, 400, spots), Result::kChanged);
  EXPECT_EQ(sliders[1].value, 10);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchMove), 395, 400, spots), Result::kNothing);
  EXPECT_EQ(sliders[0].value, 0);
  // It lifts where it slid back to.
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchLift), 270, 0, spots), Result::kChanged);
  EXPECT_EQ(sliders[1].value, 10 - 1);
  EXPECT_EQ(page.Held(), std::nullopt);
  // A move with no finger holding a slider moves nothing.
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchMove), 100, 100, spots), Result::kNothing);
  EXPECT_EQ(sliders[0].value, 0);
}

TEST(ControlPage, AFingerOnTheSliderAlreadyAtItsPlaceMarksItAndChangesNothing) {
  std::array<Control, 2> sliders{Control{.value = 0, .most = 10, .step = 1},
                                 Control{.value = 5, .most = 10, .step = 1}};
  ControlPage page(sliders);
  const RowSpots spots = TwoRows();
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 200, 200, spots), Result::kMarked);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchLift), 200, 200, spots), Result::kNothing);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 200, 200, spots), Result::kNothing);
}

TEST(ControlPage, AFingerOnBackLeavesThePageAndOneElsewhereDoesNothing) {
  std::array<Control, 1> sliders{Control{.value = 5, .most = 10, .step = 1}};
  ControlPage page(sliders);
  RowSpots spots = TwoRows();
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 300, 20, spots), Result::kLeft);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouchLift), 300, 20, spots), Result::kNothing);
  // The left half of the bar, and below the rows.
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 100, 20, spots), Result::kNothing);
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 300, 300, spots), Result::kNothing);
  // The second row, which has no slider on this page.
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 300, 200, spots), Result::kNothing);
  EXPECT_EQ(page.Held(), std::nullopt);
  // Without Back, the bar is nothing.
  spots.back = false;
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kTouch), 300, 20, spots), Result::kNothing);
  // A button's event is not a finger's.
  EXPECT_EQ(page.Finger(Finger(InputEventKind::kPress), 300, 100, spots), Result::kNothing);
  EXPECT_EQ(sliders[0].value, 5);
}

TEST(ControlPage, UsesAtMostItsMostControls) {
  std::array<Control, ControlPage::kMostControls + 2> sliders{};
  const ControlPage page(sliders);
  EXPECT_EQ(page.Controls().size(), ControlPage::kMostControls);
}

}  // namespace
