#include "hw/plane_panel.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <random>
#include <utility>
#include <vector>

#include "core/display.h"
#include "device_config.h"
#include "device_traits.h"
#include "devices.h"
#include "display_fakes.h"
#include "hw/plane_controller.h"
#include "hw/refresh_policy.h"
#include "hw/trace_ids.h"
#include "made_up_picture.h"
#include "trace_fakes.h"

namespace bn::hw {
namespace {

using Op = test::FakeDisplay::Op;

using test::Bands;
using test::Squares;
using Picture = test::MadeUpPicture;

constexpr core::DisplaySize kSize = test::kMadeUpPanel;

// Another image in black and white.
std::uint32_t Stripes(std::size_t x, std::size_t y) { return (x + y) % 3 == 0 ? 0 : 1; }

// Returns the nearest of the panel's levels for a level of an image, as
// PlanePanel converts it.
std::uint32_t Nearest(std::uint32_t level, std::uint32_t levels, std::uint32_t panelLevels) {
  return ((level * (panelLevels - 1) * 2) + (levels - 1)) / (2 * (levels - 1));
}

class PlanePanelTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fake.present = true;
    fake.Resize(kSize);
  }

 public:
  void UseLevels(std::uint32_t levels) {
    fake.levels = levels;
    fake.Resize(kSize);
  }

  // Runs the panel until it is idle and holds no image. The controller finishes
  // each operation immediately, and the clock advances by `step` in each round.
  void RunOut(std::uint64_t step = 10'000) {
    for (int round = 0; round < 10'000 && (panel.Busy() || panel.Holding()); ++round) {
      panel.Tick(clock.now + step);
      fake.busy = false;
      clock.now += step;
    }
  }

  // Runs the panel one step at a time while `more` returns true. The controller
  // finishes each operation immediately.
  void StepWhile(const std::function<bool()>& more) {
    for (int step = 0; step < 10'000 && more(); ++step) {
      panel.Tick(clock.now);
      fake.busy = false;
    }
  }

  // Returns whether every pixel of the panel shows the image `level`, which has
  // `levels` levels.
  ::testing::AssertionResult Shows(const std::function<std::uint32_t(std::size_t, std::size_t)>& level,
                                   std::uint32_t levels) const {
    for (std::size_t y = 0; y < kSize.height; ++y) {
      for (std::size_t x = 0; x < kSize.width; ++x) {
        const std::uint32_t want = Nearest(level(x, y), levels, fake.levels);
        if (fake.LevelAt(x, y) != want) {
          return ::testing::AssertionFailure()
                 << "at (" << x << ", " << y << ") the panel shows " << int{fake.LevelAt(x, y)} << ", not " << want;
        }
      }
    }
    return ::testing::AssertionSuccess();
  }

  // Counts the strips that the panel wrote into `plane` between call `from` and
  // the next refresh.
  std::size_t WrittenBeforeARefresh(DisplayPlane plane, std::size_t from) const {
    std::size_t count = 0;
    for (std::size_t i = from; i < fake.calls.size() && fake.calls[i].op != Op::kRefresh; ++i) {
      count += fake.calls[i].op == Op::kWrite && fake.calls[i].plane == plane ? 1 : 0;
    }
    return count;
  }

  std::size_t Refreshes(core::RefreshMode mode) const {
    return static_cast<std::size_t>(std::count_if(fake.calls.begin(), fake.calls.end(), [mode](const auto& call) {
      return call.op == Op::kRefresh && call.mode == mode;
    }));
  }

  test::FakeDisplay fake;
  test::FakeClock clock;
  PlanePanel panel{fake, clock, kTurnWaitUs};

  // Shows `first`, and then `next` with a fast refresh, which a gray pass would
  // normally follow. Another page turn is queued while the controller is busy.
  void QueueTurn(Picture& first, Picture& next, PlaneKeeping keeping = PlaneKeeping::kSwapping) {
    UseLevels(4);
    fake.keeping = keeping;
    ASSERT_TRUE(panel.Start());
    ASSERT_TRUE(panel.Show(first, core::RefreshMode::kHalf, 0));
    RunOut();
    ASSERT_TRUE(panel.Show(next, core::RefreshMode::kFast, 0));
    StepWhile([&next] { return next.refreshes == 0; });
    ASSERT_EQ(next.refreshes, 1);
    panel.HurryForTurn();
    StepWhile([this] { return panel.Busy(); });
    ASSERT_TRUE(panel.WaitingForTurn());
    EXPECT_TRUE(fake.powered);
    EXPECT_FALSE(panel.Holding());
    EXPECT_TRUE(panel.LastShow().graysLeftOut);
    EXPECT_FALSE(panel.LastShow().settled);
  }
};

TEST_F(PlanePanelTest, ShowsAPictureWithTheRequestedRefreshAndReleasesIt) {
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 0));
  EXPECT_TRUE(panel.Holding());
  RunOut();

  EXPECT_TRUE(Shows(Squares, 2));
  EXPECT_EQ(Refreshes(core::RefreshMode::kFull), 1U);
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFull);
  EXPECT_EQ(squares.refreshes, 1);
  EXPECT_EQ(squares.shown, 1);
  EXPECT_FALSE(panel.Holding());
  EXPECT_FALSE(panel.Busy());
}

TEST_F(PlanePanelTest, MakesAFastRefreshAHalfOneUntilItKnowsWhatThePanelShows) {
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();

  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kHalf);
  EXPECT_EQ(Refreshes(core::RefreshMode::kHalf), 1U);
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST_F(PlanePanelTest, WritesOnlyTheNewImagePlaneForAFastRefresh) {
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
  RunOut();
  fake.calls.clear();

  ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kFast, 0));
  RunOut();

  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
  for (const auto& call : fake.calls) {
    if (call.op == Op::kWrite && call.plane == DisplayPlane::kOld) {
      // The panel writes the old-image plane only after the refresh, to correct
      // it.
      EXPECT_TRUE(panel.LastShow().settled);
    }
  }
  EXPECT_TRUE(Shows(Stripes, 2));
}

