#include "desktop/panel_ghosts.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <utility>
#include <vector>

#include "desktop/device_profile.h"

namespace {

using bn::core::RefreshMode;
using bn::hw::GhostStrengths;
using bn::hw::GrayShown;
using bn::hw::kGhostWhole;
using bn::hw::PanelGhosts;

using Levels = std::vector<std::uint8_t>;
using Ghosts = std::vector<std::uint16_t>;

constexpr std::uint8_t kBlack = 0;
constexpr std::uint8_t kDark = 1;
constexpr std::uint8_t kLight = 2;
constexpr std::uint8_t kWhite = 3;

constexpr GhostStrengths kStrengths{.first = 300, .limit = 1000, .fade = 0, .grayAfterBlack = 1200};

// A panel that changes from one image to the next. An image is one level for
// each pixel.
struct Panel {
  explicit Panel(Levels first, const GhostStrengths& strengths = kStrengths)
      : levels(std::move(first)), ghosts(strengths, levels.size()) {}

  void Refresh(const Levels& next, RefreshMode mode = RefreshMode::kFast) {
    ghosts.AfterRefresh(mode, levels, next, kWhite);
    levels = next;
  }
  void GrayPass(const Levels& next) {
    ghosts.AfterGrayPass(levels, next);
    levels = next;
  }
  Ghosts Now() const { return {ghosts.Now().begin(), ghosts.Now().end()}; }
  Ghosts Before() const { return {ghosts.Before().begin(), ghosts.Before().end()}; }

