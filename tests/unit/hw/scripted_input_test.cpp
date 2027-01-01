#include "desktop/scripted_input.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "trace_fakes.h"

namespace {

using bn::core::Button;
using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::hw::ScriptedInput;

std::vector<InputEvent> Drain(ScriptedInput& input) {
  std::vector<InputEvent> events;
  InputEvent event{};
  while (input.Next(event)) {
    events.push_back(event);
  }
  return events;
}

TEST(ScriptedInput, PlaysPressesAtTheirTimesCountedFromStart) {
  bn::test::FakeClock clock;
  clock.now = 50'000;
  ScriptedInput input(clock, "2000:down,2600:confirm");
  EXPECT_TRUE(input.Problems().empty());

  // There are no events before Start(), at any time on the clock.
  clock.now = 9'000'000;
  EXPECT_TRUE(Drain(input).empty());

  clock.now = 1'000'000;
  EXPECT_TRUE(input.Start());
  clock.now = 2'999'999;
  EXPECT_FALSE(input.Pending());
  EXPECT_TRUE(Drain(input).empty());

  clock.now = 3'000'000;  // Two seconds after the start.
  EXPECT_TRUE(input.Pending());
  std::vector<InputEvent> events = Drain(input);
  EXPECT_FALSE(input.Pending());
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].kind, InputEventKind::kPress);
  EXPECT_EQ(events[0].button, Button::kDown);
  EXPECT_EQ(events[0].timeUs, 3'000'000u);

  // The release follows 80 ms later, and then the next press and its release.
  clock.now = 4'000'000;
  events = Drain(input);
  ASSERT_EQ(events.size(), 3u);
  EXPECT_EQ(events[0].kind, InputEventKind::kRelease);
  EXPECT_EQ(events[0].timeUs, 3'080'000u);
  EXPECT_EQ(events[1].kind, InputEventKind::kPress);
  EXPECT_EQ(events[1].button, Button::kConfirm);
  EXPECT_EQ(events[1].timeUs, 3'600'000u);
  EXPECT_EQ(events[2].kind, InputEventKind::kRelease);

  EXPECT_TRUE(Drain(input).empty());
  // Another Start() does not change the script's times.
  EXPECT_TRUE(input.Start());
  EXPECT_TRUE(Drain(input).empty());
}

