#include "hw/level_panel.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>
#include <vector>

#include "core/display.h"
#include "display_fakes.h"
#include "hw/level_controller.h"
#include "hw/level_frames.h"
#include "hw/trace_ids.h"
#include "made_up_picture.h"
#include "trace_fakes.h"

namespace bn::hw {
namespace {

using test::Bands;
using test::Squares;
using Picture = test::MadeUpPicture;

constexpr core::DisplaySize kSize = test::kMadeUpPanel;

// A fake controller that keeps its two four-level images here. It records each
// refresh requested. A refresh ends once the test sets `busy` false, and the
// controller then copies the next image over the one shown if the refresh was
// sent.
class FakeLevels final : public LevelController {
 public:
  core::DisplaySize Size() const noexcept override { return kSize; }
  [[nodiscard]] bool Start() noexcept override {
    if (!present) {
      return false;
    }
    shown.assign(LevelRowBytes(kSize.width) * kSize.height, 0xFF);
    next = shown;
    started = true;
    return true;
  }
  std::span<std::uint8_t> NextImage() noexcept override {
    if (!started || Busy()) {
      return {};
    }
    return next;
  }
  [[nodiscard]] bool StartRefresh(core::RefreshMode mode) noexcept override {
    if (!started || Busy() || refuse) {
      return false;
    }
    refreshes.push_back(mode);
    busy = true;
    pending = true;
    return true;
  }
  bool Busy() noexcept override {
    if (!busy && pending) {
      pending = false;
      if (send) {
        shown = next;
      }
    }
    return busy;
  }
  bool LastSent() const noexcept override { return send; }
  bool LastExact() const noexcept override { return exact; }
  [[nodiscard]] bool Sleep() noexcept override {
    started = false;
    return voltagesFall;
  }

  // The level the panel shows at (x, y), as the image shown has it.
  std::uint32_t LevelAt(std::size_t x, std::size_t y) const {
    const unsigned byte = shown[(y * LevelRowBytes(kSize.width)) + (x / 4)];
    return (byte >> (6 - (2 * (x % 4)))) & 3U;
  }

  bool present = true;
  bool started = false;
  bool busy = false;
  bool pending = false;
  bool send = true;          // Its refreshes are sent,
  bool exact = true;         // with every row in time.
  bool voltagesFall = true;  // It can switch the panel's voltages off.
  bool refuse = false;       // It rejects a refresh.
  std::vector<std::uint8_t> shown;
  std::vector<std::uint8_t> next;
  std::vector<core::RefreshMode> refreshes;
};

// Each of sixteen levels in a band of 4 columns.
std::uint32_t FineBands(std::size_t x, std::size_t /*y*/) { return static_cast<std::uint32_t>(x / 4); }

// The panel's level for a picture's level: the nearest of four, with halves
// rounded up.
std::uint32_t Nearest(std::uint32_t level, std::uint32_t levels) {
  return ((level * 3 * 2) + (levels - 1)) / (2 * (levels - 1));
}

class LevelPanelTest : public ::testing::Test {
 public:
  // Lets the panel do all the work it can, with the controller finishing each
  // refresh at once, until the panel holds nothing and is not busy.
  void RunOut() {
    for (int round = 0; round < 10'000 && (panel.Busy() || panel.Holding()); ++round) {
      panel.Tick(clock.now + 10'000);
      fake.busy = false;
      clock.now += 10'000;
    }
  }

  // The panel shows the picture `level` in `levels`, every pixel.
  ::testing::AssertionResult Shows(const Picture::Level& level, std::uint32_t levels) const {
    for (std::size_t y = 0; y < kSize.height; ++y) {
      for (std::size_t x = 0; x < kSize.width; ++x) {
        const std::uint32_t want = levels == 2 ? (level(x, y) != 0 ? 3 : 0) : Nearest(level(x, y), levels);
        if (fake.LevelAt(x, y) != want) {
          return ::testing::AssertionFailure()
                 << "at (" << x << ", " << y << ") the panel shows " << fake.LevelAt(x, y) << ", not " << want;
        }
      }
    }
    return ::testing::AssertionSuccess();
  }

  FakeLevels fake;
  test::FakeClock clock;
  LevelPanel panel{fake, clock};
};

TEST_F(LevelPanelTest, ShowsAPicturesGraysInOneRefreshAndRequestsEachStripOnce) {
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  EXPECT_TRUE(panel.Holding());
  RunOut();

  EXPECT_TRUE(Shows(Bands, 4));
  EXPECT_EQ(fake.refreshes, (std::vector<core::RefreshMode>{core::RefreshMode::kFull}));
  EXPECT_EQ(bands.asked, static_cast<int>(bands.StripCount()));
  EXPECT_EQ(bands.refreshes, 1);
  EXPECT_EQ(bands.shown, 1);
  EXPECT_FALSE(panel.Holding());
  EXPECT_FALSE(panel.Busy());
  const core::ShowReport& report = panel.LastShow();
  EXPECT_EQ(report.mode, core::RefreshMode::kFull);
  EXPECT_TRUE(report.grays);
  EXPECT_FALSE(report.graysLeftOut);
  EXPECT_FALSE(report.settled);
  EXPECT_EQ(report.grayPassUs, 0U);
}

TEST_F(LevelPanelTest, ShowsAPictureOfTwoOrSixteenLevelsInTheNearestOfFour) {
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 0));
  RunOut();
  EXPECT_TRUE(Shows(Squares, 2));
  EXPECT_FALSE(panel.LastShow().grays);