TEST_F(PlanePanelTest, WritesThePictureAgainAfterASwitchOffThatFollowedAFastRefreshOnAPanelThatSwaps) {
  fake.keeping = PlaneKeeping::kSwapping;
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
  RunOut();
  ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kFast, 0));
  RunOut();

  EXPECT_TRUE(panel.LastShow().settled);
  // So the next fast refresh is correct. The panel does not replace it with a
  // half refresh, and every pixel shows the new image.
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST_F(PlanePanelTest, NeedsNothingMoreAfterAFastRefreshOnAPanelThatCopies) {
  fake.keeping = PlaneKeeping::kCopying;
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
  RunOut();
  ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kFast, 0));
  RunOut();

  EXPECT_FALSE(panel.LastShow().settled);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST_F(PlanePanelTest, KeepsTheVoltagesUpForTheRequestedTimeAndShowsTheNextPictureMeanwhile) {
  fake.keeping = PlaneKeeping::kSwapping;
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
  RunOut();

  ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kFast, 2'000'000));
  // Wait until the refresh ends.
  for (int round = 0; round < 100 && panel.Busy(); ++round) {
    panel.Tick(clock.now);
    fake.busy = false;
  }
  panel.Tick(clock.now);
  EXPECT_FALSE(panel.Busy());
  EXPECT_TRUE(panel.Holding());
  EXPECT_TRUE(fake.powered);
  EXPECT_EQ(fake.Count(Op::kPowerOff), 0U);

  // When another image arrives before the time has passed, the panel shows it
  // immediately with a fast refresh, and does not write the previous image
  // again.
  clock.now += 1'000'000;
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST_F(PlanePanelTest, QueuedTurnUsesTheShownPlaneWithoutSwitchingOffOrRereadingThePage) {
  Picture first(2, Squares);
  Picture next(4, Bands);
  ASSERT_NO_FATAL_FAILURE(QueueTurn(first, next));
  const int strips = next.asked;
  clock.now += kTurnWaitUs - 1;
  panel.Tick(clock.now);
  EXPECT_FALSE(panel.Prepare(first));
  ASSERT_TRUE(panel.Show(first, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(next.asked, strips);
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
  EXPECT_FALSE(panel.WaitingForTurn());
  EXPECT_FALSE(fake.powered);
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST_F(PlanePanelTest, QueuedTurnShownByAHalfRefreshIsWrittenIntoTheNewImagePlaneAlone) {
  for (const PlaneKeeping keeping : {PlaneKeeping::kSwapping, PlaneKeeping::kCopying}) {
    SCOPED_TRACE(int{std::to_underlying(keeping)});
    Picture first(2, Squares);
    Picture next(4, Bands);
    ASSERT_NO_FATAL_FAILURE(QueueTurn(first, next, keeping));
    // The voltages are still on after the fast refresh. This refresh switches
    // them off.
    const std::size_t from = fake.calls.size();
    ASSERT_TRUE(panel.Show(first, core::RefreshMode::kHalf, 0));
    RunOut();
    EXPECT_EQ(WrittenBeforeARefresh(DisplayPlane::kNew, from), 3U);
    EXPECT_EQ(WrittenBeforeARefresh(DisplayPlane::kOld, from), 0U);
    EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kHalf);
    EXPECT_FALSE(fake.powered);
    EXPECT_TRUE(Shows(Squares, 2));

    // The panel can then show the next image with a fast refresh.
    ASSERT_TRUE(panel.Show(next, core::RefreshMode::kFast, 0));
    RunOut();
    EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
    EXPECT_TRUE(Shows(Bands, 4));
  }
}

TEST_F(PlanePanelTest, ExpiredTurnReleasesPowerAndFallsBackToAHalfRefresh) {
  Picture first(2, Squares);
  Picture next(4, Bands);
  ASSERT_NO_FATAL_FAILURE(QueueTurn(first, next));
  const int strips = next.asked;
  clock.now += kTurnWaitUs;
  panel.Tick(clock.now);
  EXPECT_TRUE(panel.Busy());
  RunOut();
  EXPECT_FALSE(fake.powered);
  EXPECT_EQ(next.asked, strips);
  ASSERT_TRUE(panel.Show(first, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kHalf);
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST_F(PlanePanelTest, CopyingControllerStillHasTheShownImageAfterTheWaitExpires) {
  Picture first(2, Squares);
  Picture next(4, Bands);
  ASSERT_NO_FATAL_FAILURE(QueueTurn(first, next, PlaneKeeping::kCopying));
  clock.now += kTurnWaitUs;
  panel.Tick(clock.now);
  RunOut();
  EXPECT_FALSE(fake.powered);
  ASSERT_TRUE(panel.Show(first, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST(RefreshPolicy, UsesTraitsEvenWhenTheDiagnosticNameChanges) {
  auto device = kX4Config;
  device.trials.profile = "renamed";
  EXPECT_TRUE(RefreshFor(device, "unrecognized").fastBookSelection);
  EXPECT_EQ(RefreshFor(device, "both").turnWaitUs, kTurnWaitUs);
  device.traits.kind = PanelKind::kLevels;
  EXPECT_EQ(RefreshFor(device, "both").turnWaitUs, 0U);
}

TEST(RefreshPolicy, RemovingTheWorkloadPreservesTheOperatingDefaults) {
  auto device = kX4Config;
  device.trials = {};
  const auto policy = RefreshFor(device, "baseline");
  EXPECT_EQ(policy.turnWaitUs, kTurnWaitUs);
  EXPECT_TRUE(policy.fastBookSelection);
  EXPECT_TRUE(policy.fastChapters);
  EXPECT_TRUE(policy.halfAtStart);
}

TEST(RefreshPolicy, OnlyTheX4OptsInByDefault) {
  EXPECT_EQ(RefreshFor(kX4Config).turnWaitUs, kTurnWaitUs);
  EXPECT_TRUE(RefreshFor(kX4Config).fastBookSelection);
  for (const auto& device : {kX3Config, kMetalio4Config, kA4Config, kA4LiteConfig}) {
    EXPECT_EQ(RefreshFor(device).turnWaitUs, 0U);
    EXPECT_FALSE(RefreshFor(device).fastBookSelection);
    EXPECT_EQ(RefreshFor(device, "turns").turnWaitUs, kTurnWaitUs);
    EXPECT_FALSE(RefreshFor(device, "turns").fastBookSelection);
    EXPECT_EQ(RefreshFor(device, "books").turnWaitUs, 0U);
    EXPECT_TRUE(RefreshFor(device, "books").fastBookSelection);
    EXPECT_EQ(RefreshFor(device, "both").turnWaitUs, kTurnWaitUs);
    EXPECT_TRUE(RefreshFor(device, "both").fastBookSelection);
  }
  EXPECT_EQ(RefreshFor(kX4Config, "baseline").turnWaitUs, 0U);
  EXPECT_FALSE(RefreshFor(kX4Config, "baseline").fastBookSelection);
  for (const auto& device : {kMetalio4PlusConfig, kUnknownConfig}) {
    EXPECT_EQ(RefreshFor(device, "both").turnWaitUs, 0U);
    EXPECT_FALSE(RefreshFor(device, "both").fastBookSelection);
  }
}

TEST(RefreshPolicy, OnlyTheX4ShowsAnotherChapterWithAFastRefreshAndNoTrialDoes) {
  EXPECT_TRUE(RefreshFor(kX4Config).fastChapters);
  // The trials compare only the wait for a queued turn and the fast book
  // selection. The trial "both" is the X4's own policy, except for a half
  // refresh at another chapter.
  for (const auto* trial : {"baseline", "turns", "books", "both"}) {
    EXPECT_FALSE(RefreshFor(kX4Config, trial).fastChapters) << trial;
  }
  for (const auto& device : {kX3Config, kMetalio4Config, kA4Config, kA4LiteConfig, kT5Config, kPaperS3Config,
                             kMetalio4PlusConfig, kUnknownConfig}) {
    for (const auto* trial : {"", "baseline", "turns", "books", "both"}) {
      EXPECT_FALSE(RefreshFor(device, trial).fastChapters)
          << (device.trials.profile != nullptr ? device.trials.profile : "no profile") << " " << trial;
    }
  }
}

TEST(RefreshPolicy, OnlyTheX4StartsWithAHalfRefreshWhateverTheTrial) {
  for (const auto* trial : {"", "baseline", "turns", "books", "both"}) {
    EXPECT_TRUE(RefreshFor(kX4Config, trial).halfAtStart) << trial;
    for (const auto& device : {kX3Config, kMetalio4Config, kA4Config, kA4LiteConfig, kT5Config, kPaperS3Config,
                               kMetalio4PlusConfig, kUnknownConfig}) {
      EXPECT_FALSE(RefreshFor(device, trial).halfAtStart)
          << (device.trials.profile != nullptr ? device.trials.profile : "no profile") << " " << trial;
    }
  }
}

TEST(RefreshPolicy, LevelPanelsCanTryFastBookSelectionWithoutWaitingForTurns) {
  for (const auto& device : {kT5Config, kPaperS3Config}) {
    EXPECT_FALSE(RefreshFor(device).fastBookSelection);
    EXPECT_FALSE(RefreshFor(device, "baseline").fastBookSelection);
    EXPECT_FALSE(RefreshFor(device, "turns").fastBookSelection);
    EXPECT_TRUE(RefreshFor(device, "books").fastBookSelection);
    EXPECT_TRUE(RefreshFor(device, "both").fastBookSelection);
    for (const auto* trial : {"baseline", "turns", "books", "both"}) {
      EXPECT_EQ(RefreshFor(device, trial).turnWaitUs, 0U);
    }
  }
}

TEST_F(PlanePanelTest, SleepEndsTheWaitForAQueuedTurn) {
  Picture first(2, Squares);
  Picture next(4, Bands);
  ASSERT_NO_FATAL_FAILURE(QueueTurn(first, next));
  panel.Hurry();
  panel.Tick(clock.now);
  EXPECT_FALSE(panel.WaitingForTurn());
  RunOut();
  EXPECT_FALSE(fake.powered);
  EXPECT_TRUE(panel.Sleep());
}

TEST_F(PlanePanelTest, SwitchesTheVoltagesOffWhenTheTimeIsUp) {
  fake.keeping = PlaneKeeping::kSwapping;
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
  RunOut();
  ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kFast, 2'000'000));
  RunOut(100'000);

  EXPECT_FALSE(fake.powered);
  EXPECT_EQ(fake.Count(Op::kPowerOff), 1U);
  EXPECT_TRUE(panel.LastShow().settled);
  EXPECT_GE(clock.now, 2'000'000U);
}

TEST_F(PlanePanelTest, ShowsGraysByAGrayPassOnAPanelOfFourLevels) {
  UseLevels(4);
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  RunOut();

  EXPECT_TRUE(panel.LastShow().grays);
  EXPECT_EQ(fake.Count(Op::kGrayRefresh), 1U);
  EXPECT_TRUE(Shows(Bands, 4));
  // The panel wrote the old-image plane again, with the grays as black, so that
  // a fast refresh can follow.
  EXPECT_TRUE(panel.LastShow().settled);
  Picture squares(4, [](std::size_t x, std::size_t y) { return Squares(x, y) * 3; });
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
  EXPECT_TRUE(Shows([](std::size_t x, std::size_t y) { return Squares(x, y) * 3; }, 4));
}

TEST_F(PlanePanelTest, MakesNoGrayPassForAPictureWithNoGrays) {
  UseLevels(4);
  ASSERT_TRUE(panel.Start());
  Picture squares(4, [](std::size_t x, std::size_t y) { return Squares(x, y) * 3; });
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 0));
  RunOut();

  EXPECT_FALSE(panel.LastShow().grays);
  EXPECT_EQ(fake.Count(Op::kGrayRefresh), 0U);
  // The refresh switched the voltages off itself.
  ASSERT_EQ(fake.Count(Op::kRefresh), 1U);
  const auto refresh = std::ranges::find_if(fake.calls, [](const auto& call) { return call.op == Op::kRefresh; });
  EXPECT_EQ(refresh->after, AfterRefresh::kPowerOff);
}

TEST_F(PlanePanelTest, LeavesTheGraysOutWhenHurried) {
  UseLevels(4);
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  panel.Hurry();
  RunOut();

  EXPECT_FALSE(panel.LastShow().grays);
  EXPECT_TRUE(panel.LastShow().graysLeftOut);
  EXPECT_EQ(fake.Count(Op::kGrayRefresh), 0U);
  // Every gray shows as black.
  EXPECT_TRUE(Shows([](std::size_t x, std::size_t y) { return Bands(x, y) == 3 ? 3U : 0U; }, 4));
}

TEST_F(PlanePanelTest, ShowsAPictureOfFourLevelsOnAPanelOfTwoInTheNearest) {
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  RunOut();

  EXPECT_TRUE(Shows(Bands, 4));
  EXPECT_EQ(fake.Count(Op::kGrayRefresh), 0U);
}

TEST_F(PlanePanelTest, ShowsAPictureOfSixteenLevelsInTheNearestOfFour) {
  UseLevels(4);
  ASSERT_TRUE(panel.Start());
  const auto sixteen = [](std::size_t x, std::size_t y) {
    static_cast<void>(y);
    return static_cast<std::uint32_t>(x / 4);
  };
  Picture picture(16, sixteen);
  ASSERT_TRUE(panel.Show(picture, core::RefreshMode::kFull, 0));
  RunOut();

  EXPECT_TRUE(Shows(sixteen, 16));
}

TEST_F(PlanePanelTest, ConvertsEveryPackedByteToTheNearestPanelLevel) {
  for (const auto panelLevels : {2U, 4U}) {
    UseLevels(panelLevels);
    ASSERT_TRUE(panel.Start());
    for (const auto levels : {4U, 16U}) {
      const auto pixels = test::EveryPackedByte(kSize.width, levels);
      Picture picture(levels, pixels);
      ASSERT_TRUE(panel.Show(picture, core::RefreshMode::kFull, 0));
      RunOut();
      EXPECT_TRUE(Shows(pixels, levels)) << "source levels " << levels << ", panel levels " << panelLevels;
    }
  }
}

TEST_F(PlanePanelTest, AcceptsStripsThatAreColumnsOfThePanel) {
  UseLevels(4);
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands, 16, true);
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  RunOut();

  EXPECT_TRUE(Shows(Bands, 4));
  const bool windows =
      std::ranges::any_of(fake.calls, [](const auto& call) { return call.op == Op::kWrite && call.window.bytes == 2; });
  EXPECT_TRUE(windows);
}

TEST_F(PlanePanelTest, WritesTheSamePlanesFromAPicturesBitsAsFromItsLevels) {
  const auto pixels = test::EveryPackedByte(kSize.width, 4);
  for (const std::uint32_t panelLevels : {2U, 4U}) {
    for (const bool columns : {false, true}) {
      SCOPED_TRACE(testing::Message() << panelLevels << " levels, strips of " << (columns ? "columns" : "rows"));
      UseLevels(panelLevels);
      const auto show = [&](bool writesBits) {
        fake.oldAtRefresh.clear();
        fake.newAtGray.clear();
        fake.oldAtGray.clear();
        EXPECT_TRUE(panel.Start());
        Picture picture(4, pixels, 16, columns);
        picture.writesBits = writesBits;
        EXPECT_TRUE(panel.Show(picture, core::RefreshMode::kHalf, 0));
        RunOut();
        EXPECT_TRUE(Shows(pixels, 4));
        EXPECT_EQ(panel.LastShow().grays, panelLevels == 4);
        EXPECT_EQ(picture.asked == 0, writesBits);
        EXPECT_EQ(picture.bitsAsked != 0, writesBits);
      };
      show(false);
      const auto memory = fake.memory;
      const auto oldAtRefresh = fake.oldAtRefresh;
      const auto newAtGray = fake.newAtGray;
      const auto oldAtGray = fake.oldAtGray;
      show(true);
      EXPECT_EQ(fake.memory, memory);
      EXPECT_EQ(fake.oldAtRefresh, oldAtRefresh);
      EXPECT_EQ(fake.newAtGray, newAtGray);
      EXPECT_EQ(fake.oldAtGray, oldAtGray);
    }
  }
}

TEST_F(PlanePanelTest, MakesNoGrayPassForAPictureWhoseBitsHoldNoGrays) {
  UseLevels(4);
  ASSERT_TRUE(panel.Start());
  const auto squares = [](std::size_t x, std::size_t y) { return Squares(x, y) * 3; };
  Picture picture(4, squares);
  picture.writesBits = true;
  ASSERT_TRUE(panel.Show(picture, core::RefreshMode::kFull, 0));
  RunOut();

  EXPECT_FALSE(panel.LastShow().grays);
  EXPECT_TRUE(Shows(squares, 4));
}

TEST_F(PlanePanelTest, RequestsTheBitsOfFourLevelsAndOnlyOfStripsThatFitItsMemory) {
  // A strip of 16 rows fills the panel's memory for the bits of a plane.
  constexpr core::DisplaySize kWide{.width = 1024, .height = 40};
  static_assert(16 * kWide.RowBytes() == PlanePanel::kChunkBytes);
  ASSERT_EQ(panel.MostPlaneStripBytes(), PlanePanel::kChunkBytes);
  struct Case {
    std::uint32_t levels;
    std::uint16_t rows;
    int bits;    // Strips requested as bits.
    int pixels;  // Strips requested as levels.
  };
  for (const Case& one :
       {Case{.levels = 4, .rows = 16, .bits = 3, .pixels = 0},
        // The last strip has six rows.
        Case{.levels = 4, .rows = 17, .bits = 1, .pixels = 2}, Case{.levels = 2, .rows = 16, .bits = 0, .pixels = 3},
        Case{.levels = 16, .rows = 16, .bits = 0, .pixels = 3}}) {
    fake.Resize(kWide);
    ASSERT_TRUE(panel.Start());
    const auto level = [&one](std::size_t x, std::size_t y) { return Squares(x, y) * (one.levels - 1); };
    Picture picture(one.levels, level, one.rows, false, kWide);
    picture.writesBits = true;
    ASSERT_TRUE(panel.Show(picture, core::RefreshMode::kHalf, 0));
    StepWhile([&picture] { return picture.refreshes == 0; });
    EXPECT_EQ(picture.bitsAsked, one.bits) << one.levels << " levels, " << one.rows << " rows";
    EXPECT_EQ(picture.asked, one.pixels) << one.levels << " levels, " << one.rows << " rows";
    RunOut();
    for (std::size_t x = 0; x < kWide.width; ++x) {
      ASSERT_EQ(fake.LevelAt(x, 33), Squares(x, 33)) << x;
    }
  }
}

TEST_F(PlanePanelTest, RequestsTheStripsInOrderOnceEachPass) {
  UseLevels(4);
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  RunOut();

  // The panel requests the strips three times, each time from the first to the
  // last: for black and white, for the grays, and to write the image again
  // afterward.
  EXPECT_EQ(static_cast<std::size_t>(bands.asked), 3 * bands.StripCount());
  std::vector<std::size_t> expected;
  for (int pass = 0; pass < 3; ++pass) {
    for (std::size_t index = 0; index < bands.StripCount(); ++index) {
      expected.push_back(index);
    }
  }
  EXPECT_EQ(bands.order, expected);
}

TEST_F(PlanePanelTest, GivesThePictureUpWhenAStripCannotBeMade) {
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  squares.failAt = 1;
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 0));
  RunOut();

  EXPECT_TRUE(panel.LastShow().givenUp);
  EXPECT_EQ(fake.Count(Op::kRefresh), 0U);
  EXPECT_FALSE(panel.Holding());
  EXPECT_FALSE(panel.Failed());
}

TEST_F(PlanePanelTest, GivesUpAPictureWithAStripThatDoesNotFillWholeBytes) {
  ASSERT_TRUE(panel.Start());
  Picture narrow(2, Squares, 12, true);
  ASSERT_TRUE(panel.Show(narrow, core::RefreshMode::kFull, 0));
  RunOut();
  EXPECT_TRUE(panel.LastShow().givenUp);
  EXPECT_EQ(narrow.asked, 0);

  // A strip at the panel's edge gets no exception.
  constexpr core::DisplaySize kUneven{.width = 60, .height = 40};
  fake.Resize(kUneven);
  ASSERT_TRUE(panel.Start());
  for (const bool columns : {false, true}) {
    for (const bool writesBits : {false, true}) {
      Picture squares(4, Squares, 16, columns, kUneven);
      squares.writesBits = writesBits;
      ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 0));
      RunOut();
      EXPECT_TRUE(panel.LastShow().givenUp) << columns << writesBits;
      EXPECT_LT(squares.asked + squares.bitsAsked, static_cast<int>(squares.StripCount())) << columns << writesBits;
    }
  }
  EXPECT_EQ(fake.Count(Op::kRefresh), 0U);
  EXPECT_FALSE(panel.Failed());
}

