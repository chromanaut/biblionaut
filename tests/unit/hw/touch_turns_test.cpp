#include "hw/touch_turns.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

namespace {

using bn::core::Button;
using bn::hw::LightAcross;
using bn::hw::OnConfirmBand;
using bn::hw::OnLightBand;
using bn::hw::ParseTouchReport;
using bn::hw::PlaceOnPage;
using bn::hw::TouchFrame;
using bn::hw::TouchReport;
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

TEST(TouchTurns, ReadsThePanelsOwnKeyFromAFreshReportAlone) {
  const std::array<std::uint8_t, 9> key = {0x90, 0, 0, 0, 0, 0, 0, 0, 0};
  EXPECT_TRUE(ParseTouchReport(key).key);
  EXPECT_EQ(ParseTouchReport(key).points, 0);
  const std::array<std::uint8_t, 9> noKey = {0x80, 0, 0, 0, 0, 0, 0, 0, 0};
  EXPECT_FALSE(ParseTouchReport(noKey).key);
  const std::array<std::uint8_t, 9> stale = {0x10, 0, 0, 0, 0, 0, 0, 0, 0};
  EXPECT_FALSE(ParseTouchReport(stale).key);
}

TEST(TouchTurns, AReportNotYetReadyIsNotFreshAndTooFewBytesAreNothing) {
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

TEST(TouchTurns, APointPastThePanelIsAtItsEdge) {
  const TouchFrame frame{.xMax = 400, .yMax = 800};
  EXPECT_EQ(PlaceOnPage(500, 900, frame).across, 1000);
  EXPECT_EQ(PlaceOnPage(500, 900, frame).down, 1000);
  EXPECT_EQ(PlaceOnPage(10, 10, TouchFrame{}).across, 0);
}

TEST(TouchTurns, TheLeftThirdTurnsBackAndTheRestTurnsOn) {
  EXPECT_EQ(TouchTurn({.across = 0, .down = 500}), Button::kUp);
  EXPECT_EQ(TouchTurn({.across = 332, .down = 500}), Button::kUp);
  EXPECT_EQ(TouchTurn({.across = 333, .down = 500}), Button::kDown);
  EXPECT_EQ(TouchTurn({.across = 1000, .down = 0}), Button::kDown);
}

TEST(TouchTurns, TheTopOfThePageSetsTheLightAndTurnsNoPage) {
  EXPECT_TRUE(OnLightBand({.across = 500, .down = 0}));
  EXPECT_TRUE(OnLightBand({.across = 500, .down = 79}));
  EXPECT_FALSE(OnLightBand({.across = 500, .down = 80}));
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

}  // namespace
