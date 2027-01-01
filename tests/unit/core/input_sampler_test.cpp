#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "core/input.h"
#include "core/power.h"

namespace {

using bn::core::Button;
using bn::core::ButtonBit;
using bn::core::ButtonSet;
using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::core::InputSampler;

constexpr ButtonSet kNone = 0;
constexpr ButtonSet kDown = ButtonBit(Button::kDown);
constexpr ButtonSet kBack = ButtonBit(Button::kBack);
constexpr ButtonSet kPower = ButtonBit(Button::kPower);

// Passes readings 5 ms apart to the sampler, starting at `timeUs`, and returns
// the events.
std::vector<InputEvent> Feed(InputSampler& sampler, std::uint64_t& timeUs, std::initializer_list<ButtonSet> readings) {
  std::vector<InputEvent> events;
  for (const ButtonSet reading : readings) {
    for (const InputEvent& event : sampler.Sample(reading, timeUs)) {
      events.push_back(event);
    }
    timeUs += 5'000;
  }
  return events;
}

TEST(InputSampler, ReportsAPressOnceTwoReadingsAgreeDatedFromTheFirst) {
  InputSampler sampler;
  std::uint64_t time = 100'000;
  EXPECT_TRUE(Feed(sampler, time, {kNone, kNone}).empty());

  EXPECT_TRUE(Feed(sampler, time, {kDown}).empty());
  EXPECT_EQ(sampler.Down(), kNone);

  // The second reading confirms the press. The event has the time of the first
  // reading.
  const std::vector<InputEvent> events = Feed(sampler, time, {kDown});
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].kind, InputEventKind::kPress);
  EXPECT_EQ(events[0].button, Button::kDown);
  EXPECT_EQ(events[0].timeUs, 110'000u);
  EXPECT_EQ(sampler.Down(), kDown);

  EXPECT_TRUE(Feed(sampler, time, {kDown, kDown, kDown}).empty());
}

TEST(InputSampler, ReportsTheReleaseTheSameWay) {
  InputSampler sampler;
  std::uint64_t time = 0;
  Feed(sampler, time, {kNone, kNone, kDown, kDown, kDown});  // Down from 10 ms, accepted at 15 ms.

  const std::vector<InputEvent> events = Feed(sampler, time, {kNone, kNone});
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].kind, InputEventKind::kRelease);
  EXPECT_EQ(events[0].button, Button::kDown);
  EXPECT_EQ(events[0].timeUs, 25'000u);
  EXPECT_EQ(sampler.Down(), kNone);
}

TEST(InputSampler, IgnoresReadingsThatDoNotSettle) {
  // A bouncing contact, or a reading of an analog pin between two levels, which
  // can look like another button.
  InputSampler sampler;
  std::uint64_t time = 0;
  EXPECT_TRUE(Feed(sampler, time, {kNone, kBack, kNone, kDown, kBack, kNone, kNone}).empty());
  EXPECT_EQ(sampler.Down(), kNone);

  // The press has the time of the first of the two equal readings, not of the
  // noise before them.
  const std::vector<InputEvent> events = Feed(sampler, time, {kBack, kDown, kDown});
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].button, Button::kDown);
  EXPECT_EQ(events[0].timeUs, 40'000u);
}

TEST(InputSampler, CanNeedMoreOrFewerReadingsToAgree) {
  InputSampler immediate(1);
  std::uint64_t time = 2'000;
  std::vector<InputEvent> events = Feed(immediate, time, {kNone, kDown});
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].timeUs, 7'000u);

  InputSampler careful(4);
  time = 0;
  EXPECT_TRUE(Feed(careful, time, {kNone, kNone, kNone, kNone, kDown, kDown, kDown}).empty());
  events = Feed(careful, time, {kDown});
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].timeUs, 20'000u);

  // The sampler treats 0 as 1.
  InputSampler zero(0);
  time = 0;
  EXPECT_EQ(Feed(zero, time, {kNone, kDown}).size(), 1u);
}

