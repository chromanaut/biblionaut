#include "desktop/panel_view.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <utility>
#include <vector>

#include "hw/plane_controller.h"
#include "trace_fakes.h"

namespace {

using bn::core::RefreshMode;
using bn::hw::AfterRefresh;
using bn::hw::DisplayPlane;
using bn::hw::PanelView;
using bn::hw::ReadingTurn;
using bn::hw::RefreshStage;
using bn::hw::SimDisplay;
using bn::hw::StageAt;
using bn::hw::TitleFor;
using bn::hw::ViewTurn;

constexpr std::size_t kWidth = 800;
constexpr std::size_t kHeight = 480;
constexpr std::size_t kRowBytes = 100;

struct ViewFixture {
  bn::test::FakeClock clock;
  SimDisplay display{clock, bn::hw::X4(), ""};

  ViewFixture() { EXPECT_TRUE(display.Start()); }

  // Shows a white image with black pixels at `blacks` (x and y on the panel)
  // with a refresh of `mode`, and waits until the refresh has ended.
  void Show(const std::vector<std::pair<std::size_t, std::size_t>>& blacks, RefreshMode mode = RefreshMode::kFull) {
    std::vector<std::uint8_t> rows(kRowBytes * kHeight, 0xFF);
    for (const auto& [x, y] : blacks) {
      rows[(y * kRowBytes) + (x / 8)] &= static_cast<std::uint8_t>(~(0x80U >> (x % 8)));
    }
    ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, rows));
    ASSERT_TRUE(display.StartRefresh(mode, AfterRefresh::kStayPowered));
    clock.now += 10'000'000;
    ASSERT_FALSE(display.Busy());
  }
};

std::size_t CountBlack(const PanelView& view) {
  std::size_t count = 0;
  for (const std::uint32_t pixel : view.Pixels()) {
    count += pixel == PanelView::kBlack ? 1 : 0;
  }
  return count;
}

TEST(PanelView, ShowsThePanelTurnedTheWayABookIsRead) {
  ViewFixture f;
  // The first pixel of the first row and the last pixel of the last row are
  // black.
  f.Show({{0, 0}, {kWidth - 1, kHeight - 1}});
  PanelView view({.width = kWidth, .height = kHeight}, ReadingTurn::kClockwise);
  EXPECT_EQ(view.Turn(), ViewTurn::kAsRead);
  ASSERT_TRUE(view.Update(f.display, f.clock.now));

  ASSERT_EQ(view.Size().width, kHeight);
  ASSERT_EQ(view.Size().height, kWidth);
  ASSERT_EQ(view.Pixels().size(), kWidth * kHeight);
  EXPECT_EQ(CountBlack(view), 2u);
  // After a quarter-turn clockwise, the panel's first row is the window's right
  // edge, from the top, and its last row is the left edge.
  EXPECT_EQ(view.Pixels()[kHeight - 1], PanelView::kBlack);             // Top right.
  EXPECT_EQ(view.Pixels()[(kWidth - 1) * kHeight], PanelView::kBlack);  // Bottom left.
  EXPECT_EQ(view.Pixels()[0], PanelView::kWhite);                       // Top left.
  EXPECT_EQ(view.Pixels()[(kWidth * kHeight) - 1], PanelView::kWhite);  // Bottom right.
}

