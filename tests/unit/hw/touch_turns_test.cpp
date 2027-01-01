#include "hw/touch_turns.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <tuple>

#include "hw/debounced_menu_key.h"
#include "hw/drawn_key_touch.h"
#include "hw/touch_contact.h"
#include "hw/touch_gate.h"
#include "metalio4/touch.h"
#include "metalio4plus/touch.h"
#include "t5/touch.h"

namespace {

using bn::core::Button;
using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::hw::ParseTouchReport;
using bn::hw::PlaceOnPage;
using bn::hw::TouchContact;
using bn::hw::TouchFrame;
using bn::hw::TouchGate;
using bn::hw::TouchReport;
using bn::hw::TouchTrail;

TEST(TouchTurns, ReadsAFreshReportsFirstPointLowByteFirst) {
  // A new report with one point: track 0, x 0x0123, y 0x0345, the size, and a
  // reserved byte.
  const std::array<std::uint8_t, 9> bytes = {0x81, 0x00, 0x23, 0x01, 0x45, 0x03, 0x10, 0x00, 0x00};
  const TouchReport report = ParseTouchReport(bytes);
  EXPECT_TRUE(report.fresh);
  EXPECT_EQ(report.points, 1);
  EXPECT_EQ(report.x, 0x0123);
  EXPECT_EQ(report.y, 0x0345);
}

TEST(TouchTurns, AReportOfNoFingersIsTheTouchEnding) {
  const std::array<std::uint8_t, 9> bytes = {0x80, 0x00, 0x23, 0x01, 0x45, 0x03, 0x10, 0x00, 0x00};
  const TouchReport report = ParseTouchReport(bytes);
  EXPECT_TRUE(report.fresh);
  EXPECT_EQ(report.points, 0);
  EXPECT_EQ(report.x, 0);
}

TEST(TouchTurns, ReadsThePanelsOwnKeyOnlyFromAFreshReport) {
  const std::array<std::uint8_t, 9> key = {0x90, 0, 0, 0, 0, 0, 0, 0, 0};
  EXPECT_TRUE(ParseTouchReport(key).key);
  EXPECT_EQ(ParseTouchReport(key).points, 0);
  const std::array<std::uint8_t, 9> noKey = {0x80, 0, 0, 0, 0, 0, 0, 0, 0};
  EXPECT_FALSE(ParseTouchReport(noKey).key);
  const std::array<std::uint8_t, 9> stale = {0x10, 0, 0, 0, 0, 0, 0, 0, 0};
  EXPECT_FALSE(ParseTouchReport(stale).key);
}

TEST(TouchTurns, ReadsAReportNotYetReadyOrTooShortAsNotFresh) {
  const std::array<std::uint8_t, 9> stale = {0x01, 0x00, 0x23, 0x01, 0x45, 0x03, 0x10, 0x00, 0x00};
  EXPECT_FALSE(ParseTouchReport(stale).fresh);
  const std::array<std::uint8_t, 8> few = {0x81, 0x00, 0x23, 0x01, 0x45, 0x03, 0x10, 0x00};
  EXPECT_FALSE(ParseTouchReport(few).fresh);
}

TEST(TouchTurns, PlacesAPointOnThePageAsReadWhicheverWayThePanelLies) {
  // The point is at a quarter of the panel's x and at three quarters of its y.
  const TouchFrame straight{.xMax = 400, .yMax = 800};
  EXPECT_EQ(PlaceOnPage(100, 600, straight).across, 250);
  EXPECT_EQ(PlaceOnPage(100, 600, straight).down, 750);
  const TouchFrame swapped{.xMax = 400, .yMax = 800, .swap = true};
  EXPECT_EQ(PlaceOnPage(100, 600, swapped).across, 750);
  EXPECT_EQ(PlaceOnPage(100, 600, swapped).down, 250);
  const TouchFrame flipped{.xMax = 400, .yMax = 800, .flipAcross = true, .flipDown = true};
  EXPECT_EQ(PlaceOnPage(100, 600, flipped).across, 750);
  EXPECT_EQ(PlaceOnPage(100, 600, flipped).down, 250);
}

TEST(TouchTurns, ClampsAPointPastThePanelToItsEdge) {
  const TouchFrame frame{.xMax = 400, .yMax = 800};
  EXPECT_EQ(PlaceOnPage(500, 900, frame).across, 1000);
  EXPECT_EQ(PlaceOnPage(500, 900, frame).down, 1000);
  EXPECT_EQ(PlaceOnPage(10, 10, TouchFrame{}).across, 0);
}

TEST(T5Touch, SendsTheMenuTapOnlyOnReleaseBeforeAHold) {
  TouchGate gate;
  gate.Open();
  bn::hw::T5Touch touch(gate);
  const TouchReport key{.fresh = true, .key = true};
  const TouchReport up{.fresh = true};
  EXPECT_FALSE(touch.Read(key, {}, 0));
  EXPECT_FALSE(touch.Read({}, {}, 5'000));
  EXPECT_FALSE(touch.Read(key, {}, 200'000));
  EXPECT_FALSE(touch.Read({}, {}, bn::core::kHoldUs - 2));
  // The controller reports the release once. The release settles only after the
  // hold's time, but its own time is that of the report.
  constexpr auto kReleased = bn::core::kHoldUs - 1;
  EXPECT_FALSE(touch.Read(up, {}, kReleased));
  const InputEvent tap = touch.Read({}, {}, kReleased + TouchContact::kLiftUs).value_or(InputEvent{});
  EXPECT_EQ(tap.kind, InputEventKind::kBezelTap);
  EXPECT_EQ(tap.timeUs, kReleased);
  EXPECT_FALSE(touch.Read(up, {}, 2 * bn::core::kHoldUs));
}

TEST(T5Touch, SendsOneHoldAndNoTapEvenWhenTheKeyStaysDown) {
  TouchGate gate;
  gate.Open();
  bn::hw::T5Touch touch(gate);
  const TouchReport key{.fresh = true, .key = true};
  const TouchReport up{.fresh = true};
  constexpr auto kHold = bn::core::kHoldUs;
  EXPECT_FALSE(touch.Read(key, {}, 0));
  EXPECT_FALSE(touch.Read(key, {}, kHold - 1));
  const InputEvent hold = touch.Read(key, {}, kHold).value_or(InputEvent{});
  EXPECT_EQ(hold.kind, InputEventKind::kBezelHold);
  EXPECT_FALSE(touch.Read({}, {}, 2 * kHold));
  EXPECT_FALSE(touch.Read(key, {}, 3 * kHold));
  EXPECT_FALSE(touch.Read(up, {}, 4 * kHold));
  EXPECT_FALSE(touch.Read({}, {}, (4 * kHold) + TouchContact::kLiftUs));
  EXPECT_FALSE(touch.Read(key, {}, 5 * kHold));
  // A hold counts even if there was no reading between the press and the
  // release.
  EXPECT_FALSE(touch.Read(up, {}, 6 * kHold));
  EXPECT_EQ(touch.Read({}, {}, (6 * kHold) + TouchContact::kLiftUs).value_or(InputEvent{}).kind,
            InputEventKind::kBezelHold);
}

TEST(T5Touch, SendsTheHoldBeforeTheReleaseWhenTheControllerReportsOnlyThePress) {
  TouchGate gate;
  gate.Open();
  bn::hw::T5Touch touch(gate);
  const TouchReport key{.fresh = true, .key = true};
  const TouchReport up{.fresh = true};
  constexpr auto kHold = bn::core::kHoldUs;
  EXPECT_FALSE(touch.Read(key, {}, 0));
  EXPECT_FALSE(touch.Read({}, {}, kHold - 1));
  const InputEvent hold = touch.Read({}, {}, kHold).value_or(InputEvent{});
  EXPECT_EQ(hold.kind, InputEventKind::kBezelHold);
  EXPECT_EQ(hold.timeUs, kHold);
  EXPECT_FALSE(touch.Read({}, {}, 2 * kHold));
  EXPECT_FALSE(touch.Read(up, {}, 3 * kHold));
  EXPECT_FALSE(touch.Read({}, {}, (3 * kHold) + TouchContact::kLiftUs));
  // The next press is a separate gesture.
  EXPECT_FALSE(touch.Read(key, {}, 4 * kHold));
  EXPECT_FALSE(touch.Read(up, {}, (4 * kHold) + 100'000));
  EXPECT_EQ(touch.Read({}, {}, (4 * kHold) + 100'000 + TouchContact::kLiftUs).value_or(InputEvent{}).kind,
            InputEventKind::kBezelTap);
}

TEST(T5Touch, SendsNoHoldAfterAFingerSlidesFromTheKeyToThePage) {
  TouchGate gate;
  gate.Open();
  bn::hw::T5Touch touch(gate);
  const TouchFrame frame{.xMax = 400, .yMax = 800};
  EXPECT_FALSE(touch.Read({.fresh = true, .key = true}, frame, 0));
  EXPECT_FALSE(touch.Read({.fresh = true, .points = 1, .x = 100, .y = 200}, frame, 20'000));
  EXPECT_FALSE(touch.Read({}, frame, 2 * bn::core::kHoldUs));
}

TEST(T5Touch, CrossingBetweenPageAndKeyDoesNotStartAnotherGesture) {
  TouchGate gate;
  gate.Open();
  bn::hw::T5Touch touch(gate);
  const TouchReport key{.fresh = true, .key = true};
  const TouchReport up{.fresh = true};
  const TouchReport point{.fresh = true, .points = 1, .x = 100, .y = 200};
  const TouchFrame frame{.xMax = 400, .yMax = 800};
  EXPECT_FALSE(touch.Read(key, frame, 0));
  EXPECT_FALSE(touch.Read(point, frame, 20'000));
  EXPECT_FALSE(touch.Read(up, frame, 30'000));
  EXPECT_FALSE(touch.Read({}, frame, 30'000 + TouchContact::kLiftUs));
  const InputEvent down = touch.Read(point, frame, 70'000).value_or(InputEvent{});
  EXPECT_EQ(down.kind, InputEventKind::kTouch);
  EXPECT_EQ(down.across, 250);
  EXPECT_EQ(touch.Read(key, frame, 80'000).value_or(InputEvent{}).kind, InputEventKind::kTouchCancel);
  EXPECT_FALSE(touch.Read(key, frame, 850'000));
  EXPECT_FALSE(touch.Read(up, frame, 900'000));
  EXPECT_FALSE(touch.Read({}, frame, 900'000 + TouchContact::kLiftUs));
}

TEST(T5Touch, FollowsAFingerThroughAMissedScanAndLiftsWhereItWasLastSeen) {
  TouchGate gate;
  gate.Open();
  bn::hw::T5Touch touch(gate);
  const TouchReport up{.fresh = true};
  const TouchReport point{.fresh = true, .points = 1, .x = 100, .y = 200};
  const TouchFrame frame{.xMax = 400, .yMax = 800};
  EXPECT_EQ(touch.Read(point, frame, 0).value_or(InputEvent{}).kind, InputEventKind::kTouch);
  EXPECT_FALSE(touch.Read(up, frame, 10'000));
  EXPECT_FALSE(touch.Read(point, frame, 20'000)) << "the finger never left";
  EXPECT_FALSE(touch.Read(up, frame, 30'000));
  const InputEvent lift = touch.Read({}, frame, 30'000 + TouchContact::kLiftUs).value_or(InputEvent{});
  EXPECT_EQ(lift.kind, InputEventKind::kTouchLift);
  EXPECT_EQ(lift.timeUs, 30'000u);
  EXPECT_EQ(lift.across, 250);
  // Without any report, the finger counts as lifted only after kLostUs.
  EXPECT_TRUE(touch.Read(point, frame, 100'000));
  EXPECT_FALSE(touch.Read({}, frame, 100'000 + TouchContact::kLostUs));
  EXPECT_EQ(touch.Read({}, frame, 100'001 + TouchContact::kLostUs).value_or(InputEvent{}).kind,
            InputEventKind::kTouchLift);
}

TEST(T5Touch, FollowsAFingerAndTheKeyUntilTheLiftSettles) {
  TouchGate gate;
  gate.Open();
  bn::hw::T5Touch touch(gate);
  const TouchReport up{.fresh = true};
  EXPECT_FALSE(touch.Following());
  static_cast<void>(touch.Read({}, {}, 0));
  EXPECT_FALSE(touch.Following());
  std::uint64_t now = 0;
  for (const TouchReport& down : {TouchReport{.fresh = true, .points = 1}, TouchReport{.fresh = true, .key = true}}) {
    now += 1'000'000;
    static_cast<void>(touch.Read(down, {}, now));
    EXPECT_TRUE(touch.Following());
    static_cast<void>(touch.Read({}, {}, now + 5'000));
    EXPECT_TRUE(touch.Following()) << "a quiet reading does not show a lift";
    static_cast<void>(touch.Read(up, {}, now + 10'000));
    EXPECT_TRUE(touch.Following()) << "the lift has not settled";
    static_cast<void>(touch.Read({}, {}, now + 10'000 + TouchContact::kLiftUs));
    EXPECT_FALSE(touch.Following());
  }
}

TEST(T5Touch, IgnoresThePageAndTheKeyUntilTheApplicationTakesTouches) {
  const TouchReport up{.fresh = true};
  const TouchFrame frame{.xMax = 400, .yMax = 800};
  for (const TouchReport& held :
       {TouchReport{.fresh = true, .points = 1, .x = 100, .y = 200}, TouchReport{.fresh = true, .key = true}}) {
    TouchGate gate;
    bn::hw::T5Touch touch(gate);
    EXPECT_FALSE(touch.Read(held, frame, 0));
    EXPECT_FALSE(touch.Read(up, frame, 10'000));
    EXPECT_FALSE(touch.Read({}, frame, 50'000));
    // The finger is down again, and stays down when the application begins to
    // take touches.
    EXPECT_FALSE(touch.Read(held, frame, 60'000));
    gate.Open();
    EXPECT_FALSE(touch.Read(held, frame, 60'000 + bn::core::kHoldUs));
    EXPECT_FALSE(touch.Read(up, frame, 900'000));
    EXPECT_FALSE(touch.Read({}, frame, 950'000));
    EXPECT_FALSE(touch.Read({}, frame, 955'000));
    const auto landed = touch.Read(held, frame, 1'000'000);
    EXPECT_EQ(landed.has_value(), held.points != 0);
    EXPECT_FALSE(touch.Read(up, frame, 1'100'000));
    const InputEvent ended = touch.Read({}, frame, 1'150'000).value_or(InputEvent{});
    EXPECT_EQ(ended.kind, held.key ? InputEventKind::kBezelTap : InputEventKind::kTouchLift);
  }
}

TEST(DebouncedMenuKey, IgnoresStartupAndBounceAndTapsOnlyOnShortRelease) {
  bn::hw::DebouncedMenuKey menu(true);
  EXPECT_FALSE(menu.Read(true, 0));
  EXPECT_FALSE(menu.Read(true, bn::core::kHoldUs));
  EXPECT_FALSE(menu.Read(false, 700'000));
  EXPECT_FALSE(menu.Read(false, 705'000));
  EXPECT_FALSE(menu.Read(true, 710'000));
  EXPECT_FALSE(menu.Read(false, 715'000));
  EXPECT_FALSE(menu.Read(false, 720'000));

  EXPECT_FALSE(menu.Read(true, 800'000));
  EXPECT_FALSE(menu.Read(true, 805'000));
  // The release begins before the threshold of a hold, and settles after it.
  EXPECT_FALSE(menu.Read(false, 1'399'999));
  const InputEvent tap = menu.Read(false, 1'405'000).value_or(InputEvent{});
  EXPECT_EQ(tap.kind, InputEventKind::kBezelTap);
  EXPECT_EQ(tap.timeUs, 1'399'999);
  EXPECT_FALSE(menu.Read(false, 1'410'000));
}

TEST(DebouncedMenuKey, HoldsOnceWithoutOpeningTheMenuAndAcceptsTheNextClick) {
  bn::hw::DebouncedMenuKey menu(true);
  EXPECT_FALSE(menu.Read(false, 0));
  EXPECT_FALSE(menu.Read(false, 5'000));
  EXPECT_FALSE(menu.Read(true, 10'000));
  EXPECT_FALSE(menu.Read(true, 15'000));
  constexpr auto kHoldAt = 10'000 + bn::core::kHoldUs;
  EXPECT_FALSE(menu.Read(true, kHoldAt - 1));
  EXPECT_EQ(menu.Read(true, kHoldAt).value_or(InputEvent{}).kind, InputEventKind::kBezelHold);
  EXPECT_FALSE(menu.Read(true, 2 * kHoldAt));
  EXPECT_FALSE(menu.Read(false, 1'300'000));
  EXPECT_FALSE(menu.Read(false, 1'305'000));
  EXPECT_FALSE(menu.Read(true, 1'400'000));
  EXPECT_FALSE(menu.Read(true, 1'405'000));
  EXPECT_FALSE(menu.Read(false, 1'500'000));
  EXPECT_EQ(menu.Read(false, 1'505'000).value_or(InputEvent{}).kind, InputEventKind::kBezelTap);
}

TEST(DebouncedMenuKey, IsFollowedUntilItHasBeenSeenUpTwice) {
  bn::hw::DebouncedMenuKey menu(true);
  EXPECT_TRUE(menu.Following()) << "nothing has been read yet";
  EXPECT_FALSE(menu.Read(false, 0));
  EXPECT_TRUE(menu.Following());
  EXPECT_FALSE(menu.Read(false, 5'000));
  EXPECT_FALSE(menu.Following());

  EXPECT_FALSE(menu.Read(true, 10'000));
  EXPECT_TRUE(menu.Following()) << "the press may be a bounce";
  EXPECT_FALSE(menu.Read(true, 15'000));
  EXPECT_TRUE(menu.Following());
  EXPECT_FALSE(menu.Read(false, 100'000));
  EXPECT_TRUE(menu.Following()) << "the release has not settled";
  EXPECT_TRUE(menu.Read(false, 105'000));
  EXPECT_FALSE(menu.Following());
}

TEST(DebouncedMenuKey, WithoutALightOpensTheMenuAfterAHoldToo) {
  bn::hw::DebouncedMenuKey menu(false);
  EXPECT_FALSE(menu.Read(false, 0));
  EXPECT_FALSE(menu.Read(false, 5'000));
  EXPECT_FALSE(menu.Read(true, 10'000));
  EXPECT_FALSE(menu.Read(true, 15'000));
  EXPECT_FALSE(menu.Read(true, 10'000 + (2 * bn::core::kHoldUs)));
  EXPECT_FALSE(menu.Read(false, 2'000'000));
  EXPECT_EQ(menu.Read(false, 2'005'000).value_or(InputEvent{}).kind, InputEventKind::kBezelTap);
}

TEST(DrawnKeyTouch, FollowsTheFingerFromTheTopThroughTheBottomOfThePage) {
  bn::hw::DrawnKeyTouch finger(bn::hw::kMetalio4PlusTouch);
  const auto touch = finger.Down(342, 0, 1);
  ASSERT_TRUE(touch);
  EXPECT_EQ(touch.value_or(InputEvent{}).kind, InputEventKind::kTouch);
  EXPECT_EQ(touch.value_or(InputEvent{}).across, 500);
  EXPECT_EQ(touch.value_or(InputEvent{}).down, 0);
  EXPECT_FALSE(finger.Down(100, 1600, 2));
  EXPECT_FALSE(finger.Key());
  const auto move = finger.Down(342, 1216, 3);
  ASSERT_TRUE(move);
  EXPECT_EQ(move.value_or(InputEvent{}).kind, InputEventKind::kTouchMove);
  EXPECT_EQ(move.value_or(InputEvent{}).down, 1000);
  const auto lift = finger.Lift(4);
  ASSERT_TRUE(lift);
  EXPECT_EQ(lift.value_or(InputEvent{}).kind, InputEventKind::kTouchLift);
  EXPECT_EQ(lift.value_or(InputEvent{}).down, 1000);
  EXPECT_FALSE(finger.Lift(5));
}

TEST(DrawnKeyTouch, HoldsOnlyTheDrawnKeyWhereTheFingerLanded) {
  bn::hw::DrawnKeyTouch finger(bn::hw::kMetalio4PlusTouch);
  std::uint16_t x = 0;
  for (const Button key : {Button::kBack, Button::kUp, Button::kDown}) {
    x += 100;
    EXPECT_FALSE(finger.Down(x, 1600, 1));
    EXPECT_EQ(finger.Key(), key);
    EXPECT_FALSE(finger.Down(342, 608, 2));
    EXPECT_EQ(finger.Key(), key);
    EXPECT_FALSE(finger.Lift(3));
    EXPECT_FALSE(finger.IsDown());
    EXPECT_FALSE(finger.Key());
  }
  EXPECT_FALSE(finger.Down(500, 1600, 4));
  EXPECT_FALSE(finger.Key());
  EXPECT_FALSE(finger.Down(342, 608, 5));
  EXPECT_FALSE(finger.Lift(6));
}

TEST(TouchTurns, ATrailReportsWhereAFingerLandsSlidesAndLifts) {
  TouchTrail trail;
  const auto seen = [](const std::optional<InputEvent>& event) {
    return event ? std::optional(std::tuple(event->kind, event->timeUs, event->across, event->down)) : std::nullopt;
  };
  using Seen = std::optional<std::tuple<InputEventKind, std::uint64_t, std::uint16_t, std::uint16_t>>;
  EXPECT_EQ(seen(trail.Lift(5)), Seen{});  // No finger is down.
  EXPECT_EQ(seen(trail.Down({.across = 500, .down = 500}, 10)), Seen({InputEventKind::kTouch, 10, 500, 500}));
  EXPECT_TRUE(trail.IsDown());
  // A finger that is less than kLeastMove from the place of the last event
  // makes no move, even after many such reports.
  constexpr std::uint16_t kLess = TouchTrail::kLeastMove - 1;
  EXPECT_EQ(seen(trail.Down({.across = 500 + kLess, .down = 500 - kLess}, 20)), Seen{});
  EXPECT_EQ(seen(trail.Down({.across = 500 - kLess, .down = 500}, 30)), Seen{});
  // A distance of kLeastMove across or down is a move. The next move is
  // measured from there.
  EXPECT_EQ(seen(trail.Down({.across = 500 + TouchTrail::kLeastMove, .down = 500}, 40)),
            Seen({InputEventKind::kTouchMove, 40, 500 + TouchTrail::kLeastMove, 500}));
  EXPECT_EQ(seen(trail.Down({.across = 500 + TouchTrail::kLeastMove, .down = 500 + kLess}, 50)), Seen{});
  EXPECT_EQ(seen(trail.Down({.across = 506, .down = 500 - TouchTrail::kLeastMove}, 60)),
            Seen({InputEventKind::kTouchMove, 60, 506, 500 - TouchTrail::kLeastMove}));
  // The lift is at the finger's last place, even if that place made no move.
  EXPECT_EQ(seen(trail.Down({.across = 508, .down = 496}, 70)), Seen{});
  EXPECT_EQ(seen(trail.Lift(80)), Seen({InputEventKind::kTouchLift, 80, 508, 496}));
  EXPECT_FALSE(trail.IsDown());
  EXPECT_EQ(seen(trail.Lift(90)), Seen{});
  // The next contact is a new touch, even at the same place.
  EXPECT_EQ(seen(trail.Down({.across = 508, .down = 496}, 100)), Seen({InputEventKind::kTouch, 100, 508, 496}));
}

}  // namespace

TEST(DrawnKeyTouch, FindsTheEInk4sKeysAtTheirPointsAndItsPageAboveThem) {
  bn::hw::DrawnKeyTouch finger(bn::hw::kMetalio4Touch);
  const auto touch = finger.Down(240, 400, 1);
  ASSERT_TRUE(touch);
  EXPECT_EQ(touch.value_or(InputEvent{}).kind, InputEventKind::kTouch);
  EXPECT_EQ(touch.value_or(InputEvent{}).across, 500);
  EXPECT_EQ(touch.value_or(InputEvent{}).down, 500);
  EXPECT_FALSE(finger.Key());
  EXPECT_TRUE(finger.Lift(2));

  struct Case {
    std::uint16_t x;
    Button button;
  };
  for (const Case key : {Case{80, Button::kBack}, Case{240, Button::kDown}, Case{400, Button::kUp}}) {
    EXPECT_FALSE(finger.Down(key.x, 900, 3));
    EXPECT_EQ(finger.Key(), key.button);
    EXPECT_FALSE(finger.Lift(4));
    EXPECT_FALSE(finger.Key());
  }
  // This point is below the page, but not on a key.
  EXPECT_FALSE(finger.Down(160, 900, 5));
  EXPECT_FALSE(finger.Key());
  EXPECT_FALSE(finger.Lift(6));
}