  Picture fine(16, FineBands);
  ASSERT_TRUE(panel.Show(fine, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_TRUE(Shows(FineBands, 16));
  EXPECT_TRUE(panel.LastShow().grays);
}

TEST_F(LevelPanelTest, ConvertsEveryPackedByteToFourLevels) {
  ASSERT_TRUE(panel.Start());
  for (const auto levels : {2U, 16U}) {
    const auto pixels = test::EveryPackedByte(kSize.width, levels);
    Picture picture(levels, pixels);
    ASSERT_TRUE(panel.Show(picture, core::RefreshMode::kFull, 0));
    RunOut();
    EXPECT_TRUE(Shows(pixels, levels)) << "source levels " << levels;
  }
}

TEST_F(LevelPanelTest, WritesStripsThatAreColumnsOfThePanelEachInItsPlace) {
  ASSERT_TRUE(panel.Start());
  // Strips four columns wide, as a turned page arrives, and twelve wide, with a
  // last strip of four.
  for (const std::uint16_t across : {std::uint16_t{4}, std::uint16_t{12}}) {
    Picture bands(
        4, [](std::size_t x, std::size_t y) { return static_cast<std::uint32_t>((x + y) % 4); }, across, true);
    ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
    RunOut();
    EXPECT_TRUE(Shows([](std::size_t x, std::size_t y) { return static_cast<std::uint32_t>((x + y) % 4); }, 4))
        << across;
  }
}

TEST_F(LevelPanelTest, MakesAFastRefreshAHalfOneUntilItKnowsWhatThePanelShows) {
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  // After Start(), the panel shows whatever it showed before, which is not
  // known.
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kHalf);
  Picture bands(4, Bands);
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);

  EXPECT_EQ(fake.refreshes, (std::vector<core::RefreshMode>{core::RefreshMode::kHalf, core::RefreshMode::kFast}));

  // And after Sleep() and Start().
  ASSERT_TRUE(panel.Sleep());
  ASSERT_TRUE(panel.Start());
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kHalf);
}