TEST_F(PlanePanelTest, GivesUpAPictureWhoseRefreshHasNotStarted) {
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
  RunOut();
  ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kFast, 0));
  EXPECT_TRUE(panel.Abandon());
  EXPECT_FALSE(panel.Holding());
  EXPECT_FALSE(panel.Busy());

  // The abandoned image's strips may be in the new-image plane. A fast refresh
  // is still correct, because the panel did not write the old-image plane.
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST_F(PlanePanelTest, WaitsForEachStripUntilThePictureHasItReady) {
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  squares.ready = 0;
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 0));
  panel.Tick(clock.now + 10'000);
  EXPECT_EQ(squares.asked, 0);
  EXPECT_TRUE(panel.Busy());
  EXPECT_FALSE(panel.WorkWaiting());

  // Once one strip is ready, the panel writes it at its next turn, and then
  // waits again.
  squares.ready = 1;
  EXPECT_TRUE(panel.WorkWaiting());
  panel.Tick(clock.now + 10'000);
  EXPECT_EQ(squares.asked, 1);
  EXPECT_FALSE(panel.WorkWaiting());
  EXPECT_EQ(fake.Count(Op::kRefresh), 0U);

  squares.ready = squares.StripCount();
  RunOut();
  // The panel requested the three strips, and requested them again once the
  // voltages were off, for the old-image plane of a controller that swaps its
  // planes.
  EXPECT_EQ(squares.asked, 6);
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST_F(PlanePanelTest, ReleasesAPictureWhoseRefreshHasStartedAndLeavesItsGraysOut) {
  UseLevels(4);
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  panel.Tick(clock.now + 10'000);
  ASSERT_EQ(fake.Count(Op::kRefresh), 1U);
  ASSERT_TRUE(fake.busy);
  const int asked = bands.asked;

  EXPECT_TRUE(panel.Abandon());
  EXPECT_FALSE(panel.Holding());
  EXPECT_TRUE(panel.Busy()) << "the refresh continues";
  RunOut();
  EXPECT_EQ(bands.asked, asked);
  EXPECT_EQ(bands.shown, 0) << "the panel does not tell the abandoned picture that it is on the panel";
  EXPECT_FALSE(panel.LastShow().givenUp);
  EXPECT_TRUE(panel.LastShow().graysLeftOut);
  EXPECT_EQ(fake.Count(Op::kGrayRefresh), 0U);
  EXPECT_EQ(fake.Count(Op::kPowerOff), 1U);
  // Every gray shows as black.
  EXPECT_TRUE(Shows([](std::size_t x, std::size_t y) { return Bands(x, y) == 3 ? 3U : 0U; }, 4));
  EXPECT_FALSE(panel.Abandon()) << "the panel holds no picture to abandon";
}

TEST_F(PlanePanelTest, ReleasesAPictureWhoseGraysAreBeingWritten) {
  UseLevels(4);
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  panel.Tick(clock.now + 10'000);
  ASSERT_EQ(bands.asked, 3);
  // Once the refresh has ended, the panel writes the first strip of the grays.
  bands.ready = 1;
  fake.busy = false;
  panel.Tick(clock.now + 10'000);
  ASSERT_EQ(bands.asked, 4);

  EXPECT_TRUE(panel.Abandon());
  EXPECT_FALSE(panel.Holding());
  RunOut();
  EXPECT_EQ(bands.asked, 4);
  EXPECT_TRUE(panel.LastShow().graysLeftOut);
  EXPECT_EQ(fake.Count(Op::kGrayRefresh), 0U);
  // The panel wrote only some of the marks for the grays, so the contents of
  // the planes are unknown, and it replaces the next fast refresh with a half
  // one.
  Picture squares(2, Squares);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kHalf);
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST_F(PlanePanelTest, KeepsThePictureInBothPlanesWhenItLeavesTheGraysOutBeforeWritingAny) {
  UseLevels(4);
  fake.keeping = PlaneKeeping::kCopying;
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  Picture squares(2, Squares);
  for (const bool abandoned : {false, true}) {
    SCOPED_TRACE(abandoned ? "abandoned" : "hurried");
    ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kHalf, 0));
    const int asked = bands.asked;
    panel.Tick(clock.now + 10'000);
    ASSERT_EQ(bands.asked, asked + 3);
    // The refresh has ended, and the panel waits for the first strip of the
    // grays. The test then tells it to leave them out.
    bands.ready = 0;
    fake.busy = false;
    panel.Tick(clock.now + 10'000);
    ASSERT_TRUE(panel.Busy());
    ASSERT_EQ(bands.asked, asked + 3);
    if (abandoned) {
      EXPECT_TRUE(panel.Abandon());
    } else {
      panel.Hurry();
    }
    bands.ready = bands.StripCount();
    RunOut();

    // Since the refresh, both planes contain the image. The panel does not
    // write them again, and shows the next image with the requested fast
    // refresh.
    EXPECT_TRUE(panel.LastShow().graysLeftOut);
    EXPECT_FALSE(panel.LastShow().settled);
    EXPECT_EQ(bands.asked, asked + 3);
    ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
    RunOut();
    EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
    EXPECT_TRUE(Shows(Squares, 2));
  }
}

TEST_F(PlanePanelTest, WritesThePictureAgainWhenItLeavesTheGraysOutAfterWritingSome) {
  UseLevels(4);
  fake.keeping = PlaneKeeping::kCopying;
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kHalf, 0));
  panel.Tick(clock.now + 10'000);
  bands.ready = 1;
  fake.busy = false;
  panel.Tick(clock.now + 10'000);
  ASSERT_EQ(bands.asked, 4);
  panel.Hurry();
  bands.ready = bands.StripCount();
  RunOut();

  EXPECT_TRUE(panel.LastShow().graysLeftOut);
  EXPECT_TRUE(panel.LastShow().settled);
  Picture squares(2, Squares);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST_F(PlanePanelTest, ReleasesAPictureThatItIsWritingAgainAndMakesTheNextFastRefreshAHalfOne) {
  fake.keeping = PlaneKeeping::kSwapping;
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
  RunOut();
  ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kFast, 0));
  panel.Tick(clock.now + 10'000);
  ASSERT_EQ(stripes.asked, 3);
  // Once the refresh has ended and the voltages are off, the panel writes the
  // first strip again.
  stripes.ready = 1;
  fake.busy = false;
  panel.Tick(clock.now + 10'000);
  ASSERT_EQ(stripes.asked, 4);

  EXPECT_TRUE(panel.Abandon());
  EXPECT_FALSE(panel.Holding());
  EXPECT_FALSE(panel.Busy());
  RunOut();
  EXPECT_EQ(stripes.asked, 4);
  EXPECT_FALSE(panel.LastShow().settled);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kHalf);
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST_F(PlanePanelTest, ShowsAPictureWrittenAheadCorrectlyWhereverASwitchOffLeavesThePlanes) {
  // On an X4, a half and a fast refresh without a switch-off between them left
  // the planes in the opposite order from the controller's usual rule once the
  // voltages were off. This test swaps the planes at the switch-off without the
  // panel's knowledge. The panel writes both planes again, so a fast refresh
  // correctly shows the image that the panel wrote ahead.
  fake.keeping = PlaneKeeping::kSwapping;
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 1'000'000));
  StepWhile([this] { return panel.Busy(); });
  ASSERT_TRUE(panel.Prepare(stripes));
  StepWhile([this] { return panel.Busy(); });
  clock.now += 2'000'000;
  StepWhile([this] { return fake.Count(Op::kPowerOff) == 0; });
  ASSERT_EQ(fake.Count(Op::kPowerOff), 1U);
  std::swap(fake.Plane(DisplayPlane::kNew), fake.Plane(DisplayPlane::kOld));
  RunOut();
  EXPECT_TRUE(panel.LastShow().settled);

  ASSERT_TRUE(panel.Prepare(stripes));
  RunOut();
  ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
  EXPECT_TRUE(Shows(Stripes, 2));
}

TEST_F(PlanePanelTest, StartsTheRefreshOfAPreparedPictureAtOnce) {
  fake.keeping = PlaneKeeping::kCopying;
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
  RunOut();
  ASSERT_TRUE(panel.Prepare(stripes));
  RunOut();
  const int asked = stripes.asked;

  const std::size_t refreshes = fake.Count(Op::kRefresh);
  ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kFast, 0));
  EXPECT_EQ(fake.Count(Op::kRefresh), refreshes + 1);
  EXPECT_EQ(stripes.refreshes, 1);
  RunOut();
  EXPECT_EQ(stripes.asked, asked);
  EXPECT_TRUE(Shows(Stripes, 2));
}

TEST_F(PlanePanelTest, StopsWritingAPictureAheadOnceItIsAbandonedAndWritesItInFullIfShown) {
  fake.keeping = PlaneKeeping::kCopying;
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
  RunOut();
  // The panel writes one of three strips ahead, and then the test abandons the
  // image.
  ASSERT_TRUE(panel.Prepare(stripes));
  panel.Tick(clock.now);
  ASSERT_EQ(stripes.asked, 1);
  ASSERT_TRUE(panel.Busy());
  EXPECT_TRUE(panel.Abandon());
  EXPECT_FALSE(panel.Busy());
  RunOut();
  EXPECT_EQ(stripes.asked, 1);
  EXPECT_FALSE(panel.Abandon());

  // Before a fast refresh, the panel writes the whole image, and does not count
  // any strip as already written.
  const std::size_t refreshes = fake.Count(Op::kRefresh);
  ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kFast, 0));
  EXPECT_EQ(fake.Count(Op::kRefresh), refreshes);
  RunOut();
  EXPECT_EQ(stripes.asked, 4);
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
  EXPECT_TRUE(Shows(Stripes, 2));
}

