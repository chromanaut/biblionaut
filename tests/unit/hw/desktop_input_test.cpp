#include <gtest/gtest.h>

#include "core/input.h"
#include "core/power.h"
#include "desktop/scripted_input.h"
#include "desktop/sim_power.h"
#include "devices.h"
#include "hw/desktop.h"
#include "input_fakes.h"
#include "trace_fakes.h"

namespace bn::hw {
namespace {

using core::Button;
using core::InputEvent;
using core::InputEventKind;

TEST(DesktopInput, HoldsToWakeAndUsesTheMenuWhenPowerIsWakeOnly) {
  test::FakeInput source;
  DesktopInput input(source, kT5Config.traits.power);
  ASSERT_TRUE(input.Start());
  input.TakeTouches();
  EXPECT_TRUE(source.takesTouches);
  source.PressAndHold(Button::kPower, 0);
  source.Release(Button::kPower, 1);
  source.Press(Button::kDown, 2);
  InputEvent event{};
  ASSERT_TRUE(input.Next(event));
  EXPECT_EQ(event.button, Button::kDown);
  EXPECT_FALSE(input.Next(event));
  EXPECT_STREQ(input.SleepHelp(), "Choose Sleep in the book menu or in Settings.");
  EXPECT_STREQ(input.WakeHelp(), "Hold Power to wake the device.");

  SystemSimPower().Sleep();
  source.PressAndHold(Button::kConfirm, 3);
  source.Press(Button::kPower, 4);
  source.Release(Button::kPower, 5);
  EXPECT_FALSE(input.PollWake());
  EXPECT_TRUE(SystemSimPower().Asleep());
  source.PressAndHold(Button::kPower, 6);
  EXPECT_TRUE(input.PollWake());
  EXPECT_FALSE(SystemSimPower().Asleep());
}

TEST(DesktopInput, APressWakesWithoutWaitingForAHold) {
  test::FakeInput source;
  DesktopInput input(source, kPaperS3Config.traits.power);
  ASSERT_TRUE(input.Start());
  EXPECT_STREQ(input.SleepHelp(), "Choose Sleep in the book menu or in Settings.");
  EXPECT_STREQ(input.WakeHelp(), "Press Power to wake the device.");
  source.Press(Button::kDown, 0);
  source.Release(Button::kPower, 1);
  EXPECT_FALSE(input.PollWake());
  source.Press(Button::kPower, 2);
  EXPECT_TRUE(input.PollWake());
}

TEST(DesktopInput, AReadableKeyDoesNotPutTheNewRunBackToSleep) {
  test::FakeClock clock;
  ScriptedInput script(clock, "0:power:800,900:down,1100:power:800");
  DesktopInput input(script, {.key = core::PowerKey::kReadable, .wake = core::WakeGesture::kPress});
  ASSERT_TRUE(input.Start());
  EXPECT_STREQ(input.SleepHelp(), "Hold Power to sleep.");
  ASSERT_TRUE(input.PollWake());
  ASSERT_TRUE(input.Start());
  clock.now += 2'000'000;
  InputEvent event{};
  ASSERT_TRUE(input.Next(event));
  EXPECT_EQ(event.button, Button::kDown);
  ASSERT_TRUE(input.Next(event));
  EXPECT_EQ(event.kind, InputEventKind::kRelease);
  for (const auto kind : {InputEventKind::kPress, InputEventKind::kHold, InputEventKind::kRelease}) {
    ASSERT_TRUE(input.Next(event));
    EXPECT_EQ(event.button, Button::kPower);
    EXPECT_EQ(event.kind, kind);
  }
  EXPECT_FALSE(input.Next(event));
}

}  // namespace
}  // namespace bn::hw
