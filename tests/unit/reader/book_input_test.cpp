#include "reader/book_input.h"

#include <gtest/gtest.h>

#include <cstddef>

#include "core/input.h"
#include "reader/actions.h"

namespace {

using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::reader::Action;
using bn::reader::BookInput;
using bn::reader::BookPress;

TEST(BookInput, KeepsTheOldestPressWhenFullAndReusesTheFreedSlot) {
  BookInput input;
  for (std::size_t i = 0; i < BookInput::kCapacity; ++i) {
    ASSERT_TRUE(input.Push({.press = {.atUs = i}}));
  }
  EXPECT_FALSE(input.Push({.touch = true}));
  EXPECT_FALSE(input.TouchNext());
  EXPECT_EQ(input.Pop().press.atUs, 0U);
  ASSERT_TRUE(input.Push({.press = {.atUs = 99}, .touch = true, .across = 321, .down = 456}));
  for (std::size_t i = 1; i < BookInput::kCapacity; ++i) {
    ASSERT_FALSE(input.Empty());
    EXPECT_EQ(input.Pop().press.atUs, i);
  }
  EXPECT_TRUE(input.TouchNext());
  const auto touch = input.NextInput().value_or(InputEvent{});
  EXPECT_EQ(touch.kind, InputEventKind::kTouch);
  EXPECT_EQ(touch.timeUs, 99U);
  EXPECT_EQ(touch.across, 321U);
  EXPECT_EQ(touch.down, 456U);
  EXPECT_FALSE(input.NextInput());
}

TEST(BookInput, ReportsOneSwipeAtTheOriginalLandingEvenIfTheMenuOpensBeforeLift) {
  BookInput input;
  EXPECT_FALSE(input.Read({.timeUs = 42, .kind = InputEventKind::kTouch, .across = 500, .down = 40}, true));
  const InputEvent move{.kind = InputEventKind::kTouchMove, .across = 520, .down = 200};
  const auto edge = input.FollowEdge(move);
  EXPECT_TRUE(edge.consumed);
  const auto swipe = edge.press.value_or(BookPress{});
  EXPECT_EQ(swipe.action, Action::kMenu);
  EXPECT_EQ(swipe.swipe, bn::reader::Swipe::kDown);
  EXPECT_EQ(swipe.press.atUs, 42U);
  EXPECT_EQ(swipe.down, 40U);
  EXPECT_FALSE(input.FollowEdge(move).press);
  const auto lift = input.FollowEdge({.kind = InputEventKind::kTouchLift, .across = 520, .down = 300});
  EXPECT_TRUE(lift.consumed);
  EXPECT_FALSE(lift.press);
  EXPECT_FALSE(input.FollowEdge(move).consumed);
}

TEST(BookInput, RecoversAMissingLiftWithoutSwallowingTheNextTouch) {
  BookInput input;
  EXPECT_FALSE(input.Read({.timeUs = 12, .kind = InputEventKind::kTouch, .down = 30}, true));
  const InputEvent next{.timeUs = 34, .kind = InputEventKind::kTouch, .down = 10};
  const auto edge = input.FollowEdge(next);
  EXPECT_FALSE(edge.consumed);
  EXPECT_EQ(edge.press.value_or(BookPress{}).press.atUs, 12U);
  // The menu receives the second landing immediately, even at the top.
  EXPECT_EQ(input.Read(next, false).value_or(BookPress{}).press.atUs, 34U);
}

TEST(BookInput, ClearingWaitingPressesLeavesTheFingerThatCanRestartThePanel) {
  BookInput input;
  ASSERT_TRUE(input.Push({.action = Action::kNext}));
  EXPECT_FALSE(input.Read({.timeUs = 56, .kind = InputEventKind::kTouch, .down = 50}, true));
  input.ClearQueue();
  EXPECT_TRUE(input.Empty());
  const InputEvent lift{.kind = InputEventKind::kTouchLift, .down = 51};
  EXPECT_EQ(input.FollowEdge(lift).press.value_or(BookPress{}).press.atUs, 56U);
  EXPECT_FALSE(input.Read({.kind = InputEventKind::kTouch, .down = 20}, true));
  input.CancelEdge();
  EXPECT_FALSE(input.FollowEdge(lift).press);
}

}  // namespace