TEST_F(PlanePanelTest, ContinuesWritingAPictureItIsWritingAheadWhenItIsShownByAFastRefresh) {
  test::TraceFixture<512> trace;
  fake.keeping = PlaneKeeping::kCopying;
  panel.CheckPlanes();
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
  RunOut();
  static_cast<void>(test::ArgsOf(trace, kSpanPicturePass));
  // The panel writes one of three strips ahead, and accepts no other image
  // during that time.
  const std::size_t from = fake.calls.size();
  ASSERT_TRUE(panel.Prepare(stripes));
  panel.Tick(clock.now);
  ASSERT_EQ(stripes.asked, 1);
  ASSERT_TRUE(panel.Busy());
  EXPECT_FALSE(panel.Show(squares, core::RefreshMode::kFast, 0));

  // Before the fast refresh, the panel writes the image from its second strip,
  // only into the new-image plane. It times only the strips that it writes
  // after the request, and they take no time on this clock.
  clock.now += 5'000;
  ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kFast, 0));
  EXPECT_TRUE(panel.Holding());
  EXPECT_EQ(stripes.refreshes, 0);
  RunOut();
  EXPECT_EQ(stripes.order, (std::vector<std::size_t>{0, 1, 2}));
  std::size_t written = 0;
  for (std::size_t i = from; i < fake.calls.size() && fake.calls[i].op != Op::kRefresh; ++i) {
    EXPECT_EQ(fake.calls[i].plane, DisplayPlane::kNew) << i;
    written += fake.calls[i].op == Op::kWrite ? 1 : 0;
  }
  EXPECT_EQ(written, 3U);
  EXPECT_EQ(Refreshes(core::RefreshMode::kFast), 1U);
  EXPECT_EQ(stripes.refreshes, 1);
  EXPECT_EQ(stripes.shown, 1);
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
  EXPECT_FALSE(panel.LastShow().givenUp);
  EXPECT_EQ(panel.LastShow().writeUs, 0U);
  EXPECT_TRUE(Shows(Stripes, 2));
  // The trace records the strips that the panel wrote ahead as a separate pass,
  // and the others as the strips of the refresh. The planes contain what the
  // panel expects.
  EXPECT_EQ(test::ArgsOf(trace, kSpanPicturePass), (std::vector<std::uint32_t>{3, 0}));
  EXPECT_GT(panel.PlanesChecked(), 0U);
  EXPECT_EQ(panel.PlanesUnexpected(), 0U);

  // The panel can then show the next image with a fast refresh.
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST_F(PlanePanelTest, ShowsTheGraysThatAPictureHadInTheStripsWrittenAheadOfItsShowing) {
  UseLevels(4);
  fake.keeping = PlaneKeeping::kCopying;
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
  RunOut();
  // Only the first strip has grays, and the panel writes that strip ahead.
  const auto topGrays = [](std::size_t x, std::size_t y) { return y < 16 ? Bands(x, y) : 3 * Squares(x, y); };
  Picture picture(4, topGrays);
  ASSERT_TRUE(panel.Prepare(picture));
  panel.Tick(clock.now);
  ASSERT_EQ(picture.asked, 1);
  ASSERT_TRUE(panel.Show(picture, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
  EXPECT_TRUE(panel.LastShow().grays);
  EXPECT_EQ(fake.Count(Op::kGrayRefresh), 1U);
  EXPECT_TRUE(Shows(topGrays, 4));
}

TEST_F(PlanePanelTest, StartsTheHalfRefreshOfAPictureWrittenAheadAtOnce) {
  for (const PlaneKeeping keeping : {PlaneKeeping::kSwapping, PlaneKeeping::kCopying}) {
    SCOPED_TRACE(int{std::to_underlying(keeping)});
    fake.keeping = keeping;
    ASSERT_TRUE(panel.Start());
    Picture squares(2, Squares);
    Picture stripes(2, Stripes);
    ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
    RunOut();
    ASSERT_TRUE(panel.Prepare(stripes));
    RunOut();
    ASSERT_EQ(stripes.asked, 3);

    const std::size_t from = fake.calls.size();
    ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kHalf, 0));
    ASSERT_EQ(fake.calls.size(), from + 1);
    EXPECT_EQ(fake.calls[from].op, Op::kRefresh);
    EXPECT_EQ(fake.calls[from].mode, core::RefreshMode::kHalf);
    EXPECT_EQ(stripes.refreshes, 1);
    RunOut();
    EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kHalf);
    EXPECT_EQ(panel.LastShow().writeUs, 0U);
    EXPECT_TRUE(Shows(Stripes, 2));

    // The panel can then show the next image with a fast refresh.
    ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
    RunOut();
    EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
    EXPECT_TRUE(Shows(Squares, 2));
  }
}