TEST_F(LevelPanelTest, ShowsAPreparedPictureWithAFastRefreshThatStartsAtOnce) {
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  // The panel prepares nothing ahead while a fast refresh would not be correct.
  Picture bands(4, Bands);
  EXPECT_FALSE(panel.Prepare(bands));
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 0));
  RunOut();

  ASSERT_TRUE(panel.Prepare(bands));
  RunOut();
  EXPECT_EQ(bands.asked, static_cast<int>(bands.StripCount()));
  EXPECT_TRUE(Shows(Squares, 2));  // Not shown yet.
  EXPECT_TRUE(panel.Prepare(bands));
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFast, 0));
  EXPECT_EQ(bands.refreshes, 1);  // At once.
  RunOut();
  EXPECT_EQ(bands.asked, static_cast<int>(bands.StripCount()));
  EXPECT_TRUE(Shows(Bands, 4));
  EXPECT_TRUE(panel.LastShow().grays);

  // A picture that is prepared, and then overwritten because another is shown,
  // is requested again when it is shown.
  ASSERT_TRUE(panel.Prepare(squares));
  RunOut();
  Picture fine(16, FineBands);
  ASSERT_TRUE(panel.Show(fine, core::RefreshMode::kFast, 0));
  RunOut();
  const int asked = squares.asked;
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(squares.asked, asked + static_cast<int>(squares.StripCount()));
  EXPECT_TRUE(Shows(Squares, 2));
}

TEST_F(LevelPanelTest, StopsWritingAPictureAheadOnceItIsAbandonedAndWritesItInFullIfShown) {
  ASSERT_TRUE(panel.Start());
  Picture squares(2, Squares);
  Picture bands(4, Bands);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 0));
  RunOut();

  // One strip written ahead, and then the picture is abandoned.
  bands.ready = 1;
  ASSERT_TRUE(panel.Prepare(bands));
  panel.Tick(clock.now + 10'000);
  ASSERT_EQ(bands.asked, 1);
  ASSERT_TRUE(panel.Busy());
  EXPECT_TRUE(panel.Abandon());
  EXPECT_FALSE(panel.Busy());
  bands.ready = std::numeric_limits<std::size_t>::max();
  RunOut();
  EXPECT_EQ(bands.asked, 1);
  EXPECT_FALSE(panel.Abandon());
  EXPECT_TRUE(Shows(Squares, 2));

  // Shown by a fast refresh, the picture is written in full first, not treated
  // as already written ahead.
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFast, 0));
  EXPECT_EQ(bands.refreshes, 0);
  RunOut();
  EXPECT_EQ(bands.asked, 1 + static_cast<int>(bands.StripCount()));
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);
  EXPECT_TRUE(Shows(Bands, 4));
}