TEST(InputSampler, HandlesSeveralButtonsAtOnce) {
  InputSampler sampler;
  std::uint64_t time = 0;
  const auto both = static_cast<ButtonSet>(kDown | kPower);
  std::vector<InputEvent> events = Feed(sampler, time, {kNone, kNone, both, both});
  ASSERT_EQ(events.size(), 2u);
  // In the order of the Button values.
  EXPECT_EQ(events[0].button, Button::kDown);
  EXPECT_EQ(events[1].button, Button::kPower);
  EXPECT_EQ(events[0].kind, InputEventKind::kPress);
  EXPECT_EQ(events[1].kind, InputEventKind::kPress);

  const auto next = static_cast<ButtonSet>(kPower | kBack);
  events = Feed(sampler, time, {next, next});
  ASSERT_EQ(events.size(), 2u);
  EXPECT_EQ(events[0].button, Button::kBack);
  EXPECT_EQ(events[0].kind, InputEventKind::kPress);
  EXPECT_EQ(events[1].button, Button::kDown);
  EXPECT_EQ(events[1].kind, InputEventKind::kRelease);
  EXPECT_EQ(sampler.Down(), next);
}

TEST(InputSampler, ReportsAHoldOnceForEachLongPress) {
  InputSampler sampler(2, 50'000);  // A hold after 50 ms.
  std::uint64_t time = 990'000;
  std::vector<InputEvent> events = Feed(sampler, time, {kNone, kNone, kPower, kPower});  // Pressed at 1.000 s.
  ASSERT_EQ(events.size(), 1u);

  // The readings from 1.010 s to 1.045 s are too early for a hold.
  EXPECT_TRUE(Feed(sampler, time, {kPower, kPower, kPower, kPower, kPower, kPower, kPower, kPower}).empty());
  // The reading at 1.050 s completes the hold.
  events = Feed(sampler, time, {kPower});
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].kind, InputEventKind::kHold);
  EXPECT_EQ(events[0].button, Button::kPower);
  EXPECT_EQ(events[0].timeUs, 1'050'000u);
  EXPECT_TRUE(Feed(sampler, time, {kPower, kPower, kPower, kPower}).empty());

  // A new press can become a new hold.
  events = Feed(sampler, time, {kNone, kNone, kPower, kPower});
  ASSERT_EQ(events.size(), 2u);
  EXPECT_EQ(events[0].kind, InputEventKind::kRelease);
  EXPECT_EQ(events[1].kind, InputEventKind::kPress);
  const std::uint64_t pressedAgain = events[1].timeUs;
  time = pressedAgain + 60'000;
  events = Feed(sampler, time, {kPower});
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].kind, InputEventKind::kHold);
  EXPECT_EQ(events[0].timeUs, pressedAgain + 50'000);
}

TEST(InputSampler, IgnoresAButtonDownFromBeforeTheFirstReadingsUntilItIsReleased) {
  // The Power button that started or woke the device is still down. It produces
  // no press, and no hold, however long it stays down.
  InputSampler sampler(2, 50'000);
  std::uint64_t time = 0;
  EXPECT_TRUE(Feed(sampler, time,
                   {kPower, kPower, kPower, kPower, kPower, kPower, kPower, kPower, kPower, kPower, kPower, kPower,
                    kPower, kPower})
                  .empty());
  EXPECT_EQ(sampler.Down(), kPower);
  EXPECT_TRUE(sampler.Settled());

  // Another button works as usual.
  const auto both = static_cast<ButtonSet>(kDown | kPower);
  std::vector<InputEvent> events = Feed(sampler, time, {both, both, kPower, kPower});  // From 70 ms.
  ASSERT_EQ(events.size(), 2u);
  EXPECT_EQ(events[0].button, Button::kDown);
  EXPECT_EQ(events[0].kind, InputEventKind::kPress);
  EXPECT_EQ(events[1].button, Button::kDown);
  EXPECT_EQ(events[1].kind, InputEventKind::kRelease);

  // Its release produces no event either.
  EXPECT_TRUE(Feed(sampler, time, {kNone, kNone}).empty());
  EXPECT_EQ(sampler.Down(), kNone);

  // The next press counts, and can become a hold.
  events = Feed(sampler, time, {kPower, kPower});  // From 100 ms.
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].button, Button::kPower);
  EXPECT_EQ(events[0].kind, InputEventKind::kPress);
  EXPECT_EQ(events[0].timeUs, 100'000u);
  time = 160'000;
  events = Feed(sampler, time, {kPower});
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].kind, InputEventKind::kHold);
  EXPECT_EQ(events[0].timeUs, 150'000u);
}