TEST_F(PlanePanelTest, ContinuesWritingAPictureItIsWritingAheadWhenItIsShownByAHalfRefresh) {
  UseLevels(4);
  for (const PlaneKeeping keeping : {PlaneKeeping::kSwapping, PlaneKeeping::kCopying}) {
    SCOPED_TRACE(int{std::to_underlying(keeping)});
    fake.keeping = keeping;
    ASSERT_TRUE(panel.Start());
    Picture squares(2, Squares);
    ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
    RunOut();
    // Only the first strip has grays, and the panel writes that strip ahead.
    const auto topGrays = [](std::size_t x, std::size_t y) { return y < 16 ? Bands(x, y) : 3 * Squares(x, y); };
    Picture picture(4, topGrays);
    const std::size_t from = fake.calls.size();
    ASSERT_TRUE(panel.Prepare(picture));
    panel.Tick(clock.now);
    ASSERT_EQ(picture.asked, 1);

    // The panel writes the other two strips only into the new-image plane, and
    // refreshes. The gray pass shows the grays of the first strip.
    ASSERT_TRUE(panel.Show(picture, core::RefreshMode::kHalf, 0));
    StepWhile([&picture] { return picture.refreshes == 0; });
    EXPECT_EQ(picture.order, (std::vector<std::size_t>{0, 1, 2}));
    EXPECT_EQ(WrittenBeforeARefresh(DisplayPlane::kNew, from), 3U);
    EXPECT_EQ(WrittenBeforeARefresh(DisplayPlane::kOld, from), 0U);
    RunOut();
    EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kHalf);
    EXPECT_TRUE(panel.LastShow().grays);
    EXPECT_TRUE(Shows(topGrays, 4));
  }
}

