#include "hw/touch_turns.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <tuple>

namespace {

using bn::core::Button;
using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::hw::LightAcross;
using bn::hw::OnConfirmBand;
using bn::hw::OnLightBand;
using bn::hw::ParseTouchReport;
using bn::hw::PlaceOnPage;
using bn::hw::TouchFinger;
using bn::hw::TouchFrame;
using bn::hw::TouchReport;
using bn::hw::TouchTrail;
using bn::hw::TouchTurn;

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

TEST(TouchTurns, TheLeftThirdTurnsBackAndTheRestTurnsForward) {
  EXPECT_EQ(TouchTurn({.across = 0, .down = 500}), Button::kUp);
  EXPECT_EQ(TouchTurn({.across = 332, .down = 500}), Button::kUp);
  EXPECT_EQ(TouchTurn({.across = 333, .down = 500}), Button::kDown);
  EXPECT_EQ(TouchTurn({.across = 1000, .down = 0}), Button::kDown);
}

TEST(TouchTurns, TheTopOfThePageSetsTheLightAndTurnsNoPage) {
  EXPECT_TRUE(OnLightBand({.across = 500, .down = 0}));
  EXPECT_TRUE(OnLightBand({.across = 500, .down = 79}));
  EXPECT_FALSE(OnLightBand({.across = 500, .down = 80}));

  // A finger that lands on the band sets the light and holds no button; one
  // that lands just below it holds the button that turns the page.
  TouchFinger finger;
  EXPECT_EQ(finger.Down({.across = 500, .down = 79}), std::optional<std::uint16_t>(250));
  EXPECT_EQ(finger.Held(), std::nullopt);
  finger.Lift();
  EXPECT_EQ(finger.Down({.across = 500, .down = 80}), std::nullopt);
  EXPECT_EQ(finger.Held(), Button::kDown);
}

TEST(TouchTurns, TheBottomOfThePageStandsForConfirmAndTurnsNoPage) {
  EXPECT_TRUE(OnConfirmBand({.across = 100, .down = 1000}));
  EXPECT_TRUE(OnConfirmBand({.across = 900, .down = 920}));
  EXPECT_FALSE(OnConfirmBand({.across = 500, .down = 919}));
  EXPECT_FALSE(OnConfirmBand({.across = 500, .down = 0}));
}

TEST(TouchTurns, TheLightRunsFromNoneAtTheLeftToAllAtTheRightOnACurve) {
  EXPECT_EQ(LightAcross(0), 0);
  EXPECT_EQ(LightAcross(100), 10);
  EXPECT_EQ(LightAcross(500), 250);
  EXPECT_EQ(LightAcross(1000), 1000);
  EXPECT_EQ(LightAcross(1200), 1000);
}

TEST(TouchTurns, WhereAFingerLandsDecidesWhichButtonItHoldsUntilItLifts) {
  TouchFinger finger;
  EXPECT_FALSE(finger.IsDown());
  EXPECT_EQ(finger.Held(), std::nullopt);

  // On the right of the page, the finger holds Down (the next page), however it
  // slides.
  EXPECT_EQ(finger.Down({.across = 800, .down = 500}), std::nullopt);
  EXPECT_TRUE(finger.IsDown());
  EXPECT_EQ(finger.Held(), Button::kDown);
  EXPECT_EQ(finger.Down({.across = 100, .down = 990}), std::nullopt);
  EXPECT_EQ(finger.Held(), Button::kDown);
  finger.Lift();
  EXPECT_FALSE(finger.IsDown());
  EXPECT_EQ(finger.Held(), std::nullopt);

  // On the left third, Up; on the band across the bottom, Confirm.
  (void)finger.Down({.across = 100, .down = 500});
  EXPECT_EQ(finger.Held(), Button::kUp);
  finger.Lift();
  (void)finger.Down({.across = 100, .down = 950});
  EXPECT_EQ(finger.Held(), Button::kConfirm);
}

TEST(TouchTurns, AFingerOnTheTopBandSetsTheLightAsItSlidesAndHoldsNoButton) {
  TouchFinger finger;
  // Where the finger lands, Down() returns the light that the place specifies.
  EXPECT_EQ(finger.Down({.across = 500, .down = 40}), std::optional<std::uint16_t>(250));
  EXPECT_TRUE(finger.IsDown());
  EXPECT_EQ(finger.Held(), std::nullopt);
  // As the finger slides, Down() returns a light again only where the place
  // specifies a different one, on the page or not.
  EXPECT_EQ(finger.Down({.across = 500, .down = 60}), std::nullopt);
  EXPECT_EQ(finger.Down({.across = 600, .down = 500}), std::optional<std::uint16_t>(360));
  EXPECT_EQ(finger.Held(), std::nullopt);
  // Landing again where it was, it sets the light again: something else may
  // have changed it meanwhile.
  finger.Lift();
  EXPECT_EQ(finger.Down({.across = 600, .down = 10}), std::optional<std::uint16_t>(360));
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