TEST(PanelView, TurnsThePanelWhicheverWayTheDeviceIsRead) {
  // The first two pixels of the panel's first row are black. Their positions in
  // the view show how the view turned the panel.
  constexpr bn::core::DisplaySize kSmall{.width = 16, .height = 8};
  const bn::hw::DeviceProfile device{
      .name = "small",
      .panel = kSmall,
      .times = {.fullRefreshUs = 10, .halfRefreshUs = 10, .fastRefreshUs = 10, .powerOffUs = 10},
      .buttons = {}};
  bn::test::FakeClock clock;
  SimDisplay display(clock, device, "");
  ASSERT_TRUE(display.Start());
  std::vector<std::uint8_t> rows(kSmall.RowBytes() * kSmall.height, 0xFF);
  rows[0] = 0x3F;
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, rows));
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  clock.now = 1'000;

  struct Expected {
    ReadingTurn turn;
    std::size_t width;
    std::size_t firstAt;   // The index of the first pixel in Pixels().
    std::size_t secondAt;  // The index of the second pixel.
  };
  const Expected expected[] = {
      // Not turned: the row is along the top, from the left.
      {.turn = ReadingTurn::kNone, .width = 16, .firstAt = 0, .secondAt = 1},
      // A quarter-turn clockwise: down the right edge from the top.
      {.turn = ReadingTurn::kClockwise, .width = 8, .firstAt = 7, .secondAt = (1 * 8) + 7},
      // Upside down: along the bottom from the right.
      {.turn = ReadingTurn::kHalf, .width = 16, .firstAt = (7 * 16) + 15, .secondAt = (7 * 16) + 14},
      // A quarter-turn counterclockwise: up the left edge from the bottom. The
      // first pixel is in the last row of 8, and the second is in the row
      // above.
      {.turn = ReadingTurn::kAnticlockwise, .width = 8, .firstAt = 120, .secondAt = 112},
  };
  for (const Expected& e : expected) {
    PanelView view(kSmall, e.turn);
    ASSERT_TRUE(view.Update(display, clock.now));
    EXPECT_EQ(view.Size().width, e.width) << int{std::to_underlying(e.turn)};
    EXPECT_EQ(static_cast<std::size_t>(view.Size().width) * view.Size().height, kSmall.width * kSmall.height);
    EXPECT_EQ(view.Pixels()[e.firstAt], PanelView::kBlack) << int{std::to_underlying(e.turn)};
    EXPECT_EQ(view.Pixels()[e.secondAt], PanelView::kBlack) << int{std::to_underlying(e.turn)};
    std::size_t black = 0;
    for (const std::uint32_t pixel : view.Pixels()) {
      black += pixel == PanelView::kBlack ? 1 : 0;
    }
    EXPECT_EQ(black, 2u) << int{std::to_underlying(e.turn)};

    // In the panel's own orientation, the view turns nothing, whatever the
    // device's reading turn is.
    view.SetTurn(ViewTurn::kAsPanel);
    ASSERT_TRUE(view.Update(display, clock.now));
    EXPECT_EQ(view.Size().width, kSmall.width);
    EXPECT_EQ(view.Pixels()[0], PanelView::kBlack);
    EXPECT_EQ(view.Pixels()[1], PanelView::kBlack);
  }
}

TEST(PanelView, ShowsThePanelInItsOwnOrientationWhenTurned) {
  ViewFixture f;
  f.Show({{3, 0}, {kWidth - 1, 2}});
  PanelView view({.width = kWidth, .height = kHeight}, ReadingTurn::kClockwise);
  ASSERT_TRUE(view.Update(f.display, f.clock.now));

  view.SetTurn(ViewTurn::kAsPanel);
  ASSERT_TRUE(view.Update(f.display, f.clock.now));
  ASSERT_EQ(view.Size().width, kWidth);
  ASSERT_EQ(view.Size().height, kHeight);
  EXPECT_EQ(CountBlack(view), 2u);
  EXPECT_EQ(view.Pixels()[3], PanelView::kBlack);
  EXPECT_EQ(view.Pixels()[(2 * kWidth) + kWidth - 1], PanelView::kBlack);

  // Turn the view back.
  view.SetTurn(ViewTurn::kAsRead);
  ASSERT_TRUE(view.Update(f.display, f.clock.now));
  EXPECT_EQ(view.Size().width, kHeight);
  EXPECT_EQ(view.Pixels()[(3 * kHeight) + kHeight - 1], PanelView::kBlack);
}