TEST_F(PlanePanelTest, WritesTheOldImagePlaneBeforeARefreshOnlyIfAPanelThatSwapsIsToKeepItsVoltagesUp) {
  constexpr std::uint64_t kRestUs = 1'000'000;
  for (const PlaneKeeping keeping : {PlaneKeeping::kSwapping, PlaneKeeping::kCopying}) {
    for (const core::RefreshMode mode :
         {core::RefreshMode::kFull, core::RefreshMode::kHalf, core::RefreshMode::kFast}) {
      for (const std::uint64_t restUs : {std::uint64_t{0}, kRestUs}) {
        SCOPED_TRACE(::testing::Message() << "keeping " << int{std::to_underlying(keeping)} << ", mode "
                                          << int{std::to_underlying(mode)} << ", rest " << restUs);
        fake.keeping = keeping;
        ASSERT_TRUE(panel.Start());
        Picture squares(2, Squares);
        Picture stripes(2, Stripes);
        ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
        RunOut();
        const std::size_t from = fake.calls.size();
        ASSERT_TRUE(panel.Show(stripes, mode, restUs));
        StepWhile([this] { return panel.Busy(); });
        const bool both = keeping == PlaneKeeping::kSwapping && mode != core::RefreshMode::kFast && restUs != 0;
        EXPECT_EQ(WrittenBeforeARefresh(DisplayPlane::kNew, from), 3U);
        EXPECT_EQ(WrittenBeforeARefresh(DisplayPlane::kOld, from), both ? 3U : 0U);
        EXPECT_EQ(fake.powered, restUs != 0);
        EXPECT_TRUE(Shows(Stripes, 2));

        // A fast refresh can follow, whether the voltages are on or off.
        ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
        RunOut();
        EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
        EXPECT_TRUE(Shows(Squares, 2));
      }
    }
  }
}

TEST_F(PlanePanelTest, WritesAPictureWrittenAheadAgainIfItMustBeInBothPlanes) {
  // The panel writes one of the image's three strips ahead, or all of them.
  for (const int strips : {1, 3}) {
    SCOPED_TRACE(strips);
    fake.keeping = PlaneKeeping::kSwapping;
    ASSERT_TRUE(panel.Start());
    Picture squares(2, Squares);
    Picture stripes(2, Stripes);
    ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
    RunOut();
    ASSERT_TRUE(panel.Prepare(stripes));
    StepWhile([&stripes, strips] { return stripes.asked < strips; });
    ASSERT_EQ(stripes.asked, strips);

    // A half refresh that keeps the voltages on needs the image in both planes,
    // because a fast refresh may follow.
    const std::size_t from = fake.calls.size();
    ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kHalf, 1'000'000));
    StepWhile([this] { return panel.Busy(); });
    EXPECT_EQ(stripes.asked, strips + 3);
    EXPECT_EQ(WrittenBeforeARefresh(DisplayPlane::kNew, from), 3U);
    EXPECT_EQ(WrittenBeforeARefresh(DisplayPlane::kOld, from), 3U);
    EXPECT_TRUE(Shows(Stripes, 2));
    ASSERT_TRUE(fake.powered);
    ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
    RunOut();
    EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
    EXPECT_TRUE(Shows(Squares, 2));
  }
}

TEST_F(PlanePanelTest, CanMakeAFastRefreshAfterAPictureThatItGaveUpBeforeAHalfRefresh) {
  for (const PlaneKeeping keeping : {PlaneKeeping::kSwapping, PlaneKeeping::kCopying}) {
    SCOPED_TRACE(int{std::to_underlying(keeping)});
    fake.keeping = keeping;
    ASSERT_TRUE(panel.Start());
    Picture squares(2, Squares);
    Picture stripes(2, Stripes);
    Picture white(2, [](std::size_t, std::size_t) { return 1U; });
    ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
    RunOut();
    ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kHalf, 0));
    panel.Tick(clock.now);
    ASSERT_EQ(stripes.asked, 1);
    ASSERT_TRUE(panel.Abandon());
    ASSERT_TRUE(panel.LastShow().givenUp);

    // The panel wrote the strip into the new-image plane. The old-image plane
    // still contains the shown image.
    ASSERT_TRUE(panel.Show(white, core::RefreshMode::kFast, 0));
    RunOut();
    EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
    EXPECT_TRUE(Shows([](std::size_t, std::size_t) { return 1U; }, 2));
  }
}

TEST_F(PlanePanelTest, ShowsEachPictureWhateverItWasDoingBefore) {
  // The test makes random requests. It writes images ahead, completely or
  // partly, shows them with each kind of refresh, keeps the voltages on or not,
  // and hurries and abandons images. After the panel has shown an image, every
  // pixel must be correct, and both planes must contain what the panel expects.
  UseLevels(4);
  panel.CheckPlanes();
  const auto inverted = [](std::size_t x, std::size_t y) { return 3 - Bands(x, y); };
  const auto down = [](std::size_t, std::size_t y) { return static_cast<std::uint32_t>(y / 10); };
  const std::array<std::pair<std::uint32_t, Picture::Level>, 5> kinds{
      {{2, Squares}, {2, Stripes}, {4, Bands}, {4, inverted}, {4, down}}};
  // NOLINTNEXTLINE(bugprone-random-generator-seed): every run makes the same requests, so a failure is repeatable.
  std::mt19937 random(20);
  const auto draw = [&random](std::size_t below) { return static_cast<std::size_t>(random()) % below; };
  std::array<std::size_t, 3> shownBy{};
  std::size_t startedAtOnce = 0;
  for (const PlaneKeeping keeping : {PlaneKeeping::kSwapping, PlaneKeeping::kCopying}) {
    fake.keeping = keeping;
    ASSERT_TRUE(panel.Start());
    for (int round = 0; round < 600; ++round) {
      SCOPED_TRACE(::testing::Message() << "keeping " << int{std::to_underlying(keeping)} << ", round " << round);
      const auto& [levels, level] = kinds.at(draw(kinds.size()));
      Picture picture(levels, level);
      const bool ahead = draw(3) != 0;
      if (ahead && panel.Prepare(picture)) {
        const auto strips = static_cast<int>(draw(4));
        StepWhile([this, &picture, strips] { return panel.Busy() && picture.asked < strips; });
      }
      const auto mode = static_cast<core::RefreshMode>(draw(3));
      const std::uint64_t restUs = draw(2) == 0 ? 0 : 500'000;
      const std::size_t refreshes = fake.Count(Op::kRefresh);
      ASSERT_TRUE(panel.Show(picture, mode, restUs));
      startedAtOnce += fake.Count(Op::kRefresh) - refreshes;
      const std::size_t steps = draw(12);
      for (std::size_t step = 0; step < steps; ++step) {
        panel.Tick(clock.now);
        fake.busy = false;
      }
      const std::size_t then = draw(8);
      if (then == 0) {
        panel.Hurry();
      } else if (then == 1) {
        panel.Abandon();
      } else if (then == 2) {
        panel.HurryForTurn();
      }
      // Run until the refresh has ended, or until the panel has also released
      // the image.
      const bool toRest = draw(2) == 0;
      StepWhile([this] { return panel.Busy(); });
      if (toRest) {
        RunOut(100'000);
        panel.Tick(clock.now + 1'000'000);
      }
      ASSERT_FALSE(panel.Failed());
      if (!panel.LastShow().givenUp) {
        ++shownBy.at(std::to_underlying(panel.LastShow().mode));
        const bool black = panel.LastShow().graysLeftOut;
        const auto wanted = [&level, black, top = levels - 1](std::size_t x, std::size_t y) {
          const std::uint32_t is = level(x, y);
          return black && is != top ? 0U : is;
        };
        ASSERT_TRUE(Shows(wanted, levels));
      }
      ASSERT_EQ(panel.PlanesUnexpected(), 0U);
      // The image is destroyed after this, so the panel must not call it again.
      panel.Abandon();
      StepWhile([this] { return panel.Busy(); });
    }
  }
  EXPECT_EQ(fake.refused, 0);
  EXPECT_GT(panel.PlanesChecked(), 100U);
  EXPECT_GT(startedAtOnce, 50U);
  for (const std::size_t shown : shownBy) {
    EXPECT_GT(shown, 50U);
  }
}

TEST_F(PlanePanelTest, GivesAPictureWrittenAheadAGrayPassOnlyIfItHasGrays) {
  UseLevels(4);
  fake.keeping = PlaneKeeping::kCopying;
  ASSERT_TRUE(panel.Start());
  // Show an image with grays, and then write ahead an image in four levels that
  // uses only black and white.
  Picture bands(4, Bands);
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kHalf, 0));
  RunOut();
  ASSERT_TRUE(panel.LastShow().grays);
  const auto plain = [](std::size_t x, std::size_t y) { return 3 * Squares(x, y); };
  Picture picture(4, plain);
  ASSERT_TRUE(panel.Prepare(picture));
  RunOut();
  const std::size_t grayPasses = fake.Count(Op::kGrayRefresh);
  ASSERT_TRUE(panel.Show(picture, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
  EXPECT_FALSE(panel.LastShow().grays);
  EXPECT_EQ(fake.Count(Op::kGrayRefresh), grayPasses);
  EXPECT_TRUE(Shows(plain, 4));
}

TEST_F(PlanePanelTest, WritesAPreparedPictureAgainOnceASwitchOffHasMovedThePlanes) {
  fake.keeping = PlaneKeeping::kSwapping;
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
  RunOut();
  // A fast refresh keeps the voltages on, and the panel prepares the next image
  // during that time. The voltages then go off, which swaps the planes back.
  ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kFast, 1'000'000));
  for (int round = 0; round < 100 && panel.Busy(); ++round) {
    panel.Tick(clock.now);
    fake.busy = false;
  }
  ASSERT_TRUE(panel.Prepare(squares));
  RunOut(100'000);

  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST_F(PlanePanelTest, RejectsAPictureWhileBusy) {
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 0));
  EXPECT_TRUE(panel.Busy());
  EXPECT_FALSE(panel.Show(stripes, core::RefreshMode::kFull, 0));
}

