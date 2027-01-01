#include "desktop/window_input.h"

#include <gtest/gtest.h>

#include <vector>

#include "input_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::core::Button;
using bn::core::ButtonBit;
using bn::core::ButtonSet;
using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::hw::WindowInput;

std::vector<InputEvent> Drain(WindowInput& input) {
  std::vector<InputEvent> events;
  InputEvent event{};
  while (input.Next(event)) {
    events.push_back(event);
  }
  return events;
}

struct InputFixture {
  bn::test::FakeClock clock;
  bn::test::FakeInput script;
  WindowInput input{clock, script};
};

TEST(WindowInput, ReportsAPressAndAReleaseAtTheTimesTheyHappened) {
  InputFixture f;
  EXPECT_TRUE(f.input.Start());
  EXPECT_TRUE(f.script.started);

  f.input.Hold(ButtonBit(Button::kDown), 1'000);
  f.input.Hold(0, 81'000);
  f.clock.now = 90'000;
  const std::vector<InputEvent> events = Drain(f.input);
  ASSERT_EQ(events.size(), 2u);
  EXPECT_EQ(events[0].kind, InputEventKind::kPress);
  EXPECT_EQ(events[0].button, Button::kDown);
  EXPECT_EQ(events[0].timeUs, 1'000u);
  EXPECT_EQ(events[1].kind, InputEventKind::kRelease);
  EXPECT_EQ(events[1].button, Button::kDown);
  EXPECT_EQ(events[1].timeUs, 81'000u);
}

TEST(WindowInput, ReportsAFingerAfterWhatTheButtonsHeldBeforeItDid) {
  InputFixture f;
  const auto finger = [](InputEventKind kind, std::uint16_t across, std::uint64_t timeUs) {
    return InputEvent{.timeUs = timeUs, .button = Button::kConfirm, .kind = kind, .across = across, .down = 500};
  };
  f.input.Finger(finger(InputEventKind::kTouch, 800, 500));  // The input ignores a finger before Start().
  EXPECT_TRUE(f.input.Start());
  f.input.TakeTouches();
  f.input.Hold(ButtonBit(Button::kRight), 1'000);
  f.input.Finger(finger(InputEventKind::kTouch, 800, 2'000));
  f.input.Finger(finger(InputEventKind::kTouchMove, 700, 2'500));
  // This time is earlier than that of the last event, so the input uses the
  // last event's time.
  f.input.Finger(finger(InputEventKind::kTouchLift, 700, 2'400));
  f.clock.now = 10'000;
  const std::vector<InputEvent> events = Drain(f.input);
  ASSERT_EQ(events.size(), 4u);
  EXPECT_EQ(events[0].kind, InputEventKind::kPress);
  EXPECT_EQ(events[1].kind, InputEventKind::kTouch);
  EXPECT_EQ(events[1].timeUs, 2'000u);
  EXPECT_EQ(events[1].across, 800);
  EXPECT_EQ(events[1].down, 500);
  EXPECT_EQ(events[2].kind, InputEventKind::kTouchMove);
  EXPECT_EQ(events[2].across, 700);
  EXPECT_EQ(events[3].kind, InputEventKind::kTouchLift);
  EXPECT_EQ(events[3].timeUs, 2'500u);
}

TEST(WindowInput, IgnoresAFingerThatLandedBeforeTheApplicationTakesTouches) {
  InputFixture f;
  const auto finger = [&f](InputEventKind kind, std::uint64_t timeUs) {
    f.input.Finger({.timeUs = timeUs, .button = Button::kConfirm, .kind = kind, .across = 800, .down = 500});
  };
  EXPECT_TRUE(f.input.Start());
  EXPECT_FALSE(f.script.takesTouches);
  finger(InputEventKind::kTouch, 1'000);
  f.input.TakeTouches();
  EXPECT_TRUE(f.script.takesTouches) << "the script has fingers of its own";
  finger(InputEventKind::kTouchMove, 2'000);
  finger(InputEventKind::kTouchLift, 3'000);
  f.clock.now = 5'000;
  EXPECT_TRUE(Drain(f.input).empty());
  finger(InputEventKind::kTouch, 6'000);
  finger(InputEventKind::kTouchLift, 7'000);
  f.clock.now = 10'000;
  EXPECT_EQ(Drain(f.input).size(), 2u);
  // After another Start(), the input again ignores fingers.
  EXPECT_TRUE(f.input.Start());
  finger(InputEventKind::kTouch, 11'000);
  EXPECT_TRUE(Drain(f.input).empty());
}

TEST(WindowInput, ReportsAHoldOnceAButtonHasBeenDownLongEnough) {
  InputFixture f;
  ASSERT_TRUE(f.input.Start());
  f.input.Hold(ButtonBit(Button::kPower), 1'000'000);
  f.clock.now = 1'000'000;
  ASSERT_EQ(Drain(f.input).size(), 1u);

  // The press is not long enough for a hold yet.
  f.clock.now = 1'599'999;
  EXPECT_TRUE(Drain(f.input).empty());

  // The time of the hold depends only on the press, even if the input notices
  // the hold late.
  f.clock.now = 1'750'000;
  std::vector<InputEvent> events = Drain(f.input);
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].kind, InputEventKind::kHold);
  EXPECT_EQ(events[0].button, Button::kPower);
  EXPECT_EQ(events[0].timeUs, 1'600'000u);

  // The input reports one hold for each press.
  f.clock.now = 3'000'000;
  EXPECT_TRUE(Drain(f.input).empty());
  f.input.Hold(0, 3'000'000);
  events = Drain(f.input);
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].kind, InputEventKind::kRelease);
}

TEST(WindowInput, BeginsEachRunAsADeviceStartsIgnoringAButtonHeldAcrossTheStart) {
  InputFixture f;
  ASSERT_TRUE(f.input.Start());
  // A hold of Power wakes the sleeping device.
  f.input.Hold(ButtonBit(Button::kPower), 1'000'000);
  f.clock.now = 1'700'000;
  std::vector<InputEvent> events = Drain(f.input);
  ASSERT_EQ(events.size(), 2u);
  EXPECT_EQ(events[1].kind, InputEventKind::kHold);
  // Down is pressed and released before the new run reads any event.
  f.input.Hold(static_cast<ButtonSet>(ButtonBit(Button::kPower) | ButtonBit(Button::kDown)), 1'800'000);
  f.input.Hold(ButtonBit(Button::kPower), 1'900'000);

  // The new run does not get the events that the last one left, and Told()
  // returns no button. Power is still down, but the run gets no press and no
  // hold for it.
  ASSERT_TRUE(f.input.Start());
  EXPECT_EQ(f.input.Told(), ButtonSet{0});
  f.clock.now = 3'000'000;
  EXPECT_TRUE(Drain(f.input).empty());

  // The run gets no event for the release of Power. The next press of Power is
  // an event again.
  f.input.Hold(0, 3'000'000);
  EXPECT_TRUE(Drain(f.input).empty());
  f.input.Hold(ButtonBit(Button::kPower), 3'500'000);
  f.clock.now = 3'500'000;
  events = Drain(f.input);
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].kind, InputEventKind::kPress);
  EXPECT_EQ(events[0].button, Button::kPower);
}

TEST(WindowInput, AcceptsNoInputBeforeItHasStarted) {
  InputFixture f;
  f.input.Hold(ButtonBit(Button::kConfirm), 1'000);
  InputEvent event{};
  EXPECT_FALSE(f.input.Next(event));

  ASSERT_TRUE(f.input.Start());
  f.clock.now = 2'000'000;
  EXPECT_TRUE(Drain(f.input).empty());
  // A button that was down before the start does not count as down, so its
  // release is not an event.
  f.input.Hold(0, 2'000'000);
  EXPECT_TRUE(Drain(f.input).empty());
}

TEST(WindowInput, ReturnsTheWindowsAndTheScriptsEventsOldestFirst) {
  InputFixture f;
  ASSERT_TRUE(f.input.Start());
  f.script.Press(Button::kDown, 2'000);
  f.script.Release(Button::kDown, 6'000);
  f.input.Hold(ButtonBit(Button::kLeft), 1'000);
  f.input.Hold(0, 4'000);
  f.input.Hold(ButtonBit(Button::kRight), 8'000);
  f.clock.now = 10'000;

  const std::vector<InputEvent> events = Drain(f.input);
  ASSERT_EQ(events.size(), 5u);
  EXPECT_EQ(events[0].button, Button::kLeft);
  EXPECT_EQ(events[0].timeUs, 1'000u);
  EXPECT_EQ(events[1].button, Button::kDown);
  EXPECT_EQ(events[1].timeUs, 2'000u);
  EXPECT_EQ(events[2].button, Button::kLeft);
  EXPECT_EQ(events[2].timeUs, 4'000u);
  EXPECT_EQ(events[3].button, Button::kDown);
  EXPECT_EQ(events[3].timeUs, 6'000u);
  EXPECT_EQ(events[4].button, Button::kRight);
  EXPECT_EQ(events[4].timeUs, 8'000u);
}

TEST(WindowInput, ReportsWhichButtonsTheApplicationHasBeenToldAreDown) {
  InputFixture f;
  ASSERT_TRUE(f.input.Start());
  f.script.Press(Button::kBack, 2'000);
  f.input.Hold(ButtonBit(Button::kUp), 1'000);
  // Told() returns no button until the application has read the events.
  EXPECT_EQ(f.input.Told(), 0);

  f.clock.now = 3'000;
  InputEvent event{};
  ASSERT_TRUE(f.input.Next(event));
  EXPECT_EQ(f.input.Told(), ButtonBit(Button::kUp));
  ASSERT_TRUE(f.input.Next(event));
  EXPECT_EQ(f.input.Told(), static_cast<ButtonSet>(ButtonBit(Button::kUp) | ButtonBit(Button::kBack)));

  // A button stays down after a hold, until its release.
  f.clock.now = 700'000;
  ASSERT_TRUE(f.input.Next(event));
  EXPECT_EQ(event.kind, InputEventKind::kHold);
  EXPECT_EQ(f.input.Told(), static_cast<ButtonSet>(ButtonBit(Button::kUp) | ButtonBit(Button::kBack)));
  f.input.Hold(0, 700'000);
  ASSERT_TRUE(f.input.Next(event));
  EXPECT_EQ(f.input.Told(), ButtonBit(Button::kBack));
}

TEST(WindowInput, ReleasesEveryButtonTogether) {
  InputFixture f;
  ASSERT_TRUE(f.input.Start());
  f.input.Hold(ButtonBit(Button::kUp), 1'000);
  f.input.Hold(static_cast<ButtonSet>(ButtonBit(Button::kUp) | ButtonBit(Button::kBack)), 2'000);
  f.input.Hold(0, 5'000);
  f.clock.now = 5'000;

  const std::vector<InputEvent> events = Drain(f.input);
  ASSERT_EQ(events.size(), 4u);
  int releases = 0;
  for (const InputEvent& event : events) {
    if (event.kind == InputEventKind::kRelease) {
      ++releases;
      EXPECT_EQ(event.timeUs, 5'000u);
    }
  }
  EXPECT_EQ(releases, 2);
  EXPECT_EQ(f.input.Told(), 0);
}

TEST(WindowInput, NeverDatesAnEventBeforeOneItHasAlreadyReturned) {
  InputFixture f;
  ASSERT_TRUE(f.input.Start());
  f.input.Hold(ButtonBit(Button::kRight), 50'000);
  // The release has an earlier time than the press, which is possible if the
  // times come from two readings of the clock. WindowInput gives the release
  // the time of the press, and reports no hold.
  f.input.Hold(0, 40'000);
  f.clock.now = 60'000;

  const std::vector<InputEvent> events = Drain(f.input);
  ASSERT_EQ(events.size(), 2u);
  EXPECT_EQ(events[0].kind, InputEventKind::kPress);
  EXPECT_EQ(events[1].kind, InputEventKind::kRelease);
  EXPECT_EQ(events[1].timeUs, 50'000u);
}

TEST(WindowInput, DropsEventsItHasNoRoomFor) {
  InputFixture f;
  ASSERT_TRUE(f.input.Start());
  for (std::uint64_t i = 0; i < WindowInput::kQueued; ++i) {
    f.input.Hold(i % 2 == 0 ? ButtonBit(Button::kDown) : ButtonSet{0}, 1'000 + i);
  }
  f.input.Hold(ButtonBit(Button::kUp), 9'000);
  f.clock.now = 10'000;

  const std::vector<InputEvent> events = Drain(f.input);
  ASSERT_EQ(events.size(), WindowInput::kQueued);
  EXPECT_EQ(events.back().button, Button::kDown);
}

}  // namespace
