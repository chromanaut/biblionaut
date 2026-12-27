#include "ui/screen_input.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <vector>

#include "core/frame.h"
#include "core/input.h"
#include "core/trace_stream.h"
#include "stream_fakes.h"
#include "trace_fakes.h"
#include "ui/actions.h"

namespace {

using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::ui::Action;
using bn::ui::ScreenInput;
using bn::ui::ScreenPress;
using bn::ui::Swipe;

TEST(ScreenInput, KeepsTheOldestPressWhenFullAndReusesTheFreedSlot) {
  ScreenInput input;
  for (std::size_t i = 0; i < ScreenInput::kCapacity; ++i) {
    ASSERT_TRUE(input.Push({.press = {.atUs = i}}));
  }
  EXPECT_FALSE(input.Push({.touch = true}));
  EXPECT_FALSE(input.TouchNext());
  EXPECT_EQ(input.Pop().press.atUs, 0U);
  ASSERT_TRUE(input.Push({.press = {.atUs = 99}, .touch = true, .across = 321, .down = 456}));
  for (std::size_t i = 1; i < ScreenInput::kCapacity; ++i) {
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

TEST(ScreenInput, OnlyDiscardsTapsThatLandedBeforeTheSwipeDestinationAppeared) {
  using enum ScreenInput::Destination;
  ScreenInput input;
  input.SwipedTo(kList);
  input.Shown(kPage, 10);  // A turn already in progress.
  ASSERT_TRUE(input.Push({.press = {.atUs = 11}, .touch = true}));
  ASSERT_TRUE(input.Push({.press = {.atUs = 12}, .touch = true, .swipe = Swipe::kUp}));
  ASSERT_TRUE(input.Push({.action = Action::kNext, .press = {.atUs = 13}}));
  ASSERT_TRUE(input.Push({.press = {.atUs = 14}, .touch = true}));
  input.Shown(kList, 14);
  input.Shown(kList, 20);  // A later redraw does not extend the cutoff.
  EXPECT_TRUE(input.DiscardEarlyTap());
  EXPECT_FALSE(input.DiscardEarlyTap());
  EXPECT_EQ(input.Pop().swipe, Swipe::kUp);
  EXPECT_FALSE(input.DiscardEarlyTap());
  EXPECT_EQ(input.Pop().action, Action::kNext);
  EXPECT_FALSE(input.DiscardEarlyTap());
  EXPECT_EQ(input.Pop().press.atUs, 14U);

  input.SwipedTo(kPage);
  EXPECT_TRUE(input.WaitingForPage());
  input.ClearQueue();
  EXPECT_FALSE(input.WaitingForPage());
  ASSERT_TRUE(input.Push({.press = {.atUs = 1}, .touch = true}));
  EXPECT_FALSE(input.DiscardEarlyTap());
}

TEST(ScreenInput, ReportsOneSwipeAtTheOriginalLandingEvenIfTheMenuOpensBeforeLift) {
  ScreenInput input;
  EXPECT_FALSE(input.Read({.timeUs = 42, .kind = InputEventKind::kTouch, .across = 500, .down = 40}, true));
  const InputEvent move{.kind = InputEventKind::kTouchMove, .across = 520, .down = 200};
  const auto edge = input.FollowEdge(move);
  EXPECT_TRUE(edge.consumed);
  const auto swipe = edge.press.value_or(ScreenPress{});
  EXPECT_EQ(swipe.action, Action::kMenu);
  EXPECT_EQ(swipe.swipe, bn::ui::Swipe::kDown);
  EXPECT_EQ(swipe.press.atUs, 42U);
  EXPECT_EQ(swipe.down, 40U);
  EXPECT_FALSE(input.FollowEdge(move).press);
  const auto lift = input.FollowEdge({.kind = InputEventKind::kTouchLift, .across = 520, .down = 300});
  EXPECT_TRUE(lift.consumed);
  EXPECT_FALSE(lift.press);
  EXPECT_FALSE(input.FollowEdge(move).consumed);
}

TEST(ScreenInput, RecoversAMissingLiftWithoutSwallowingTheNextTouch) {
  ScreenInput input;
  EXPECT_FALSE(input.Read({.timeUs = 12, .kind = InputEventKind::kTouch, .down = 30}, true));
  const InputEvent next{.timeUs = 34, .kind = InputEventKind::kTouch, .down = 10};
  const auto edge = input.FollowEdge(next);
  EXPECT_FALSE(edge.consumed);
  EXPECT_EQ(edge.press.value_or(ScreenPress{}).press.atUs, 12U);
  // The menu receives the second landing immediately, even at the top.
  EXPECT_EQ(input.Read(next, false).value_or(ScreenPress{}).press.atUs, 34U);
}

TEST(ScreenInput, ClearingWaitingPressesLeavesTheFingerThatCanRestartThePanel) {
  ScreenInput input;
  ASSERT_TRUE(input.Push({.action = Action::kNext}));
  EXPECT_FALSE(input.Read({.timeUs = 56, .kind = InputEventKind::kTouch, .down = 50}, true));
  input.ClearQueue();
  EXPECT_TRUE(input.Empty());
  const InputEvent lift{.kind = InputEventKind::kTouchLift, .down = 51};
  EXPECT_EQ(input.FollowEdge(lift).press.value_or(ScreenPress{}).press.atUs, 56U);
  EXPECT_FALSE(input.Read({.kind = InputEventKind::kTouch, .down = 20}, true));
  input.CancelEdge();
  EXPECT_FALSE(input.FollowEdge(lift).press);
}

TEST(ScreenInput, LogsATouchUnderTheNameOfItsScreen) {
  bn::test::FakeSink sink;
  bn::test::TraceFixture<8> trace;
  bn::core::TraceStream stream(trace.tracer, sink);
  ScreenInput input;
  ASSERT_TRUE(input.Push({.touch = true, .across = 900, .down = 500}));
  EXPECT_EQ(input.PopForPage(stream, "book").action, Action::kNext);
  bn::ui::LogTouch(stream, "library", {.touch = true, .swipe = Swipe::kUp, .across = 10, .down = 20}, "in the list",
                   "item", 3);
  std::vector<std::string> lines;
  for (const bn::test::StreamItem& item : bn::test::ParseStream(sink.received)) {
    if (item.isFrame && item.type == bn::core::FrameType::kText) {
      lines.push_back(item.Text());
    }
  }
  EXPECT_EQ(lines, (std::vector<std::string>{"book: a touch at 900/500 on the page: next",
                                             "library: a swipe up from 10/20 in the list: item 3"}));
}

}  // namespace
