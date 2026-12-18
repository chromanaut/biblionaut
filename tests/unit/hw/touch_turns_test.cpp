#include "hw/touch_turns.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <tuple>

#include "metalio4plus/touch.h"

namespace {

using bn::core::Button;
using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::hw::ParseTouchReport;
using bn::hw::PlaceOnPage;
using bn::hw::TouchFrame;
using bn::hw::TouchReport;
using bn::hw::TouchTrail;

TEST(TouchTurns, ReadsAFreshReportsFirstPointLowByteFirst) {
  // Fresh, one point, track 0, x 0x0123, y 0x0345, size and a reserved byte.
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
  // A point a quarter along the panel's x and three quarters along its y.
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

TEST(MetalioTouch, FollowsTheFingerFromTheTopThroughTheBottomOfThePage) {
  bn::hw::MetalioTouch finger;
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

TEST(MetalioTouch, HoldsOnlyTheDrawnKeyWhereTheFingerLanded) {
  bn::hw::MetalioTouch finger;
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
  EXPECT_EQ(seen(trail.Lift(5)), Seen{});  // Not down: nothing lifts.
  EXPECT_EQ(seen(trail.Down({.across = 500, .down = 500}, 10)), Seen({InputEventKind::kTouch, 10, 500, 500}));
  EXPECT_TRUE(trail.IsDown());
  // Less than kLeastMove from where the last event placed it, either way:
  // no move, however many such reports come.
  constexpr std::uint16_t kLess = TouchTrail::kLeastMove - 1;
  EXPECT_EQ(seen(trail.Down({.across = 500 + kLess, .down = 500 - kLess}, 20)), Seen{});
  EXPECT_EQ(seen(trail.Down({.across = 500 - kLess, .down = 500}, 30)), Seen{});
  // kLeastMove across, or down, is a move, and the next is measured from it.
  EXPECT_EQ(seen(trail.Down({.across = 500 + TouchTrail::kLeastMove, .down = 500}, 40)),
            Seen({InputEventKind::kTouchMove, 40, 500 + TouchTrail::kLeastMove, 500}));
  EXPECT_EQ(seen(trail.Down({.across = 500 + TouchTrail::kLeastMove, .down = 500 + kLess}, 50)), Seen{});
  EXPECT_EQ(seen(trail.Down({.across = 506, .down = 500 - TouchTrail::kLeastMove}, 60)),
            Seen({InputEventKind::kTouchMove, 60, 506, 500 - TouchTrail::kLeastMove}));
  // The lift is where the finger was last seen, moved or not.
  EXPECT_EQ(seen(trail.Down({.across = 508, .down = 496}, 70)), Seen{});
  EXPECT_EQ(seen(trail.Lift(80)), Seen({InputEventKind::kTouchLift, 80, 508, 496}));
  EXPECT_FALSE(trail.IsDown());
  EXPECT_EQ(seen(trail.Lift(90)), Seen{});
  // Down again is a touch, wherever it is.
  EXPECT_EQ(seen(trail.Down({.across = 508, .down = 496}, 100)), Seen({InputEventKind::kTouch, 100, 508, 496}));
}

}  // namespace