  Levels levels;
  PanelGhosts ghosts;
};

TEST(PanelGhosts, AFastRefreshLeavesATraceWhereItMakesAPixelWhiteAndNowhereElse) {
  Panel panel({kBlack, kDark, kLight, kWhite, kWhite, kBlack});
  EXPECT_EQ(panel.Now(), Ghosts(6, 0));
  panel.Refresh({kWhite, kWhite, kWhite, kWhite, kBlack, kBlack});
  EXPECT_EQ(panel.Now(), (Ghosts{300, 300, 300, 0, 0, 0}));
  EXPECT_EQ(panel.Before(), Ghosts(6, 0));
}

TEST(PanelGhosts, ATraceGrowsByLessEachTimeUpToTheLimit) {
  Panel panel({kBlack});
  std::uint16_t last = 0;
  std::uint16_t lastStep = 1000;
  for (int page = 0; page < 60; ++page) {
    panel.Refresh({kWhite});
    const std::uint16_t now = panel.Now()[0];
    const auto step = static_cast<std::uint16_t>(now - last);
    EXPECT_GE(now, last) << page;
    EXPECT_LE(step, lastStep) << page;
    EXPECT_LE(now, kStrengths.limit) << page;
    last = now;
    lastStep = step;
    panel.Refresh({kBlack});
  }
  // Each refresh from black to white adds 30% of the difference to the limit:
  // the second adds 30% of 700.
  EXPECT_GE(last, kStrengths.limit - 2);
}

TEST(PanelGhosts, ABlackPixelKeepsItsTraceAndShowsItWhenItIsWhiteAgain) {
  Panel panel({kBlack});
  panel.Refresh({kWhite});
  panel.Refresh({kBlack});
  EXPECT_EQ(panel.Now(), Ghosts{300});
  EXPECT_EQ(GrayShown(kBlack, 4, panel.Now()[0]), 0);
  panel.Refresh({kWhite});
  EXPECT_EQ(panel.Now(), Ghosts{510});
  EXPECT_EQ(panel.Before(), Ghosts{300});
}

TEST(PanelGhosts, APixelThatStaysWhiteKeepsItsTraceUnlessThePanelDrivesIt) {
  Panel left({kBlack});
  left.Refresh({kWhite});
  left.Refresh({kWhite});
  EXPECT_EQ(left.Now(), Ghosts{300});

  GhostStrengths fading = kStrengths;
  fading.fade = 1000;  // A tenth.
  Panel driven({kBlack}, fading);
  driven.Refresh({kWhite});
  EXPECT_EQ(driven.Now(), Ghosts{300});
  driven.Refresh({kWhite});
  EXPECT_EQ(driven.Now(), Ghosts{270});
  driven.Refresh({kWhite});
  EXPECT_EQ(driven.Now(), Ghosts{243});
  // While the pixel is black, its trace does not change.
  driven.Refresh({kBlack});
  driven.Refresh({kBlack});
  EXPECT_EQ(driven.Now(), Ghosts{243});
}

TEST(PanelGhosts, AHalfAndAFullRefreshClearEveryTrace) {
  for (const RefreshMode mode : {RefreshMode::kHalf, RefreshMode::kFull}) {
    Panel panel({kBlack, kBlack});
    panel.Refresh({kWhite, kWhite});
    panel.Refresh({kWhite, kBlack}, mode);
    EXPECT_EQ(panel.Now(), Ghosts(2, 0));
    EXPECT_EQ(panel.Before(), Ghosts(2, 300));
    // The black pixel has no trace on the next page.
    panel.Refresh({kWhite, kWhite});
    EXPECT_EQ(panel.Now(), (Ghosts{0, 300}));
  }
}

TEST(PanelGhosts, AGrayIsDarkerWhereTheEarlierPictureWasBlack) {
  // An image in light and dark gray follows black text on white. The fast
  // refresh draws both grays as black.
  Panel panel({kBlack, kWhite, kBlack, kWhite, kBlack});
  panel.Refresh({kBlack, kBlack, kBlack, kBlack, kBlack});
  EXPECT_EQ(panel.Now(), Ghosts(5, 0));
  panel.GrayPass({kLight, kLight, kDark, kDark, kBlack});
  EXPECT_EQ(panel.Now(), (Ghosts{1200, 0, 1200, 0, 0}));
  // The next refresh removes the text's trace along with the image. Every pixel
  // then has the trace that any gray leaves.
  panel.Refresh({kWhite, kWhite, kWhite, kWhite, kWhite});
  EXPECT_EQ(panel.Now(), Ghosts(5, 300));
}

TEST(PanelGhosts, AGrayPassAfterAHalfRefreshMakesItsGraysAlike) {
  Panel panel({kBlack, kWhite});
  // One pixel was black before the first fast refresh.
  panel.Refresh({kBlack, kWhite});
  panel.Refresh({kBlack, kBlack}, RefreshMode::kHalf);
  panel.GrayPass({kLight, kLight});
  EXPECT_EQ(panel.Now(), Ghosts(2, 0));
}

TEST(PanelGhosts, AGrayPassLeavesTheTracesInWhiteAlone) {
  Panel panel({kBlack, kBlack});
  panel.Refresh({kWhite, kBlack});
  panel.GrayPass({kWhite, kLight});
  EXPECT_EQ(panel.Now(), (Ghosts{300, 1200}));
  EXPECT_EQ(panel.Before(), (Ghosts{300, 0}));
}

TEST(PanelGhosts, AGrayThatAFastRefreshLeavesAloneLooksAsItDid) {
  Panel panel({kBlack, kBlack});
  panel.Refresh({kBlack, kBlack});
  panel.GrayPass({kLight, kLight});
  panel.Refresh({kLight, kWhite});
  EXPECT_EQ(panel.Now(), (Ghosts{1200, 300}));
}

TEST(PanelGhosts, OnAPanelThatDrawsItsGraysAtOnceALighterGrayKeepsATrace) {
  Panel panel({kBlack, kWhite});
  panel.Refresh({kLight, kLight});
  EXPECT_EQ(panel.Now(), (Ghosts{300, 0}));
}

TEST(GrayShown, SpacesTheLevelsEvenlyAndDarkensThemByTheGhost) {
  EXPECT_EQ(GrayShown(0, 4, 0), 0);
  EXPECT_EQ(GrayShown(1, 4, 0), 85);
  EXPECT_EQ(GrayShown(2, 4, 0), 170);
  EXPECT_EQ(GrayShown(3, 4, 0), 255);
  EXPECT_EQ(GrayShown(1, 2, 0), 255);
  // A level past the last is white.
  EXPECT_EQ(GrayShown(9, 4, 0), 255);
  EXPECT_EQ(GrayShown(3, 4, 1000), 229);
  EXPECT_EQ(GrayShown(2, 4, 1000), 153);
  EXPECT_EQ(GrayShown(3, 4, kGhostWhole), 0);
  EXPECT_EQ(GrayShown(3, 4, kGhostWhole + 1U), 0);
}

}  // namespace
