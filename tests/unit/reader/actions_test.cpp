#include "reader/actions.h"

#include <gtest/gtest.h>

#include <string>

#include "core/input.h"

namespace {

using bn::core::Button;
using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::reader::Action;
using bn::reader::ActionOf;

InputEvent Event(Button button, InputEventKind kind) { return {.timeUs = 0, .button = button, .kind = kind}; }

TEST(Actions, MapThePressOfEachX4ButtonToItsAction) {
  EXPECT_EQ(ActionOf(Event(Button::kDown, InputEventKind::kPress)), Action::kNext);
  EXPECT_EQ(ActionOf(Event(Button::kUp, InputEventKind::kPress)), Action::kPrevious);
  EXPECT_EQ(ActionOf(Event(Button::kRight, InputEventKind::kPress)), Action::kNextChapter);
  EXPECT_EQ(ActionOf(Event(Button::kLeft, InputEventKind::kPress)), Action::kPreviousChapter);
  EXPECT_EQ(ActionOf(Event(Button::kConfirm, InputEventKind::kPress)), Action::kSelect);
  EXPECT_EQ(ActionOf(Event(Button::kBack, InputEventKind::kPress)), Action::kBack);
  // The Power button belongs to the application.
  EXPECT_EQ(ActionOf(Event(Button::kPower, InputEventKind::kPress)), Action::kNone);
}

TEST(Actions, MapAReleasedOrHeldButtonToNoAction) {
  for (const InputEventKind kind : {InputEventKind::kRelease, InputEventKind::kHold}) {
    for (const Button button : {Button::kDown, Button::kUp, Button::kConfirm, Button::kBack}) {
      EXPECT_EQ(ActionOf(Event(button, kind)), Action::kNone);
    }
  }
}

TEST(Actions, MapATouchToNoButtonsAction) {
  EXPECT_EQ(ActionOf(Event(Button::kConfirm, InputEventKind::kTouch)), Action::kNone);
}

TEST(Actions, TapTheLeftThirdForPreviousAndTheRestIncludingTheMiddleForNext) {
  using bn::reader::PageTouchAction;
  EXPECT_EQ(PageTouchAction(0), Action::kPrevious);
  EXPECT_EQ(PageTouchAction(332), Action::kPrevious);
  EXPECT_EQ(PageTouchAction(333), Action::kNext);
  EXPECT_EQ(PageTouchAction(500), Action::kNext);
  EXPECT_EQ(PageTouchAction(1000), Action::kNext);
}

TEST(Actions, BeginASwipeOnTheTopEdgeAndCountOneThatSlidesDownFarEnoughAndMoreThanAcross) {
  using bn::reader::kSwipeEdge;
  using bn::reader::kSwipeLength;
  using bn::reader::OnSwipeEdge;
  using bn::reader::SwipedDown;
  EXPECT_TRUE(OnSwipeEdge(0));
  EXPECT_TRUE(OnSwipeEdge(kSwipeEdge - 1));
  EXPECT_FALSE(OnSwipeEdge(kSwipeEdge));
  // Down by the swipe's length, straight or slanting less than halfway.
  EXPECT_TRUE(SwipedDown(500, 20, 500, 20 + kSwipeLength));
  EXPECT_TRUE(SwipedDown(500, 20, 500 + kSwipeLength - 1, 20 + kSwipeLength));
  EXPECT_TRUE(SwipedDown(500, 20, 500 - kSwipeLength + 1, 20 + kSwipeLength));
  // Short of the length, as far across as down, up, or not at all.
  EXPECT_FALSE(SwipedDown(500, 20, 500, 20 + kSwipeLength - 1));
  EXPECT_FALSE(SwipedDown(500, 20, 500 + kSwipeLength, 20 + kSwipeLength));
  EXPECT_FALSE(SwipedDown(500, 20 + kSwipeLength, 500, 20));
  EXPECT_FALSE(SwipedDown(500, 20, 500, 20));
  // Other choices move the edge and the length.
  const bn::reader::SwipeChoices longer = {.edge = 50, .length = 300};
  EXPECT_FALSE(OnSwipeEdge(50, longer));
  EXPECT_FALSE(SwipedDown(500, 20, 500, 319, longer));
  EXPECT_TRUE(SwipedDown(500, 20, 500, 320, longer));
}

TEST(Actions, AMenuTapKeepsItsLandingAndASidewaysDragChoosesNothing) {
  using enum InputEventKind;
  bn::reader::MenuFinger finger;
  const InputEvent start{.timeUs = 42, .kind = kTouch, .across = 500, .down = 400};
  EXPECT_FALSE(finger.Read(start, {.paged = true}));
  const auto tap = finger.Read({.kind = kTouchLift, .across = 510, .down = 499}, {.paged = true});
  const auto result = tap.value_or(bn::reader::MenuInput{});
  EXPECT_EQ(result.swipe, bn::reader::Swipe::kNone);
  EXPECT_EQ(result.event.timeUs, 42U);
  EXPECT_EQ(result.event.down, 400U);
  EXPECT_FALSE(finger.Read(start, {.paged = true}));
  EXPECT_FALSE(finger.Read({.kind = kTouchMove, .across = 700, .down = 300}, {.paged = true}));
  EXPECT_FALSE(finger.Read({.kind = kTouchLift, .across = 500, .down = 400}, {.paged = true}));
  EXPECT_TRUE(finger.Read(start, {}));
}

TEST(Actions, DetectsARightwardSwipeOnlyFromTheLeftEdge) {
  using enum InputEventKind;
  using bn::reader::Swipe;
  const bn::reader::MenuGestures both{.paged = true, .leftEdge = true};
  bn::reader::MenuFinger finger;
  const InputEvent start{.kind = kTouch, .across = 40, .down = 500};
  EXPECT_FALSE(finger.Read(start, both));
  EXPECT_FALSE(finger.Read({.kind = kTouchMove, .across = 139, .down = 505}, both));
  const auto back = finger.Read({.kind = kTouchMove, .across = 140, .down = 510}, both);
  EXPECT_EQ(back.value_or(bn::reader::MenuInput{}).swipe, Swipe::kRight);
  EXPECT_FALSE(finger.Read({.kind = kTouchLift, .across = 800, .down = 510}, both));

  EXPECT_FALSE(finger.Read(start, both));
  const auto up = finger.Read({.kind = kTouchLift, .across = 150, .down = 300}, both);
  EXPECT_EQ(up.value_or(bn::reader::MenuInput{}).swipe, Swipe::kUp);
  EXPECT_FALSE(finger.Read(start, both));
  EXPECT_FALSE(finger.Read({.kind = kTouchCancel}, both));
  EXPECT_FALSE(finger.Read({.kind = kTouchLift, .across = 600, .down = 500}, both));

  EXPECT_FALSE(finger.Read({.kind = kTouch, .across = 300, .down = 500}, both));
  EXPECT_FALSE(finger.Read({.kind = kTouchLift, .across = 600, .down = 500}, both));
  EXPECT_FALSE(finger.Read(start, {.paged = true}));
  EXPECT_FALSE(finger.Read({.kind = kTouchLift, .across = 600, .down = 500}, {.paged = true}));
}

TEST(Actions, AreEachNamed) {
  EXPECT_EQ(std::string(bn::reader::ActionName(Action::kNone)), "none");
  EXPECT_EQ(std::string(bn::reader::ActionName(Action::kNext)), "next");
  EXPECT_EQ(std::string(bn::reader::ActionName(Action::kPrevious)), "previous");
  EXPECT_EQ(std::string(bn::reader::ActionName(Action::kNextChapter)), "next chapter");
  EXPECT_EQ(std::string(bn::reader::ActionName(Action::kPreviousChapter)), "previous chapter");
  EXPECT_EQ(std::string(bn::reader::ActionName(Action::kMenu)), "menu");
  EXPECT_EQ(std::string(bn::reader::ActionName(Action::kSelect)), "select");
  EXPECT_EQ(std::string(bn::reader::ActionName(Action::kBack)), "back");
}

}  // namespace