TEST_F(PlanePanelTest, StopsWhenALaterRefreshCommandFailsWithoutReportingThePictureShown) {
  fake.keeping = PlaneKeeping::kCopying;
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 0));
  StepWhile([this] { return fake.Count(Op::kRefresh) == 0; });
  ASSERT_EQ(squares.refreshes, 1);
  fake.failed = true;
  panel.Tick(clock.now);
  EXPECT_TRUE(panel.Failed());
  EXPECT_FALSE(panel.Holding());
  EXPECT_EQ(squares.shown, 0);
  EXPECT_EQ(fake.Count(Op::kStop), 1U);

  ASSERT_TRUE(panel.Start());
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kHalf);
  EXPECT_EQ(squares.shown, 1);
}

TEST_F(PlanePanelTest, StopsWhenTheControllerRejectsSleep) {
  ASSERT_TRUE(panel.Start());
  fake.failSleep = true;
  EXPECT_FALSE(panel.Sleep());
  EXPECT_TRUE(panel.Failed());
  EXPECT_EQ(fake.Count(Op::kStop), 1U);
  EXPECT_FALSE(panel.Sleep());
  EXPECT_EQ(fake.Count(Op::kSleep), 1U);
}

TEST_F(PlanePanelTest, FailsWhenTheControllerNeverFinishesAndStopsIt) {
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 0));
  for (int round = 0; round < 100 && !panel.Failed(); ++round) {
    panel.Tick(clock.now);
    clock.now += PlanePanel::kGiveUpUs / 10;  // The controller stays busy.
  }
  EXPECT_TRUE(panel.Failed());
  EXPECT_FALSE(panel.Holding());
  // The refresh switched the drive voltages on, and the controller never
  // reported its end, so only a reset can switch them off.
  EXPECT_EQ(fake.Count(Op::kRefresh), 1U);
  EXPECT_EQ(fake.Count(Op::kStop), 1U);
  EXPECT_EQ(fake.calls.back().op, Op::kStop);
  EXPECT_FALSE(fake.powered);
  // The panel accepts no more requests, and sends no more commands to the
  // controller.
  EXPECT_FALSE(panel.Show(squares, core::RefreshMode::kFull, 0));
  EXPECT_FALSE(panel.Sleep());
  panel.Tick(clock.now + 1'000'000);
  EXPECT_EQ(fake.calls.back().op, Op::kStop);

  // After another Start(), the panel uses a refresh that does not depend on the
  // shown image.
  ASSERT_TRUE(panel.Start());
  EXPECT_FALSE(panel.Failed());
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kHalf);
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST_F(PlanePanelTest, WaitsForARefreshAsLongAsAControllerMayTake) {
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 0));
  StepWhile([this] { return fake.Count(Op::kRefresh) == 0; });
  ASSERT_EQ(fake.Count(Op::kRefresh), 1U);
  // The controller stays busy for as long as a driver waits for it.
  fake.busy = true;
  for (int round = 0; round < 10; ++round) {
    clock.now += hw::kLongestBusyUs / 10;
    panel.Tick(clock.now);
  }
  EXPECT_FALSE(panel.Failed());
  EXPECT_EQ(fake.Count(Op::kStop), 0U);
  RunOut();
  EXPECT_FALSE(panel.Failed());
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST_F(PlanePanelTest, StopsAControllerThatRejectsAWriteWhileItsVoltagesAreOn) {
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  // The voltages stay on after this image, for the next one.
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 2'000'000));
  StepWhile([this] { return panel.Busy(); });
  ASSERT_TRUE(fake.powered);
  fake.failWrites = true;
  if (panel.Show(stripes, core::RefreshMode::kFast, 0)) {
    StepWhile([this] { return !panel.Failed(); });
  }
  EXPECT_TRUE(panel.Failed());
  EXPECT_EQ(fake.Count(Op::kStop), 1U);
  EXPECT_FALSE(fake.powered);
}

TEST_F(PlanePanelTest, RecordsWhatTheControllerWasToDoWhenThePanelFails) {
  test::TraceFixture<512> trace;
  UseLevels(4);
  Picture bands(4, Bands);
  // Makes the controller finish every operation until it begins `op`, which
  // never ends.
  const auto neverFinishes = [this, &bands](Op op) {
    fake.calls.clear();
    ASSERT_TRUE(panel.Start());
    ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
    StepWhile([this, op] { return fake.Count(op) == 0; });
    fake.busy = true;
    panel.Tick(clock.now);
    EXPECT_FALSE(panel.Failed());
    clock.now += PlanePanel::kGiveUpUs + 1;
    panel.Tick(clock.now);
    EXPECT_TRUE(panel.Failed());
  };

  fake.present = false;
  EXPECT_FALSE(panel.Start());
  EXPECT_EQ(test::ArgsOf(trace, kInstantPanelFailed), (std::vector<std::uint32_t>{0}));
  fake.present = true;

  fake.failWrites = true;
  ASSERT_TRUE(panel.Start());
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  panel.Tick(clock.now);
  EXPECT_TRUE(panel.Failed());
  EXPECT_EQ(test::ArgsOf(trace, kInstantPanelFailed), (std::vector<std::uint32_t>{1}));
  fake.failWrites = false;

  ASSERT_NO_FATAL_FAILURE(neverFinishes(Op::kRefresh));
  EXPECT_EQ(test::ArgsOf(trace, kInstantPanelFailed), (std::vector<std::uint32_t>{2}));
  ASSERT_NO_FATAL_FAILURE(neverFinishes(Op::kGrayRefresh));
  EXPECT_EQ(test::ArgsOf(trace, kInstantPanelFailed), (std::vector<std::uint32_t>{3}));

  // The panel keeps the voltages on after this image, and switches them off
  // later.
  ASSERT_TRUE(panel.Start());
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 1'000'000));
  StepWhile([this] { return panel.Busy(); });
  clock.now += 1'000'000;
  panel.Tick(clock.now);
  ASSERT_TRUE(fake.busy);
  clock.now += PlanePanel::kGiveUpUs + 1;
  panel.Tick(clock.now);
  EXPECT_TRUE(panel.Failed());
  EXPECT_EQ(test::ArgsOf(trace, kInstantPanelFailed), (std::vector<std::uint32_t>{4}));

  ASSERT_TRUE(panel.Start());
  fake.failSleep = true;
  EXPECT_FALSE(panel.Sleep());
  EXPECT_EQ(test::ArgsOf(trace, kInstantPanelFailed), (std::vector<std::uint32_t>{5}));
}

TEST_F(PlanePanelTest, ForgetsWhatThePlanesHoldWhenItSleeps) {
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 0));
  RunOut();
  ASSERT_TRUE(panel.Sleep());
  ASSERT_TRUE(panel.Start());

  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kHalf);
}

// ---- Checking the planes ----

TEST_F(PlanePanelTest, ReadsNothingBackUnlessToldTo) {
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 0));
  RunOut();
  EXPECT_EQ(fake.reads, 0);
  EXPECT_EQ(panel.PlanesChecked(), 0U);
}

void ShowSome(PlanePanel& panel, const std::function<void()>& runOut) {
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
  runOut();
  ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kFast, 0));
  runOut();
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 1'000'000));
  runOut();
  ASSERT_TRUE(panel.Prepare(stripes));
  runOut();
}

