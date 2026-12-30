#include "ui/screen_input.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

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
  const ScreenPress touch = input.Pop();
  EXPECT_EQ(touch.press.atUs, 99U);
  EXPECT_EQ(touch.across, 321U);
  EXPECT_EQ(touch.down, 456U);
  EXPECT_TRUE(input.Empty());
}

TEST(ScreenInput, DropsTheTapsThatLandedBeforeThePictureAppearedAndNoOtherPress) {
  ScreenInput input;
  input.DropTapsUntilShown();
  const auto push = [&input](const ScreenPress& press) { ASSERT_TRUE(input.Push(press)); };
  push({.press = {.atUs = 11}, .touch = true});
  push({.press = {.atUs = 12}, .touch = true, .swipe = Swipe::kUp});
  push({.action = Action::kNext, .press = {.atUs = 13}});
  push({.press = {.atUs = 13}, .touch = true});
  push({.press = {.atUs = 14}, .touch = true});
  input.Shown(0);  // The panel has not shown the picture yet.
  ASSERT_TRUE(input.Ready());
  EXPECT_EQ(input.Pop().swipe, Swipe::kUp);
  input.Shown(14);
  input.Shown(20);  // The screen draws the same picture again. The first time stays.
  ASSERT_TRUE(input.Ready());
  EXPECT_EQ(input.Pop().action, Action::kNext);
  ASSERT_TRUE(input.Ready());
  EXPECT_EQ(input.Pop().press.atUs, 14U);
  EXPECT_FALSE(input.Ready());
}

TEST(ScreenInput, DropsTheButtonsThatTurnPagesBeforeAChosenPageAndNoOtherButton) {
  constexpr std::array kTurns = {Action::kNext, Action::kPrevious, Action::kNextChapter, Action::kPreviousChapter};
  constexpr std::array kOthers = {Action::kSelect, Action::kBack, Action::kMenu};
  ScreenInput input;
  const auto left = [&input](Action action, std::uint64_t atUs) {
    EXPECT_TRUE(input.Push({.action = action, .press = {.atUs = atUs}}));
    const bool ready = input.Ready();
    if (ready) {
      input.Pop();
    }
    return ready;
  };
  input.DropTapsAndTurnsUntilShown();
  for (const Action action : kTurns) {
    EXPECT_FALSE(left(action, 5));
  }
  for (const Action action : kOthers) {
    EXPECT_TRUE(left(action, 5));
  }
  input.Shown(30);
  for (const Action action : kTurns) {
    EXPECT_FALSE(left(action, 29));
    EXPECT_TRUE(left(action, 30));
  }
  // The menu opens before the panel shows the page, so the buttons move its mark.
  input.DropTapsAndTurnsUntilShown();
  input.DropTapsUntilShown();
  EXPECT_TRUE(left(Action::kNext, 31));
}

TEST(ScreenInput, KeepsAnEarlyPressBehindOneToActOn) {
  // The first press opens the menu, and the second press then moves the mark.
  ScreenInput input;
  input.DropTapsAndTurnsUntilShown();
  ASSERT_TRUE(input.Push({.action = Action::kSelect, .press = {.atUs = 1}}));
  ASSERT_TRUE(input.Push({.action = Action::kNext, .press = {.atUs = 2}}));
  ASSERT_TRUE(input.Ready());
  EXPECT_EQ(input.Pop().action, Action::kSelect);
  input.DropTapsUntilShown();
  ASSERT_TRUE(input.Ready());
  EXPECT_EQ(input.Pop().action, Action::kNext);
}

TEST(ScreenInput, WaitsForNoPictureOnceTheQueueIsCleared) {
  ScreenInput input;
  input.DropTapsAndTurnsUntilShown();
  input.ClearQueue();
  ASSERT_TRUE(input.Push({.press = {.atUs = 1}, .touch = true}));
  ASSERT_TRUE(input.Push({.action = Action::kNext, .press = {.atUs = 1}}));
  ASSERT_TRUE(input.Ready());
  EXPECT_TRUE(input.Pop().touch);
  ASSERT_TRUE(input.Ready());
  EXPECT_EQ(input.Pop().action, Action::kNext);
}

TEST(ScreenInput, HandsTheNextScreenTheButtonsPressedAndNoTouch) {
  ScreenInput input;
  ASSERT_TRUE(input.Push({.press = {.atUs = 1}, .touch = true, .across = 500, .down = 500}));
  ASSERT_TRUE(input.Push({.press = {.atUs = 2}, .touch = true, .swipe = Swipe::kDown}));
  ASSERT_TRUE(input.Push({.action = Action::kNext, .press = {.atUs = 3, .button = bn::core::Button::kDown}}));
  ASSERT_TRUE(input.Push({.press = {.atUs = 4}, .touch = true}));
  const InputEvent next = input.NextInput().value_or(InputEvent{});
  EXPECT_EQ(next.kind, InputEventKind::kPress);
  EXPECT_EQ(next.button, bn::core::Button::kDown);
  EXPECT_EQ(next.timeUs, 3U);
  EXPECT_FALSE(input.NextInput());
  EXPECT_TRUE(input.Empty());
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
  // While the menu is open, a touch on the top edge is a press immediately.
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
  EXPECT_EQ(bn::test::TextLines(sink.received),
            (std::vector<std::string>{"book: a touch at 900/500 on the page: next",
                                      "library: a swipe up from 10/20 in the list: item 3"}));
}

}  // namespace