TEST(PanelView, FlashesThroughAFullRefreshAndEndsOnTheNewPicture) {
  ViewFixture f;
  f.Show({{10, 10}});
  PanelView view({.width = kWidth, .height = kHeight}, ReadingTurn::kClockwise);
  ASSERT_TRUE(view.Update(f.display, f.clock.now));

  // Show a white image with a full refresh.
  const std::uint64_t start = f.clock.now;
  std::vector<std::uint8_t> white(kRowBytes * kHeight, 0xFF);
  ASSERT_TRUE(f.display.WriteRows(DisplayPlane::kNew, 0, white));
  ASSERT_TRUE(f.display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  const std::uint64_t length = bn::hw::X4().times.fullRefreshUs;
  EXPECT_EQ(f.display.LastRefresh().doneUs, start + length);

  // First the view shows the old image inverted.
  ASSERT_TRUE(view.Update(f.display, start));
  EXPECT_EQ(view.Stage(), RefreshStage::kInverted);
  EXPECT_EQ(CountBlack(view), (kWidth * kHeight) - 1);
  // Then it is all black, and then all white.
  ASSERT_TRUE(view.Update(f.display, start + (length / 2)));
  EXPECT_EQ(view.Stage(), RefreshStage::kBlack);
  EXPECT_EQ(CountBlack(view), kWidth * kHeight);
  ASSERT_TRUE(view.Update(f.display, start + length - 1));
  EXPECT_EQ(view.Stage(), RefreshStage::kWhite);
  EXPECT_EQ(CountBlack(view), 0u);
  // Once the refresh has ended, it shows the new image.
  ASSERT_TRUE(view.Update(f.display, start + length));
  EXPECT_EQ(view.Stage(), RefreshStage::kAfter);
  EXPECT_EQ(CountBlack(view), 0u);
}

TEST(PanelView, ShowsAFastRefreshsPictureOnceItIsOver) {
  ViewFixture f;
  f.Show({{10, 10}});
  PanelView view({.width = kWidth, .height = kHeight}, ReadingTurn::kClockwise);
  ASSERT_TRUE(view.Update(f.display, f.clock.now));

  const std::uint64_t start = f.clock.now;
  std::vector<std::uint8_t> rows(kRowBytes * kHeight, 0xFF);
  rows[(20 * kRowBytes) + 2] = 0x00;  // Eight black pixels.
  ASSERT_TRUE(f.display.WriteRows(DisplayPlane::kNew, 0, rows));
  ASSERT_TRUE(f.display.StartRefresh(RefreshMode::kFast, AfterRefresh::kStayPowered));

  // Until the refresh ends, the view shows the previous image.
  ASSERT_TRUE(view.Update(f.display, start));
  EXPECT_EQ(view.Stage(), RefreshStage::kBefore);
  EXPECT_EQ(CountBlack(view), 1u);
  EXPECT_FALSE(view.Update(f.display, start + bn::hw::X4().times.fastRefreshUs - 1));

  // Then it shows the result of the fast refresh: the new pixels, and also the
  // previous image's pixel, because the old-image plane was white there.
  ASSERT_TRUE(view.Update(f.display, start + bn::hw::X4().times.fastRefreshUs));
  EXPECT_EQ(view.Stage(), RefreshStage::kAfter);
  EXPECT_EQ(CountBlack(view), 9u);
}

TEST(PanelView, ShowsTheGraysOfAGrayPassOnceItIsOver) {
  ViewFixture f;
  f.Show({{10, 10}, {11, 10}, {12, 10}});
  PanelView view({.width = kWidth, .height = kHeight}, ReadingTurn::kNone);
  ASSERT_TRUE(view.Update(f.display, f.clock.now));
  ASSERT_EQ(CountBlack(view), 3u);

  // The planes make the pixel at 10 dark gray and the pixel at 11 light gray,
  // and do not drive the black pixel at 12.
  const std::uint64_t start = f.clock.now;
  std::vector<std::uint8_t> dark(kRowBytes * kHeight, 0x00);
  std::vector<std::uint8_t> either(kRowBytes * kHeight, 0x00);
  dark[(10 * kRowBytes) + 1] = 0x20;
  either[(10 * kRowBytes) + 1] = 0x30;
  ASSERT_TRUE(f.display.WriteRows(DisplayPlane::kNew, 0, dark));
  ASSERT_TRUE(f.display.WriteRows(DisplayPlane::kOld, 0, either));
  ASSERT_TRUE(f.display.StartGrayRefresh(AfterRefresh::kPowerOff));

  ASSERT_TRUE(view.Update(f.display, start));
  EXPECT_EQ(view.Stage(), RefreshStage::kBefore);
  EXPECT_EQ(CountBlack(view), 3u);

  ASSERT_TRUE(view.Update(f.display, start + bn::hw::X4().times.grayRefreshUs));
  EXPECT_EQ(view.Stage(), RefreshStage::kAfter);
  EXPECT_EQ(view.Pixels()[(10 * kWidth) + 10], 0xFF555555U);
  EXPECT_EQ(view.Pixels()[(10 * kWidth) + 11], 0xFFAAAAAAU);
  EXPECT_EQ(view.Pixels()[(10 * kWidth) + 12], PanelView::kBlack);
  EXPECT_EQ(view.Pixels()[(10 * kWidth) + 13], PanelView::kWhite);
}

TEST(PanelView, ShowsTheGhostsThatThePanelKeepsUntilToldNotTo) {
  ViewFixture f;
  f.display.KeepGhosts();
  f.Show({{0, 0}});
  PanelView view({.width = kWidth, .height = kHeight}, ReadingTurn::kClockwise, ViewTurn::kAsPanel);
  ASSERT_TRUE(view.Update(f.display, f.clock.now));
  ASSERT_TRUE(f.display.WriteRows(DisplayPlane::kNew, 0, std::vector<std::uint8_t>(kRowBytes * kHeight, 0xFF)));
  // The old plane still marks the black pixel, so the refresh drives it.
  std::vector<std::uint8_t> old(kRowBytes * kHeight, 0xFF);
  old[0] = 0x7F;
  ASSERT_TRUE(f.display.WriteRows(DisplayPlane::kOld, 0, old));
  ASSERT_TRUE(f.display.StartRefresh(RefreshMode::kFast, AfterRefresh::kStayPowered));
  // Until the refresh ends, the view shows the old image with its ghosts.
  ASSERT_TRUE(view.Update(f.display, f.clock.now));
  EXPECT_EQ(view.Pixels()[0], PanelView::kBlack);
  EXPECT_EQ(view.Pixels()[1], PanelView::kWhite);
  f.clock.now += 10'000'000;
  ASSERT_TRUE(view.Update(f.display, f.clock.now));
  EXPECT_EQ(view.Pixels()[0], 0xFFF7F7F7);  // 3% darker than white.
  EXPECT_EQ(view.Pixels()[1], PanelView::kWhite);

  EXPECT_TRUE(view.Ghosts());
  view.SetGhosts(false);
  ASSERT_TRUE(view.Update(f.display, f.clock.now));
  EXPECT_EQ(view.Pixels()[0], PanelView::kWhite);
  EXPECT_FALSE(view.Update(f.display, f.clock.now));
  view.SetGhosts(true);
  ASSERT_TRUE(view.Update(f.display, f.clock.now));
  EXPECT_EQ(view.Pixels()[0], 0xFFF7F7F7);

  // A full refresh begins with the previous image inverted.
  ASSERT_FALSE(f.display.Busy());
  ASSERT_TRUE(f.display.WriteRows(DisplayPlane::kNew, 0, std::vector<std::uint8_t>(kRowBytes * kHeight, 0xFF)));
  ASSERT_TRUE(f.display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  ASSERT_TRUE(view.Update(f.display, f.clock.now));
  ASSERT_EQ(view.Stage(), RefreshStage::kInverted);
  EXPECT_EQ(view.Pixels()[0], PanelView::kBlack);
  f.clock.now += 10'000'000;
  ASSERT_TRUE(view.Update(f.display, f.clock.now));
  EXPECT_EQ(view.Pixels()[0], PanelView::kWhite);
}

TEST(PanelView, ShowsTheEarlierPicturesGhostsUntilAFastRefreshIsOver) {
  ViewFixture f;
  f.display.KeepGhosts();
  // A light gray pixel that was black before is darker than its level.
  f.Show({{0, 0}});
  f.Show({{0, 0}}, RefreshMode::kFast);
  std::vector<std::uint8_t> marks(kRowBytes * kHeight, 0x00);
  ASSERT_TRUE(f.display.WriteRows(DisplayPlane::kNew, 0, marks));
  marks[0] = 0x80;
  ASSERT_TRUE(f.display.WriteRows(DisplayPlane::kOld, 0, marks));
  ASSERT_TRUE(f.display.StartGrayRefresh(AfterRefresh::kPowerOff));
  f.clock.now += 10'000'000;
  ASSERT_FALSE(f.display.Busy());
  PanelView view({.width = kWidth, .height = kHeight}, ReadingTurn::kClockwise, ViewTurn::kAsPanel);
  ASSERT_TRUE(view.Update(f.display, f.clock.now));
  constexpr std::uint32_t kDarkenedGray = 0xFF969696;  // 170 less 12%.
  EXPECT_EQ(view.Pixels()[0], kDarkenedGray);

  // The next image is white. The gray does not change until the refresh ends.
  std::vector<std::uint8_t> old(kRowBytes * kHeight, 0xFF);
  ASSERT_TRUE(f.display.WriteRows(DisplayPlane::kNew, 0, old));
  old[0] = 0x7F;
  ASSERT_TRUE(f.display.WriteRows(DisplayPlane::kOld, 0, old));
  ASSERT_TRUE(f.display.StartRefresh(RefreshMode::kFast, AfterRefresh::kStayPowered));
  ASSERT_TRUE(view.Update(f.display, f.clock.now));
  ASSERT_EQ(view.Stage(), RefreshStage::kBefore);
  EXPECT_EQ(view.Pixels()[0], kDarkenedGray);
  f.clock.now += 10'000'000;
  ASSERT_TRUE(view.Update(f.display, f.clock.now));
  EXPECT_EQ(view.Pixels()[0], 0xFFF7F7F7);
}

TEST(TitleFor, NamesTheRefreshWhileItLastsAndTheGrayPassAsOne) {
  const SimDisplay::Refresh gray{.gray = true};
  EXPECT_STREQ(TitleFor(RefreshStage::kBefore, gray, false), "Biblionaut (gray pass)");
  EXPECT_STREQ(TitleFor(RefreshStage::kBefore, {.mode = RefreshMode::kFast}, false), "Biblionaut (fast refresh)");
  EXPECT_STREQ(TitleFor(RefreshStage::kBlack, {.mode = RefreshMode::kHalf}, false), "Biblionaut (half refresh)");
  EXPECT_STREQ(TitleFor(RefreshStage::kInverted, {.mode = RefreshMode::kFull}, false), "Biblionaut (full refresh)");
  EXPECT_STREQ(TitleFor(RefreshStage::kAfter, gray, false), "Biblionaut");
  EXPECT_STREQ(TitleFor(RefreshStage::kAfter, gray, true), "Biblionaut (asleep)");
}

TEST(PanelView, ChangesOnlyWhenThePanelsAppearanceChanges) {
  ViewFixture f;
  f.Show({{0, 0}});
  PanelView view({.width = kWidth, .height = kHeight}, ReadingTurn::kClockwise);
  EXPECT_TRUE(view.Update(f.display, f.clock.now));
  EXPECT_FALSE(view.Update(f.display, f.clock.now));
  EXPECT_FALSE(view.Update(f.display, f.clock.now + 5'000'000));

  // A new refresh is a change, even with the same image.
  f.Show({{0, 0}}, RefreshMode::kHalf);
  EXPECT_TRUE(view.Update(f.display, f.clock.now));
  EXPECT_FALSE(view.Update(f.display, f.clock.now));
}

TEST(PanelView, TakesAHalfRefreshThroughBlackAndWhite) {
  const SimDisplay::Refresh half{.mode = RefreshMode::kHalf, .startUs = 1'000, .doneUs = 1'600};
  EXPECT_EQ(StageAt(half, 0), RefreshStage::kBlack);
  EXPECT_EQ(StageAt(half, 1'299), RefreshStage::kBlack);
  EXPECT_EQ(StageAt(half, 1'300), RefreshStage::kWhite);
  EXPECT_EQ(StageAt(half, 1'599), RefreshStage::kWhite);
  EXPECT_EQ(StageAt(half, 1'600), RefreshStage::kAfter);

  const SimDisplay::Refresh full{.mode = RefreshMode::kFull, .startUs = 1'000, .doneUs = 1'600};
  EXPECT_EQ(StageAt(full, 1'199), RefreshStage::kInverted);
  EXPECT_EQ(StageAt(full, 1'200), RefreshStage::kBlack);
  EXPECT_EQ(StageAt(full, 1'399), RefreshStage::kBlack);
  EXPECT_EQ(StageAt(full, 1'400), RefreshStage::kWhite);

  // Before the first refresh, the stage is that of a refresh that ended at time
  // 0.
  EXPECT_EQ(StageAt(SimDisplay::Refresh{}, 0), RefreshStage::kAfter);
}

}  // namespace