TEST_F(PlanePanelTest, FindsThatThePlanesHoldWhatItExpectsOnAPanelThatSwaps) {
  fake.keeping = PlaneKeeping::kSwapping;
  panel.CheckPlanes();
  ASSERT_TRUE(panel.Start());
  ShowSome(panel, [this] { RunOut(100'000); });

  EXPECT_GT(panel.PlanesChecked(), 3U);
  EXPECT_EQ(panel.PlanesUnexpected(), 0U);
}

TEST_F(PlanePanelTest, FindsThatThePlanesHoldWhatItExpectsOnAPanelThatCopies) {
  fake.keeping = PlaneKeeping::kCopying;
  panel.CheckPlanes();
  ASSERT_TRUE(panel.Start());
  ShowSome(panel, [this] { RunOut(100'000); });

  EXPECT_GT(panel.PlanesChecked(), 3U);
  EXPECT_EQ(panel.PlanesUnexpected(), 0U);
}

TEST_F(PlanePanelTest, FindsThatThePlanesHoldWhatItExpectsAfterAGrayPass) {
  UseLevels(4);
  panel.CheckPlanes();
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  RunOut();

  EXPECT_GT(panel.PlanesChecked(), 0U);
  EXPECT_EQ(panel.PlanesUnexpected(), 0U);
}

TEST_F(PlanePanelTest, CountsAPlaneThatDoesNotHoldWhatItShould) {
  fake.keeping = PlaneKeeping::kCopying;
  panel.CheckPlanes();
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
  RunOut();
  ASSERT_EQ(panel.PlanesUnexpected(), 0U);

  // The test changes the old-image plane without the panel's knowledge, and the
  // next check finds the change.
  std::uint8_t& changed = fake.Plane(DisplayPlane::kOld)[17];
  changed = static_cast<std::uint8_t>(changed ^ 0x0FU);
  ASSERT_TRUE(panel.Prepare(stripes));
  RunOut();
  EXPECT_EQ(panel.PlanesUnexpected(), 1U);
}

// The contents that the plane check found in the new-image plane and in the
// old-image plane where they were not as expected: the arguments of
// new_plane_found and old_plane_found in the trace, in order.
struct Found {
  std::vector<std::uint32_t> newPlane;
  std::vector<std::uint32_t> oldPlane;
};
template <std::size_t Capacity>
Found FoundIn(test::TraceFixture<Capacity>& trace) {
  std::array<core::TraceRecord, Capacity> records{};
  const std::size_t count = trace.tracer.Drain(records);
  Found found;
  for (std::size_t i = 0; i < count; ++i) {
    if (records.at(i).id == kInstantNewPlaneFound) {
      found.newPlane.push_back(records.at(i).arg);
    } else if (records.at(i).id == kInstantOldPlaneFound) {
      found.oldPlane.push_back(records.at(i).arg);
    }
  }
  return found;
}

TEST_F(PlanePanelTest, ReportsThatAPlaneHeldWhatTheOtherShouldWhenTheySwapped) {
  test::TraceFixture<512> trace;
  fake.keeping = PlaneKeeping::kSwapping;
  panel.CheckPlanes();
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
  RunOut();
  // The voltages stay on after a fast refresh, so the planes differ, and the
  // new-image plane still contains the previous image.
  ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kFast, 1'000'000));
  StepWhile([this] { return panel.Busy(); });
  ASSERT_EQ(panel.PlanesUnexpected(), 0U);
  static_cast<void>(FoundIn(trace));

  std::swap(fake.Plane(DisplayPlane::kNew), fake.Plane(DisplayPlane::kOld));
  panel.Tick(clock.now + 1);
  EXPECT_EQ(panel.PlanesUnexpected(), 2U);
  const Found found = FoundIn(trace);
  EXPECT_EQ(found.newPlane, std::vector<std::uint32_t>{2});
  EXPECT_EQ(found.oldPlane, std::vector<std::uint32_t>{2});
}

TEST_F(PlanePanelTest, ReportsThatAPlaneHeldTheMarksOfTheGrayPassOrWhite) {
  test::TraceFixture<512> trace;
  UseLevels(4);
  fake.keeping = PlaneKeeping::kSwapping;
  panel.CheckPlanes();
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture bands(4, Bands);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 0));
  RunOut();
  // After a fast refresh and a gray pass, the voltages go off, and the panel
  // writes the image again into the old-image plane. The panel then does not
  // know the contents of the new-image plane, and the check reports them: here,
  // the marks of every gray.
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFast, 0));
  StepWhile([this] { return panel.Holding() || panel.Busy(); });
  ASSERT_EQ(fake.newAtGray.size(), 1U);
  const std::vector<std::uint8_t> dark = fake.newAtGray.back();
  ASSERT_TRUE(panel.LastShow().settled);
  ASSERT_EQ(panel.PlanesUnexpected(), 0U);
  static_cast<void>(FoundIn(trace));

  fake.Plane(DisplayPlane::kNew) = dark;
  std::fill(fake.Plane(DisplayPlane::kOld).begin(), fake.Plane(DisplayPlane::kOld).end(), std::uint8_t{0xFF});
  panel.Tick(clock.now + 1);
  EXPECT_EQ(panel.PlanesUnexpected(), 1U) << "the old-image plane; the new one's contents are not known";
  const Found found = FoundIn(trace);
  EXPECT_EQ(found.newPlane, std::vector<std::uint32_t>{4});
  EXPECT_EQ(found.oldPlane, std::vector<std::uint32_t>{6});
}

TEST_F(PlanePanelTest, ReportsThatAPlaneHeldThePictureShownOrNothingItKnows) {
  test::TraceFixture<512> trace;
  UseLevels(4);
  panel.CheckPlanes();
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  // The voltages stay on after the gray pass, so the planes contain its marks.
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 1'000'000));
  StepWhile([this] { return fake.Count(Op::kRefresh) == 0; });
  const std::vector<std::uint8_t> picture = fake.Plane(DisplayPlane::kNew);
  StepWhile([this] { return fake.Count(Op::kGrayRefresh) == 0 || panel.Busy(); });
  ASSERT_TRUE(panel.LastShow().grays);
  ASSERT_EQ(panel.PlanesUnexpected(), 0U);
  static_cast<void>(FoundIn(trace));

  fake.Plane(DisplayPlane::kNew) = picture;
  std::fill(fake.Plane(DisplayPlane::kOld).begin(), fake.Plane(DisplayPlane::kOld).end(), std::uint8_t{0x5A});
  panel.Tick(clock.now + 1);
  EXPECT_EQ(panel.PlanesUnexpected(), 2U);
  const Found found = FoundIn(trace);
  EXPECT_EQ(found.newPlane, std::vector<std::uint32_t>{3});
  EXPECT_EQ(found.oldPlane, std::vector<std::uint32_t>{0});
}

TEST_F(PlanePanelTest, FindsThePictureWrittenAheadInTheNewImagePlaneThatASwitchOffLeftUnknown) {
  test::TraceFixture<512> trace;
  fake.keeping = PlaneKeeping::kSwapping;
  panel.CheckPlanes();
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 1'000'000));
  StepWhile([this] { return panel.Busy(); });
  ASSERT_TRUE(panel.Prepare(stripes));
  StepWhile([this] { return panel.Busy(); });
  static_cast<void>(FoundIn(trace));

  // The voltages go off. The panel writes the shown image again, and then reads
  // the planes back.
  clock.now += 2'000'000;
  RunOut();
  EXPECT_EQ(panel.PlanesUnexpected(), 0U);
  const Found found = FoundIn(trace);
  ASSERT_FALSE(found.newPlane.empty());
  EXPECT_EQ(found.newPlane.front(), 7U);
  EXPECT_TRUE(found.oldPlane.empty());
}

TEST_F(PlanePanelTest, GivesUpReadingAControllerThatCannotBeRead) {
  fake.readable = false;
  panel.CheckPlanes();
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 0));
  RunOut();
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kFull, 0));
  RunOut();

  EXPECT_EQ(panel.PlanesChecked(), 0U);
  EXPECT_EQ(fake.reads, 0);
  EXPECT_FALSE(panel.Failed());
  EXPECT_TRUE(Shows(Stripes, 2));
}

TEST_F(PlanePanelTest, PostponesReadingThePlanesWhenAPictureIsShown) {
  panel.CheckPlanes();
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture stripes(2, Stripes);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kHalf, 1'000'000));
  // Run one step at a time until the panel begins to read the planes.
  for (int step = 0; step < 1000 && fake.reads == 0; ++step) {
    panel.Tick(clock.now);
    fake.busy = false;
  }
  ASSERT_GT(fake.reads, 0);
  ASSERT_EQ(panel.PlanesChecked(), 0U);

  // The panel shows the image immediately, and postpones the reading.
  ASSERT_TRUE(panel.Show(stripes, core::RefreshMode::kFast, 0));
  RunOut(100'000);
  EXPECT_TRUE(Shows(Stripes, 2));
  EXPECT_GT(panel.PlanesChecked(), 0U);
  EXPECT_EQ(panel.PlanesUnexpected(), 0U);
}

}  // namespace
}  // namespace bn::hw