TEST_F(LevelPanelTest, ContinuesWritingAPictureItIsWritingAheadWhenItIsShown) {
  // By any refresh: each of them shows the next image, which holds the strips
  // written ahead.
  test::TraceFixture<512> trace;
  for (const core::RefreshMode mode : {core::RefreshMode::kFast, core::RefreshMode::kHalf, core::RefreshMode::kFull}) {
    LevelPanel levels{fake, clock};
    ASSERT_TRUE(levels.Start());
    Picture squares(2, Squares);
    Picture bands(4, Bands);
    ASSERT_TRUE(levels.Show(squares, core::RefreshMode::kFull, 0));
    for (int round = 0; round < 100 && levels.Busy(); ++round) {
      levels.Tick(clock.now + 10'000);
      fake.busy = false;
    }
    ASSERT_FALSE(levels.Busy());
    static_cast<void>(test::ArgsOf(trace, kSpanPicturePass));

    // One strip written ahead. Meanwhile the panel accepts no other picture.
    bands.ready = 1;
    ASSERT_TRUE(levels.Prepare(bands));
    levels.Tick(clock.now + 10'000);
    ASSERT_EQ(bands.asked, 1);
    ASSERT_TRUE(levels.Busy());
    EXPECT_FALSE(levels.Show(squares, mode, 0));
    // The panel times only the strips it writes after the request, which take
    // no time by this clock.
    clock.now += 5'000;
    ASSERT_TRUE(levels.Show(bands, mode, 0));
    EXPECT_TRUE(levels.Holding());
    EXPECT_EQ(bands.refreshes, 0);
    bands.ready = std::numeric_limits<std::size_t>::max();
    for (int round = 0; round < 100 && (levels.Busy() || levels.Holding()); ++round) {
      levels.Tick(clock.now + 10'000);
      fake.busy = false;
    }
    EXPECT_EQ(bands.asked, static_cast<int>(bands.StripCount())) << std::to_underlying(mode);
    EXPECT_EQ(bands.refreshes, 1);
    EXPECT_EQ(bands.shown, 1);
    EXPECT_EQ(levels.LastShow().mode, mode);
    EXPECT_TRUE(levels.LastShow().grays);
    EXPECT_EQ(levels.LastShow().writeUs, 0U);
    EXPECT_TRUE(Shows(Bands, 4)) << std::to_underlying(mode);
    // The strips written ahead are a pass of their own in the trace, and the
    // rest are the strips for the refresh.
    EXPECT_EQ(test::ArgsOf(trace, kSpanPicturePass), (std::vector<std::uint32_t>{3, 0}));
    fake.refreshes.clear();
  }
}

TEST_F(LevelPanelTest, WaitsForAStripThatIsNotReady) {
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  bands.ready = 1;
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  panel.Tick(clock.now);
  EXPECT_EQ(bands.asked, 1);
  EXPECT_FALSE(panel.WorkWaiting());
  bands.ready = 2;
  EXPECT_TRUE(panel.WorkWaiting());
  bands.ready = std::numeric_limits<std::size_t>::max();
  RunOut();
  EXPECT_TRUE(Shows(Bands, 4));
}

TEST_F(LevelPanelTest, GivesUpAPictureWhenAStripFailsOrItIsAbandonedBeforeItsRefresh) {
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  bands.failAt = 1;
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  RunOut();
  EXPECT_TRUE(panel.LastShow().givenUp);
  EXPECT_TRUE(fake.refreshes.empty());
  EXPECT_FALSE(panel.Holding());
  EXPECT_FALSE(panel.Failed());

  Picture squares(2, Squares);
  squares.ready = 1;
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFull, 0));
  panel.Tick(clock.now);
  EXPECT_TRUE(panel.Abandon());
  EXPECT_FALSE(panel.Holding());
  EXPECT_FALSE(panel.Busy());
  EXPECT_TRUE(panel.LastShow().givenUp);
  EXPECT_TRUE(fake.refreshes.empty());
  EXPECT_FALSE(panel.Abandon());
}

TEST_F(LevelPanelTest, LetsARefreshUnderWayFinishWhenItsPictureIsAbandoned) {
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  for (int i = 0; i < 100 && fake.refreshes.empty(); ++i) {
    panel.Tick(clock.now);
  }
  ASSERT_EQ(fake.refreshes.size(), 1U);
  EXPECT_TRUE(panel.Abandon());
  EXPECT_TRUE(panel.Busy());
  fake.busy = false;
  RunOut();
  EXPECT_EQ(bands.shown, 0);  // Nothing notifies the picture that it was shown.
  EXPECT_TRUE(Shows(Bands, 4));
  EXPECT_FALSE(panel.LastShow().givenUp);
}

TEST_F(LevelPanelTest, RejectsAPictureWhileBusyOrNotStartedOrWithAnUnsupportedLevelCount) {
  Picture bands(4, Bands);
  EXPECT_FALSE(panel.Show(bands, core::RefreshMode::kFull, 0));
  fake.present = false;
  EXPECT_FALSE(panel.Start());
  EXPECT_TRUE(panel.Failed());
  fake.present = true;
  ASSERT_TRUE(panel.Start());
  EXPECT_FALSE(panel.Failed());
  Picture odd(3, Bands);
  EXPECT_FALSE(panel.Show(odd, core::RefreshMode::kFull, 0));
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  Picture squares(2, Squares);
  EXPECT_FALSE(panel.Show(squares, core::RefreshMode::kFull, 0));
  EXPECT_FALSE(panel.Sleep());
  RunOut();
  EXPECT_TRUE(panel.Sleep());
}

TEST_F(LevelPanelTest, FailsWhenARefreshWasNotSentAndDoesNotCallThePictureShown) {
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  RunOut();
  ASSERT_EQ(bands.shown, 1);

  // The controller could not send this one: the panel still shows the bands.
  fake.send = false;
  Picture squares(2, Squares);
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(squares.refreshes, 1);
  EXPECT_EQ(squares.shown, 0) << "the picture is not on the panel";
  EXPECT_TRUE(panel.Failed());
  EXPECT_FALSE(panel.Holding());
  EXPECT_EQ(panel.LastShow().shownAtUs, 0U);
  EXPECT_FALSE(panel.LastShow().grays);
  EXPECT_FALSE(panel.Show(squares, core::RefreshMode::kFast, 0)) << "nothing more until Start()";

  // Started again, the panel does not know what it shows, and so makes a
  // half refresh of a fast one.
  fake.send = true;
  ASSERT_TRUE(panel.Start());
  EXPECT_FALSE(panel.Failed());
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(squares.shown, 1);
  EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kHalf);
  EXPECT_NE(panel.LastShow().shownAtUs, 0U);
}

