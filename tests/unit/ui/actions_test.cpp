#include "ui/actions.h"

#include <gtest/gtest.h>

#include <string>

#include "core/input.h"

namespace {

using bn::core::Button;
using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::ui::Action;
using bn::ui::ActionOf;
using bn::ui::HoldActionOf;

InputEvent Event(Button button, InputEventKind kind) { return {.timeUs = 0, .button = button, .kind = kind}; }

TEST(Actions, MapThePressOfEachX4ButtonToItsAction) {
  EXPECT_EQ(ActionOf(Event(Button::kDown, InputEventKind::kPress)), Action::kNext);
  EXPECT_EQ(ActionOf(Event(Button::kUp, InputEventKind::kPress)), Action::kPrevious);
  EXPECT_EQ(ActionOf(Event(Button::kRight, InputEventKind::kPress)), Action::kNextChapter);
  EXPECT_EQ(ActionOf(Event(Button::kLeft, InputEventKind::kPress)), Action::kPreviousChapter);
  EXPECT_EQ(ActionOf(Event(Button::kConfirm, InputEventKind::kPress)), Action::kSelect);
  EXPECT_EQ(ActionOf(Event(Button::kBack, InputEventKind::kPress)), Action::kBack);
  // The application handles the Power button.
  EXPECT_EQ(ActionOf(Event(Button::kPower, InputEventKind::kPress)), Action::kNone);
}

TEST(Actions, MapAReleasedOrHeldButtonToNoAction) {
  for (const InputEventKind kind : {InputEventKind::kRelease, InputEventKind::kHold}) {
    for (const Button button : {Button::kDown, Button::kUp, Button::kConfirm, Button::kBack}) {
      EXPECT_EQ(ActionOf(Event(button, kind)), Action::kNone);
    }
  }
}

TEST(Actions, MapAHeldButtonToASkipInTheDirectionOfItsPress) {
  using enum InputEventKind;
  for (const Button button : {Button::kRight, Button::kDown}) {
    EXPECT_EQ(HoldActionOf(Event(button, kHold)), Action::kSkipAhead);
  }
  for (const Button button : {Button::kLeft, Button::kUp}) {
    EXPECT_EQ(HoldActionOf(Event(button, kHold)), Action::kSkipBack);
  }
  for (const Button button : {Button::kConfirm, Button::kBack, Button::kPower}) {
    EXPECT_EQ(HoldActionOf(Event(button, kHold)), Action::kNone);
  }
  for (const InputEventKind kind : {kPress, kRelease, kTouch, kBezelHold}) {
    EXPECT_EQ(HoldActionOf(Event(Button::kRight, kind)), Action::kNone);
  }
  EXPECT_EQ(ActionOf(Event(Button::kRight, kHold)), Action::kNone);
  EXPECT_EQ(ActionOf(Event(Button::kLeft, kHold)), Action::kNone);
}

TEST(Actions, HoldAButtonOnlyInAListOfSeveralPages) {
  using enum InputEventKind;
  bn::ui::MenuFinger finger;
  const InputEvent hold = Event(Button::kRight, kHold);
  // The gestures of a book's page or a list that has not been drawn yet, of a
  // list of one page, and of a page of controls.
  EXPECT_FALSE(finger.Read(hold, {}));
  EXPECT_FALSE(finger.Read(hold, {.list = true, .leftEdge = true}));
  EXPECT_FALSE(finger.Read(hold, {.leftEdge = true}));
  const auto read = finger.Read(hold, {.list = true, .paged = true}).value_or(bn::ui::MenuInput{});
  EXPECT_EQ(read.event.kind, kHold);
  EXPECT_EQ(read.event.button, Button::kRight);
  EXPECT_EQ(read.swipe, bn::ui::Swipe::kNone);
  // Read() always returns a press and a release.
  EXPECT_TRUE(finger.Read(Event(Button::kRight, kPress), {}));
  EXPECT_TRUE(finger.Read(Event(Button::kRight, kRelease), {}));
}

TEST(Actions, MapATouchToNoButtonsAction) {
  EXPECT_EQ(ActionOf(Event(Button::kConfirm, InputEventKind::kTouch)), Action::kNone);
}

TEST(Actions, TapTheLeftThirdForPreviousAndTheRestIncludingTheMiddleForNext) {
  using bn::ui::PageTouchAction;
  EXPECT_EQ(PageTouchAction(0), Action::kPrevious);
  EXPECT_EQ(PageTouchAction(332), Action::kPrevious);
  EXPECT_EQ(PageTouchAction(333), Action::kNext);
  EXPECT_EQ(PageTouchAction(500), Action::kNext);
  EXPECT_EQ(PageTouchAction(1000), Action::kNext);
}

TEST(Actions, BeginASwipeOnTheTopEdgeAndCountOneThatSlidesDownFarEnoughAndMoreThanAcross) {
  using bn::ui::kSwipeEdge;
  using bn::ui::kSwipeLength;
  using bn::ui::OnSwipeEdge;
  using bn::ui::SwipedDown;
  EXPECT_TRUE(OnSwipeEdge(0));
  EXPECT_TRUE(OnSwipeEdge(kSwipeEdge - 1));
  EXPECT_FALSE(OnSwipeEdge(kSwipeEdge));
  // Straight down by the swipe's length, or also a little less far across.
  EXPECT_TRUE(SwipedDown(500, 20, 500, 20 + kSwipeLength));
  EXPECT_TRUE(SwipedDown(500, 20, 500 + kSwipeLength - 1, 20 + kSwipeLength));
  EXPECT_TRUE(SwipedDown(500, 20, 500 - kSwipeLength + 1, 20 + kSwipeLength));
  // Too short, as far across as down, up, and not moved.
  EXPECT_FALSE(SwipedDown(500, 20, 500, 20 + kSwipeLength - 1));
  EXPECT_FALSE(SwipedDown(500, 20, 500 + kSwipeLength, 20 + kSwipeLength));
  EXPECT_FALSE(SwipedDown(500, 20 + kSwipeLength, 500, 20));
  EXPECT_FALSE(SwipedDown(500, 20, 500, 20));
  const bn::ui::SwipeChoices longer = {.edge = 50, .length = 300};
  EXPECT_FALSE(OnSwipeEdge(50, longer));
  EXPECT_FALSE(SwipedDown(500, 20, 500, 319, longer));
  EXPECT_TRUE(SwipedDown(500, 20, 500, 320, longer));
}

TEST(Actions, AMenuTapKeepsItsLandingAndASidewaysDragChoosesNothing) {
  using enum InputEventKind;
  bn::ui::MenuFinger finger;
  const InputEvent start{.timeUs = 42, .kind = kTouch, .across = 500, .down = 400};
  EXPECT_FALSE(finger.Read(start, {.paged = true}));
  const auto tap = finger.Read({.kind = kTouchLift, .across = 510, .down = 499}, {.paged = true});
  const auto result = tap.value_or(bn::ui::MenuInput{});
  EXPECT_EQ(result.swipe, bn::ui::Swipe::kNone);
  EXPECT_EQ(result.event.timeUs, 42U);
  EXPECT_EQ(result.event.down, 400U);
  EXPECT_FALSE(finger.Read(start, {.paged = true}));
  EXPECT_FALSE(finger.Read({.kind = kTouchMove, .across = 700, .down = 300}, {.paged = true}));
  EXPECT_FALSE(finger.Read({.kind = kTouchLift, .across = 500, .down = 400}, {.paged = true}));
  EXPECT_TRUE(finger.Read(start, {}));
}

TEST(Actions, SinglePageListsDiscardDragsButLiveControlsStillTrackTheFinger) {
  using enum InputEventKind;
  bn::ui::MenuFinger finger;
  const bn::ui::MenuGestures list{.list = true, .leftEdge = true};
  const InputEvent start{.kind = kTouch, .across = 500, .down = 400};
  const InputEvent move{.kind = kTouchMove, .across = 600, .down = 400};
  const InputEvent lift{.kind = kTouchLift, .across = 500, .down = 400};
  EXPECT_FALSE(finger.Read(start, list));
  EXPECT_FALSE(finger.Read(move, list));
  EXPECT_FALSE(finger.Read(lift, list));
  EXPECT_FALSE(finger.Read(start, list));
  EXPECT_FALSE(finger.Read({.kind = kTouchCancel}, list));
  EXPECT_FALSE(finger.Read(lift, list));
  EXPECT_TRUE(finger.Read(start, {.leftEdge = true}));
  EXPECT_TRUE(finger.Read(move, {.leftEdge = true}));
  EXPECT_TRUE(finger.Read(lift, {.leftEdge = true}));
}

TEST(Actions, DetectsARightwardSwipeOnlyFromTheLeftEdge) {
  using enum InputEventKind;
  using bn::ui::Swipe;
  const bn::ui::MenuGestures both{.paged = true, .leftEdge = true};
  bn::ui::MenuFinger finger;
  const InputEvent start{.kind = kTouch, .across = 40, .down = 500};
  EXPECT_FALSE(finger.Read(start, both));
  EXPECT_FALSE(finger.Read({.kind = kTouchMove, .across = 139, .down = 505}, both));
  const auto back = finger.Read({.kind = kTouchMove, .across = 140, .down = 510}, both);
  EXPECT_EQ(back.value_or(bn::ui::MenuInput{}).swipe, Swipe::kRight);
  EXPECT_FALSE(finger.Read({.kind = kTouchLift, .across = 800, .down = 510}, both));

  EXPECT_FALSE(finger.Read(start, both));
  const auto up = finger.Read({.kind = kTouchLift, .across = 150, .down = 300}, both);
  EXPECT_EQ(up.value_or(bn::ui::MenuInput{}).swipe, Swipe::kUp);
  EXPECT_FALSE(finger.Read(start, both));
  EXPECT_FALSE(finger.Read({.kind = kTouchCancel}, both));
  EXPECT_FALSE(finger.Read({.kind = kTouchLift, .across = 600, .down = 500}, both));

  EXPECT_FALSE(finger.Read({.kind = kTouch, .across = 300, .down = 500}, both));
  EXPECT_FALSE(finger.Read({.kind = kTouchLift, .across = 600, .down = 500}, both));
  EXPECT_FALSE(finger.Read(start, {.paged = true}));
  EXPECT_FALSE(finger.Read({.kind = kTouchLift, .across = 600, .down = 500}, {.paged = true}));
}

TEST(Actions, AreEachNamed) {
  EXPECT_EQ(std::string(bn::ui::ActionName(Action::kNone)), "none");
  EXPECT_EQ(std::string(bn::ui::ActionName(Action::kNext)), "next");
  EXPECT_EQ(std::string(bn::ui::ActionName(Action::kPrevious)), "previous");
  EXPECT_EQ(std::string(bn::ui::ActionName(Action::kNextChapter)), "next chapter");
  EXPECT_EQ(std::string(bn::ui::ActionName(Action::kPreviousChapter)), "previous chapter");
  EXPECT_EQ(std::string(bn::ui::ActionName(Action::kMenu)), "menu");
  EXPECT_EQ(std::string(bn::ui::ActionName(Action::kSkipAhead)), "skip ahead");
  EXPECT_EQ(std::string(bn::ui::ActionName(Action::kSkipBack)), "skip back");
  EXPECT_EQ(std::string(bn::ui::ActionName(Action::kSelect)), "select");
  EXPECT_EQ(std::string(bn::ui::ActionName(Action::kBack)), "back");
}

}  // namespace