TEST(InputSampler, NeverReportsAShortPressAsAHold) {
  InputSampler sampler(2, 50'000);
  std::uint64_t time = 0;
  std::vector<InputEvent> events = Feed(sampler, time, {kNone, kNone, kDown, kDown, kDown, kNone, kNone});
  ASSERT_EQ(events.size(), 2u);
  EXPECT_EQ(events[1].kind, InputEventKind::kRelease);
  time += 200'000;
  EXPECT_TRUE(Feed(sampler, time, {kNone, kNone}).empty());
}

TEST(InputSampler, FitsAPressAndAHoldOfEveryButtonInOneSample) {
  InputSampler sampler(1, 0);  // One reading is enough for a press and for a hold.
  EXPECT_EQ(sampler.Sample(kNone, 0).count, 0u);
  const auto all = static_cast<ButtonSet>((1U << bn::core::kButtonCount) - 1);
  const InputSampler::Events events = sampler.Sample(all, 5);
  EXPECT_EQ(events.count, 2 * bn::core::kButtonCount);
  EXPECT_EQ(events.end() - events.begin(), static_cast<std::ptrdiff_t>(2 * bn::core::kButtonCount));
}

TEST(InputSampler, ReportsWhetherTheLatestReadingMatchesTheAcceptedState) {
  InputSampler sampler;  // Two readings must agree.
  std::uint64_t time = 0;
  EXPECT_TRUE(sampler.Settled()) << "no button down, and no reading yet";
  (void)Feed(sampler, time, {kNone, kNone});
  EXPECT_TRUE(sampler.Settled());
  (void)Feed(sampler, time, {kDown});
  EXPECT_FALSE(sampler.Settled());
  EXPECT_EQ(sampler.Down(), 0);
  EXPECT_EQ(Feed(sampler, time, {kDown}).size(), 1u);
  EXPECT_TRUE(sampler.Settled());
  EXPECT_NE(sampler.Down(), 0);
  // A single reading without the button does not confirm a release.
  EXPECT_TRUE(Feed(sampler, time, {kNone}).empty());
  EXPECT_FALSE(sampler.Settled());
  EXPECT_TRUE(Feed(sampler, time, {kDown}).empty());
  EXPECT_TRUE(sampler.Settled());
}

TEST(PowerMode, HasANameForEachMode) {
  EXPECT_STREQ(bn::core::PowerModeName(bn::core::PowerMode::kAwake), "awake");
  EXPECT_STREQ(bn::core::PowerModeName(bn::core::PowerMode::kLightSleep), "light");
  EXPECT_STREQ(bn::core::PowerModeName(bn::core::PowerMode::kLowClock), "clock");
  EXPECT_STREQ(bn::core::PowerModeName(static_cast<bn::core::PowerMode>(bn::core::kPowerModes)), "awake");
}

TEST(ButtonBit, AssignsEachButtonItsOwnBit) {
  ButtonSet seen = 0;
  for (std::size_t i = 0; i < bn::core::kButtonCount; ++i) {
    const ButtonSet bit = ButtonBit(static_cast<Button>(i));
    EXPECT_EQ(seen & bit, 0);
    seen = static_cast<ButtonSet>(seen | bit);
  }
  EXPECT_EQ(seen, 0x7F);
}

}  // namespace