TEST_F(LevelPanelTest, DrivesEveryPixelAfterARefreshSomeOfWhoseRowsDidNotArrive) {
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  RunOut();
  Picture squares(2, Squares);
  fake.exact = false;
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  // The page is on the panel but for a row or two, so nothing has failed.
  EXPECT_EQ(squares.shown, 1);
  EXPECT_FALSE(panel.Failed());

  // A fast refresh would leave those rows wrong wherever the images agree.
  fake.exact = true;
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFast, 0));
  RunOut();
  ASSERT_TRUE(panel.Show(squares, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_EQ(fake.refreshes, (std::vector{core::RefreshMode::kFull, core::RefreshMode::kFast, core::RefreshMode::kHalf,
                                         core::RefreshMode::kFast}));
}

TEST_F(LevelPanelTest, FailsWhenItsVoltagesCannotBeSwitchedOffForSleep) {
  ASSERT_TRUE(panel.Start());
  fake.voltagesFall = false;
  EXPECT_FALSE(panel.Sleep());
  EXPECT_TRUE(panel.Failed());
  fake.voltagesFall = true;
  ASSERT_TRUE(panel.Start());
  EXPECT_FALSE(panel.Failed());
  EXPECT_TRUE(panel.Sleep());
  EXPECT_FALSE(panel.Failed());
}

TEST_F(LevelPanelTest, FailsWhenTheControllerRejectsARefreshOrNeverFinishesOne) {
  ASSERT_TRUE(panel.Start());
  Picture bands(4, Bands);
  fake.refuse = true;
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  for (int i = 0; i < 100 && !panel.Failed(); ++i) {
    panel.Tick(clock.now);
  }
  EXPECT_TRUE(panel.Failed());
  EXPECT_FALSE(panel.Holding());

  fake.refuse = false;
  ASSERT_TRUE(panel.Start());
  ASSERT_TRUE(panel.Show(bands, core::RefreshMode::kFull, 0));
  for (int i = 0; i < 100 && fake.refreshes.empty(); ++i) {
    panel.Tick(clock.now);
  }
  ASSERT_EQ(fake.refreshes.size(), 1U);
  clock.now += LevelPanel::kGiveUpUs + 1;
  panel.Tick(clock.now);
  EXPECT_TRUE(panel.Failed());
}

}  // namespace
}  // namespace bn::hw