TEST(ScriptedInput, ALongPressAlsoProducesAHold) {
  bn::test::FakeClock clock;
  ScriptedInput input(clock, "100:power:1500,200:up:599");
  ASSERT_TRUE(input.Start());
  clock.now = 10'000'000;
  const std::vector<InputEvent> events = Drain(input);
  ASSERT_EQ(events.size(), 5u);
  // The events of both buttons are in the order of their times.
  EXPECT_EQ(events[0].button, Button::kPower);
  EXPECT_EQ(events[0].kind, InputEventKind::kPress);
  EXPECT_EQ(events[1].button, Button::kUp);
  EXPECT_EQ(events[1].kind, InputEventKind::kPress);
  EXPECT_EQ(events[2].button, Button::kPower);
  EXPECT_EQ(events[2].kind, InputEventKind::kHold);
  EXPECT_EQ(events[2].timeUs, 700'000u);
  EXPECT_EQ(events[3].button, Button::kUp);  // 599 ms is just too short for a hold.
  EXPECT_EQ(events[3].kind, InputEventKind::kRelease);
  EXPECT_EQ(events[3].timeUs, 799'000u);
  EXPECT_EQ(events[4].button, Button::kPower);
  EXPECT_EQ(events[4].kind, InputEventKind::kRelease);
  EXPECT_EQ(events[4].timeUs, 1'600'000u);
}

TEST(ScriptedInput, KnowsEveryButtonByName) {
  bn::test::FakeClock clock;
  ScriptedInput input(clock, "1:back,2:confirm,3:left,4:right,5:up,6:down,7:power");
  EXPECT_TRUE(input.Problems().empty());
  ASSERT_TRUE(input.Start());
  clock.now = 1'000'000;
  std::vector<Button> pressed;
  for (const InputEvent& event : Drain(input)) {
    if (event.kind == InputEventKind::kPress) {
      pressed.push_back(event.button);
    }
  }
  EXPECT_EQ(pressed, (std::vector<Button>{Button::kBack, Button::kConfirm, Button::kLeft, Button::kRight, Button::kUp,
                                          Button::kDown, Button::kPower}));
}

TEST(ScriptedInput, SkipsEntriesItCannotParseAndReportsWhich) {
  bn::test::FakeClock clock;
  ScriptedInput input(clock, "abc:down,100:sideways,,200:up:x,300,400:left,:right,500:down:");
  EXPECT_EQ(input.Problems(), (std::vector<std::string>{"abc:down", "100:sideways", "200:up:x", "300", ":right"}));
  ASSERT_TRUE(input.Start());
  clock.now = 1'000'000;
  const std::vector<InputEvent> events = Drain(input);
  ASSERT_EQ(events.size(), 4u);
  EXPECT_EQ(events[0].button, Button::kLeft);
  EXPECT_EQ(events[0].timeUs, 400'000u);
  EXPECT_EQ(events[2].button, Button::kDown);  // An empty third field means the usual length.
  EXPECT_EQ(events[3].timeUs, 580'000u);
}

TEST(ScriptedInput, AnEmptyScriptPressesNothing) {
  bn::test::FakeClock clock;
  ScriptedInput input(clock, "");
  EXPECT_TRUE(input.Start());
  clock.now = 60'000'000;
  EXPECT_TRUE(Drain(input).empty());
  EXPECT_TRUE(input.Problems().empty());
}

TEST(ScriptedInput, PlaysATouchWhereItLandsAndLiftsOnADeviceWithATouchPanel) {
  bn::test::FakeClock clock;
  ScriptedInput input(clock, "100:touch/800/500,200:touch/100/500:700,1000:touch/500/950,1100:touch/500/20", true);
  EXPECT_TRUE(input.Problems().empty());
  ASSERT_TRUE(input.Start());
  input.TakeTouches();
  const std::uint64_t start = clock.now;
  clock.now += 10'000'000;
  using Event = std::tuple<InputEventKind, std::uint64_t, std::uint16_t, std::uint16_t>;
  std::vector<Event> played;
  for (const InputEvent& event : Drain(input)) {
    played.emplace_back(event.kind, event.timeUs - start, event.across, event.down);
  }
  const InputEventKind touch = InputEventKind::kTouch;
  const InputEventKind lift = InputEventKind::kTouchLift;
  EXPECT_EQ(played, (std::vector<Event>{{touch, 100'000, 800, 500},
                                        {lift, 180'000, 800, 500},
                                        {touch, 200'000, 100, 500},
                                        {lift, 900'000, 100, 500},
                                        {touch, 1'000'000, 500, 950},
                                        {lift, 1'080'000, 500, 950},
                                        {touch, 1'100'000, 500, 20},
                                        {lift, 1'180'000, 500, 20}}));
}

TEST(ScriptedInput, PlaysADragAsMovesInAStraightLineThatEndWhereTheFingerLifts) {
  bn::test::FakeClock clock;
  ScriptedInput input(clock, "100:drag/100/500/900/300:80", true);
  EXPECT_TRUE(input.Problems().empty());
  ASSERT_TRUE(input.Start());
  input.TakeTouches();
  const std::uint64_t start = clock.now;
  clock.now += 10'000'000;
  using Event = std::tuple<InputEventKind, std::uint64_t, std::uint16_t, std::uint16_t>;
  std::vector<Event> played;
  for (const InputEvent& event : Drain(input)) {
    played.emplace_back(event.kind, event.timeUs - start, event.across, event.down);
  }
  const InputEventKind move = InputEventKind::kTouchMove;
  EXPECT_EQ(played, (std::vector<Event>{{InputEventKind::kTouch, 100'000, 100, 500},
                                        {move, 120'000, 300, 450},
                                        {move, 140'000, 500, 400},
                                        {move, 160'000, 700, 350},
                                        {move, 180'000, 900, 300},
                                        {InputEventKind::kTouchLift, 180'000, 900, 300}}));
}

TEST(ScriptedInput, LeavesOutEachRunsFingersUntilTheApplicationTakesTouches) {
  bn::test::FakeClock clock;
  ScriptedInput input(clock,
                      "100:touch/800/500,200:down,300:touch/800/500:200,600:touch/100/500,"
                      "1100:touch/800/500,1300:touch/500/500",
                      true);
  EXPECT_TRUE(input.Problems().empty());
  ASSERT_TRUE(input.Start());
  const std::uint64_t start = clock.now;
  const auto played = [&](std::uint64_t untilMs) {
    clock.now = start + (untilMs * 1000);
    std::vector<std::pair<InputEventKind, std::uint16_t>> events;
    for (const InputEvent& event : Drain(input)) {
      events.emplace_back(event.kind, event.across);
    }
    return events;
  };
  using Events = std::vector<std::pair<InputEventKind, std::uint16_t>>;
  // The buttons work from the start. The finger that lands at 300 ms is down
  // when the application begins to take touches, so the input never reports it.
  EXPECT_EQ(played(400), (Events{{InputEventKind::kPress, 0}, {InputEventKind::kRelease, 0}}));
  input.TakeTouches();
  EXPECT_EQ(played(1000), (Events{{InputEventKind::kTouch, 100}, {InputEventKind::kTouchLift, 100}}));
  // After another Start(), the input again ignores fingers.
  ASSERT_TRUE(input.Start());
  EXPECT_EQ(played(1200), Events{});
  input.TakeTouches();
  EXPECT_EQ(played(1400), (Events{{InputEventKind::kTouch, 500}, {InputEventKind::kTouchLift, 500}}));
}

TEST(ScriptedInput, ReadsNoTouchOnADeviceWithoutATouchPanelOrOffThePage) {
  bn::test::FakeClock clock;
  const ScriptedInput without(clock, "100:touch/800/500");
  EXPECT_EQ(without.Problems(), (std::vector<std::string>{"100:touch/800/500"}));
  const ScriptedInput with(clock,
                           "1:touch/1001/5,2:touch/5,3:touch/a/b,4:touch//5,5:touch/5/5/5,6:touch/1000/1000,"
                           "7:drag/1/2/3,8:drag/1/2/3/4/5,9:drag/1/2/3/1001,10:drag/1/2/3/4/,11:drag/0/0/1000/1000",
                           true);
  EXPECT_EQ(with.Problems(),
            (std::vector<std::string>{"1:touch/1001/5", "2:touch/5", "3:touch/a/b", "4:touch//5", "5:touch/5/5/5",
                                      "7:drag/1/2/3", "8:drag/1/2/3/4/5", "9:drag/1/2/3/1001", "10:drag/1/2/3/4/"}));
}

}  // namespace
