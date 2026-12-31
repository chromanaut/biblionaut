#include "checks/timed_input.h"

#include <gtest/gtest.h>

#include <array>

namespace {

using bn::checks::TimedInput;
using bn::core::Button;
using bn::core::InputEventKind;

TEST(TimedInput, PreservesTimerTimesDuringAStalledTurn) {
  TimedInput input;
  ASSERT_TRUE(input.Start());
  const std::array steps = {TimedInput::Step{100, Button::kDown, InputEventKind::kPress},
                            TimedInput::Step{300, Button::kDown, InputEventKind::kRelease}};
  ASSERT_TRUE(input.Arm(1000, steps));
  EXPECT_FALSE(input.Sample(1099));
  EXPECT_FALSE(input.Pending());
  EXPECT_TRUE(input.Sample(1103));
  EXPECT_TRUE(input.Pending());
  EXPECT_FALSE(input.Arm(1200, steps));
  EXPECT_TRUE(input.Sample(1302));
  EXPECT_FALSE(input.Sample(2000));
  EXPECT_FALSE(input.Arm(3000, steps));
  bn::core::InputEvent event;
  ASSERT_TRUE(input.Next(event));
  EXPECT_EQ(event.timeUs, 1103U);
  EXPECT_TRUE(input.Pending());
  EXPECT_EQ(event.kind, InputEventKind::kPress);
  ASSERT_TRUE(input.Next(event));
  EXPECT_EQ(event.timeUs, 1302U);
  EXPECT_FALSE(input.Pending());
  EXPECT_EQ(event.kind, InputEventKind::kRelease);
  EXPECT_FALSE(input.Next(event));
  EXPECT_EQ(input.LateUs(), 3U);
  EXPECT_TRUE(input.Idle());
  EXPECT_TRUE(input.Arm(4000, steps));
}

TEST(TimedInput, RejectsInvalidSchedulesAndDeliversOverdueEventsInOrder) {
  TimedInput input;
  std::array<TimedInput::Step, TimedInput::kCapacity + 1> tooMany{};
  EXPECT_FALSE(input.Arm(5, tooMany));
  EXPECT_FALSE(input.Arm(5, {}));
  std::array steps = {TimedInput::Step{2, Button::kDown, InputEventKind::kPress},
                      TimedInput::Step{1, Button::kUp, InputEventKind::kPress}};
  EXPECT_FALSE(input.Arm(5, steps));
  steps[1].afterUs = 4;
  ASSERT_TRUE(input.Arm(5, steps));
  ASSERT_TRUE(input.Sample(15));
  bn::core::InputEvent event;
  ASSERT_TRUE(input.Next(event));
  EXPECT_EQ(event.button, Button::kDown);
  EXPECT_EQ(event.timeUs, 15U);
  ASSERT_TRUE(input.Next(event));
  EXPECT_EQ(event.button, Button::kUp);
  EXPECT_EQ(event.timeUs, 15U);
  EXPECT_TRUE(input.Idle());
}

}  // namespace
