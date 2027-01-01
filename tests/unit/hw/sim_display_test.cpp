#include "desktop/sim_display.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/checksum.h"
#include "core/display.h"
#include "hw/level_controller.h"
#include "hw/level_frames.h"
#include "hw/level_panel.h"
#include "hw/plane_controller.h"
#include "hw/trace_ids.h"
#include "trace_fakes.h"

namespace {

using bn::core::RefreshMode;
using bn::hw::AfterRefresh;
using bn::hw::DisplayPlane;
using bn::hw::SimDisplay;

constexpr std::size_t kRowBytes = 100;
constexpr std::size_t kColumns = 800;
constexpr std::size_t kRows = 480;

// Returns the rows of a whole plane: white, except for `count` black rows from
// `firstBlack`.
std::vector<std::uint8_t> WithBlackRows(std::size_t firstBlack, std::size_t count) {
  std::vector<std::uint8_t> rows(kRowBytes * kRows, 0xFF);
  std::fill_n(rows.begin() + static_cast<std::ptrdiff_t>(firstBlack * kRowBytes), count * kRowBytes, 0x00);
  return rows;
}

bool RowIsBlack(std::span<const std::uint8_t> picture, std::size_t row) {
  const std::span<const std::uint8_t> bytes = picture.subspan(row * kRowBytes, kRowBytes);
  return std::ranges::all_of(bytes, [](std::uint8_t byte) { return byte == 0x00; });
}

bool RowIsBlackOfWidth(std::span<const std::uint8_t> picture, std::size_t rowBytes, std::size_t row) {
  const std::span<const std::uint8_t> bytes = picture.subspan(row * rowBytes, rowBytes);
  return std::ranges::all_of(bytes, [](std::uint8_t byte) { return byte == 0x00; });
}

bool RowIsWhite(std::span<const std::uint8_t> picture, std::size_t row) {
  const std::span<const std::uint8_t> bytes = picture.subspan(row * kRowBytes, kRowBytes);
  return std::ranges::all_of(bytes, [](std::uint8_t byte) { return byte == 0xFF; });
}

struct SimFixture {
  explicit SimFixture(const bn::hw::DeviceProfile& device = bn::hw::X4()) : display(clock, device, "") {}

  bn::test::FakeClock clock;
  SimDisplay display;

  void Finish() {
    clock.now += 10'000'000;
    EXPECT_FALSE(display.Busy());
  }
};

std::uint32_t Be32(std::span<const std::uint8_t> bytes) {
  return (static_cast<std::uint32_t>(bytes[0]) << 24U) | (static_cast<std::uint32_t>(bytes[1]) << 16U) |
         (static_cast<std::uint32_t>(bytes[2]) << 8U) | bytes[3];
}

// The result of decoding a PNG that the simulated display wrote, whose data is
// stored without compression. The decoder below checks every checksum.
struct DecodedPng {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint8_t bitDepth = 0;
  std::uint8_t colourType = 0;
  std::vector<std::uint8_t> rows;
  int storedBlocks = 0;
};

DecodedPng DecodePng(std::span<const std::uint8_t> png) {
  DecodedPng decoded;
  const std::array<std::uint8_t, 8> signature = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  EXPECT_GE(png.size(), signature.size());
  EXPECT_TRUE(std::equal(signature.begin(), signature.end(), png.begin()));

  std::vector<std::uint8_t> zlib;
  std::size_t at = signature.size();
  bool ended = false;
  while (at + 12 <= png.size() && !ended) {
    const std::uint32_t length = Be32(png.subspan(at, 4));
    const std::string type(png.begin() + static_cast<std::ptrdiff_t>(at + 4),
                           png.begin() + static_cast<std::ptrdiff_t>(at + 8));
    const std::span<const std::uint8_t> data = png.subspan(at + 8, length);
    EXPECT_EQ(bn::core::Crc32(png.subspan(at + 4, 4 + length)), Be32(png.subspan(at + 8 + length, 4))) << type;
    if (type == "IHDR") {
      EXPECT_EQ(length, 13u);
      decoded.width = Be32(data.subspan(0, 4));
      decoded.height = Be32(data.subspan(4, 4));
      decoded.bitDepth = data[8];
      decoded.colourType = data[9];
    } else if (type == "IDAT") {
      zlib.insert(zlib.end(), data.begin(), data.end());
    } else if (type == "IEND") {
      ended = true;
    }
    at += 12 + length;
  }
  EXPECT_TRUE(ended);
  EXPECT_EQ(at, png.size());

  // The zlib stream has two header bytes, stored blocks, and a checksum.
  EXPECT_GE(zlib.size(), 6u);
  std::vector<std::uint8_t> raw;
  std::size_t in = 2;
  bool last = false;
  while (!last && in + 5 <= zlib.size()) {
    last = (zlib[in] & 1U) != 0;
    EXPECT_EQ(zlib[in] & 6U, 0u) << "not a stored block";
    const std::size_t length = zlib[in + 1] | (static_cast<std::size_t>(zlib[in + 2]) << 8U);
    const std::size_t check = zlib[in + 3] | (static_cast<std::size_t>(zlib[in + 4]) << 8U);
    EXPECT_EQ(length ^ check, 0xFFFFu);
    raw.insert(raw.end(), zlib.begin() + static_cast<std::ptrdiff_t>(in + 5),
               zlib.begin() + static_cast<std::ptrdiff_t>(in + 5 + length));
    in += 5 + length;
    ++decoded.storedBlocks;
  }
  EXPECT_TRUE(last);
  std::uint32_t a = 1;
  std::uint32_t b = 0;
  for (const std::uint8_t byte : raw) {
    a = (a + byte) % 65521;
    b = (b + a) % 65521;
  }
  EXPECT_EQ(in + 4, zlib.size());
  EXPECT_EQ(Be32(std::span(zlib).subspan(in, 4)), (b << 16U) | a);

  // Each row begins with a filter byte, which must be 0 for no filter.
  const std::size_t rowBytes = ((decoded.width * decoded.bitDepth) + 7) / 8;
  EXPECT_EQ(raw.size(), decoded.height * (rowBytes + 1));
  for (std::size_t y = 0; y < decoded.height && (y + 1) * (rowBytes + 1) <= raw.size(); ++y) {
    EXPECT_EQ(raw[y * (rowBytes + 1)], 0u);
    decoded.rows.insert(decoded.rows.end(), raw.begin() + static_cast<std::ptrdiff_t>((y * (rowBytes + 1)) + 1),
                        raw.begin() + static_cast<std::ptrdiff_t>((y + 1) * (rowBytes + 1)));
  }
  return decoded;
}

TEST(SimDisplay, IsThePanelsSizeAndDoesNothingUntilStarted) {
  SimFixture fixture;
  EXPECT_EQ(fixture.display.Size().width, 800u);
  EXPECT_EQ(fixture.display.Size().height, 480u);
  EXPECT_EQ(fixture.display.Size().RowBytes(), kRowBytes);

  const std::vector<std::uint8_t> rows = WithBlackRows(0, 480);
  EXPECT_FALSE(fixture.display.WriteRows(DisplayPlane::kNew, 0, rows));
  EXPECT_FALSE(fixture.display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  EXPECT_FALSE(fixture.display.Busy());
  EXPECT_TRUE(fixture.display.Sleep());

  EXPECT_TRUE(fixture.display.Start());
  EXPECT_TRUE(fixture.display.Started());
  EXPECT_TRUE(RowIsWhite(fixture.display.Shown(), 0));
}

TEST(SimDisplay, AFullRefreshShowsTheNewPlaneAndKeepsThePanelBusyMeanwhile) {
  SimFixture fixture;
  ASSERT_TRUE(fixture.display.Start());
  const std::vector<std::uint8_t> picture = WithBlackRows(100, 50);
  // The caller can write the rows in any pieces and in any order.
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 80, std::span(picture).subspan(80 * kRowBytes)));
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, std::span(picture).first(80 * kRowBytes)));
  EXPECT_TRUE(RowIsWhite(fixture.display.Shown(), 120));  // The panel does not change before a refresh.

  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  EXPECT_TRUE(fixture.display.Busy());
  EXPECT_FALSE(fixture.display.WriteRows(DisplayPlane::kNew, 0, picture));
  EXPECT_FALSE(fixture.display.StartRefresh(RefreshMode::kFast, AfterRefresh::kStayPowered));
  EXPECT_FALSE(fixture.display.Sleep());

  fixture.clock.now += bn::hw::X4().times.fullRefreshUs - 1;
  EXPECT_TRUE(fixture.display.Busy());
  fixture.clock.now += 1;
  EXPECT_FALSE(fixture.display.Busy());

  EXPECT_TRUE(RowIsWhite(fixture.display.Shown(), 99));
  EXPECT_TRUE(RowIsBlack(fixture.display.Shown(), 100));
  EXPECT_TRUE(RowIsBlack(fixture.display.Shown(), 149));
  EXPECT_TRUE(RowIsWhite(fixture.display.Shown(), 150));
  EXPECT_EQ(fixture.display.RefreshCount(), 1);
  EXPECT_TRUE(fixture.display.Powered());
}

// Returns whether every pixel of a row of the panel has `level`.
bool RowHasLevel(std::span<const std::uint8_t> levels, std::size_t row, std::uint8_t level) {
  const std::span<const std::uint8_t> pixels = levels.subspan(row * 800, 800);
  return std::ranges::all_of(pixels, [level](std::uint8_t pixel) { return pixel == level; });
}

TEST(SimDisplay, TheGrayPassMovesThePixelsTheOldPlaneMarksTowardWhite) {
  SimFixture fixture;
  EXPECT_EQ(fixture.display.Levels(), 4U);
  ASSERT_TRUE(fixture.display.Start());
  // Rows 100 to 149 are black. For the gray pass, the old plane marks rows 100
  // to 139, and the new plane marks rows 100 to 119.
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, WithBlackRows(100, 50)));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kHalf, AfterRefresh::kStayPowered));
  fixture.Finish();
  std::vector<std::uint8_t> dark(kRowBytes * kRows, 0x00);
  std::vector<std::uint8_t> either(kRowBytes * kRows, 0x00);
  std::fill_n(dark.begin() + (100 * kRowBytes), 20 * kRowBytes, 0xFF);
  std::fill_n(either.begin() + (100 * kRowBytes), 40 * kRowBytes, 0xFF);
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, dark));
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kOld, 0, either));

  ASSERT_TRUE(fixture.display.StartGrayRefresh(AfterRefresh::kPowerOff));
  EXPECT_TRUE(fixture.display.LastRefresh().gray);
  fixture.clock.now += bn::hw::X4().times.grayRefreshUs - 1;
  EXPECT_TRUE(fixture.display.Busy());
  fixture.Finish();

  const std::span<const std::uint8_t> levels = fixture.display.ShownLevels();
  EXPECT_TRUE(RowHasLevel(levels, 99, 3));
  EXPECT_TRUE(RowHasLevel(levels, 100, 1));  // Dark gray.
  EXPECT_TRUE(RowHasLevel(levels, 119, 1));
  EXPECT_TRUE(RowHasLevel(levels, 120, 2));  // Light gray.
  EXPECT_TRUE(RowHasLevel(levels, 139, 2));
  EXPECT_TRUE(RowHasLevel(levels, 140, 0));  // Not marked, so still black.
  EXPECT_TRUE(RowHasLevel(levels, 150, 3));
  EXPECT_TRUE(RowHasLevel(fixture.display.ShownLevelsBefore(), 120, 0));
  // Shown() returns a gray as black.
  EXPECT_TRUE(RowIsBlack(fixture.display.Shown(), 120));
  EXPECT_FALSE(fixture.display.Powered());

  // A half refresh shows black and white again.
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, WithBlackRows(130, 1)));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kHalf, AfterRefresh::kPowerOff));
  fixture.Finish();
  EXPECT_TRUE(RowHasLevel(fixture.display.ShownLevels(), 100, 3));
  EXPECT_TRUE(RowHasLevel(fixture.display.ShownLevels(), 130, 0));
  EXPECT_TRUE(RowHasLevel(fixture.display.ShownLevels(), 140, 3));
}

TEST(SimDisplay, AFastRefreshLeavesAGrayWhereBothPlanesHoldWhite) {
  SimFixture fixture;
  ASSERT_TRUE(fixture.display.Start());
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, WithBlackRows(100, 20)));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kHalf, AfterRefresh::kStayPowered));
  fixture.Finish();
  std::vector<std::uint8_t> marks(kRowBytes * kRows, 0x00);
  std::fill_n(marks.begin() + (100 * kRowBytes), 20 * kRowBytes, 0xFF);
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, std::vector<std::uint8_t>(kRowBytes * kRows, 0x00)));
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kOld, 0, marks));
  ASSERT_TRUE(fixture.display.StartGrayRefresh(AfterRefresh::kPowerOff));
  fixture.Finish();
  ASSERT_TRUE(RowHasLevel(fixture.display.ShownLevels(), 110, 2));

  // In rows 100 to 109, both planes are white, so the fast refresh does not
  // drive them. It drives rows 110 to 119 white.
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, WithBlackRows(0, 0)));
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kOld, 0, WithBlackRows(110, 10)));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kFast, AfterRefresh::kPowerOff));
  fixture.Finish();
  EXPECT_TRUE(RowHasLevel(fixture.display.ShownLevels(), 105, 2));
  EXPECT_TRUE(RowHasLevel(fixture.display.ShownLevels(), 115, 3));
}

TEST(SimDisplay, RejectsTheGrayPassOnAPanelDrivenBlackAndWhite) {
  bn::hw::DeviceProfile device = bn::hw::X4();
  device.levels = 2;
  bn::test::FakeClock clock;
  SimDisplay display(clock, device, "");
  EXPECT_EQ(display.Levels(), 2U);
  ASSERT_TRUE(display.Start());
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, WithBlackRows(100, 50)));
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kHalf, AfterRefresh::kPowerOff));
  clock.now += 10'000'000;
  ASSERT_FALSE(display.Busy());

  EXPECT_FALSE(display.StartGrayRefresh(AfterRefresh::kPowerOff));
  EXPECT_FALSE(display.Busy());
  EXPECT_EQ(display.RefreshCount(), 1);
  EXPECT_EQ(display.ShownLevels()[std::size_t{100} * 800], 0);
  EXPECT_EQ(display.ShownLevels()[0], 1);
}

TEST(SimDisplay, IsTheSizeOfItsDeviceAndTakesAsLongAsItsPanelDoes) {
  const bn::hw::DeviceProfile device{
      .name = "other",
      .panel = {.width = 400, .height = 300},
      .times = {.fullRefreshUs = 2'000, .halfRefreshUs = 1'000, .fastRefreshUs = 300, .powerOffUs = 70},
      .buttons = {}};
  bn::test::FakeClock clock;
  SimDisplay display(clock, device, "");
  EXPECT_EQ(&display.Device(), &device);
  EXPECT_EQ(display.Size().width, 400u);
  EXPECT_EQ(display.Size().height, 300u);
  ASSERT_TRUE(display.Start());
  EXPECT_EQ(display.Shown().size(), 15'000u);  // 300 rows of 50 bytes.

  // WriteRows() accepts as many rows as the panel has, and no more.
  const std::vector<std::uint8_t> rows(15'000, 0x00);
  EXPECT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, rows));
  EXPECT_FALSE(display.WriteRows(DisplayPlane::kNew, 1, rows));

  ASSERT_TRUE(display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  clock.now = 1'999;
  EXPECT_TRUE(display.Busy());
  clock.now = 2'000;
  EXPECT_FALSE(display.Busy());
  EXPECT_TRUE(RowIsBlackOfWidth(display.Shown(), 50, 299));

  ASSERT_TRUE(display.StartRefresh(RefreshMode::kFast, AfterRefresh::kPowerOff));
  EXPECT_EQ(display.LastRefresh().doneUs, 2'300u);
  clock.now = 2'369;
  EXPECT_TRUE(display.Busy());
  clock.now = 2'370;
  EXPECT_FALSE(display.Busy());
}

TEST(SimDisplay, RemembersTheLastRefreshAndWhatWasShownBeforeIt) {
  bn::test::FakeClock clock;
  SimDisplay display(clock, bn::hw::X4(), "", 4);  // Four times as fast as a real panel.
  ASSERT_TRUE(display.Start());
  EXPECT_EQ(display.LastRefresh().doneUs, 0u);
  EXPECT_TRUE(RowIsWhite(display.ShownBefore(), 0));

  clock.now = 1'000;
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, WithBlackRows(10, 1)));
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kHalf, AfterRefresh::kStayPowered));
  EXPECT_EQ(display.LastRefresh().mode, RefreshMode::kHalf);
  EXPECT_EQ(display.LastRefresh().startUs, 1'000u);
  EXPECT_EQ(display.LastRefresh().doneUs, 1'000 + (bn::hw::X4().times.halfRefreshUs / 4));
  EXPECT_TRUE(RowIsWhite(display.ShownBefore(), 10));
  EXPECT_TRUE(RowIsBlack(display.Shown(), 10));

  // Switching the voltages off after a refresh keeps the panel busy for longer.
  // The image is complete when the refresh ends.
  clock.now = 2'000'000;
  ASSERT_FALSE(display.Busy());
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, WithBlackRows(20, 1)));
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kFast, AfterRefresh::kPowerOff));
  EXPECT_EQ(display.LastRefresh().mode, RefreshMode::kFast);
  EXPECT_EQ(display.LastRefresh().doneUs, 2'000'000 + (bn::hw::X4().times.fastRefreshUs / 4));
  EXPECT_TRUE(RowIsBlack(display.ShownBefore(), 10));
  EXPECT_TRUE(RowIsWhite(display.ShownBefore(), 20));
  clock.now = display.LastRefresh().doneUs;
  EXPECT_TRUE(display.Busy());
}

TEST(SimDisplay, AFastRefreshSkipsOnlyPixelsThatBothPlanesHoldAsWhite) {
  SimFixture fixture;
  ASSERT_TRUE(fixture.display.Start());
  const std::vector<std::uint8_t> first = WithBlackRows(100, 50);
  const std::vector<std::uint8_t> second = WithBlackRows(300, 50);

  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, first));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  fixture.Finish();

  // The test did not write the first image into the old-image plane, so that
  // plane is still white. A fast refresh to the second image therefore does not
  // drive rows 100 to 149, and they stay black.
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, second));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kFast, AfterRefresh::kStayPowered));
  fixture.clock.now += bn::hw::X4().times.fastRefreshUs;
  EXPECT_FALSE(fixture.display.Busy());
  EXPECT_TRUE(RowIsBlack(fixture.display.Shown(), 320));
  EXPECT_TRUE(RowIsBlack(fixture.display.Shown(), 120)) << "left over from the first picture";

  // If the old-image plane contains the shown image, the same change is
  // correct.
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, first));
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kOld, 0, first));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kHalf, AfterRefresh::kStayPowered));
  fixture.clock.now += bn::hw::X4().times.halfRefreshUs;
  ASSERT_FALSE(fixture.display.Busy());
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, second));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kFast, AfterRefresh::kPowerOff));
  fixture.Finish();
  EXPECT_TRUE(RowIsWhite(fixture.display.Shown(), 120));
  EXPECT_TRUE(RowIsBlack(fixture.display.Shown(), 320));
  EXPECT_FALSE(fixture.display.Powered());
  EXPECT_EQ(fixture.display.RefreshCount(), 4);
}

TEST(SimDisplay, AFastRefreshDrivesBlackRegardlessOfTheOldPlane) {
  // Rows 100 to 149 are black in both planes, but white on the panel. An
  // incorrect old-image plane does not matter where the new image is black.
  SimFixture fixture;
  ASSERT_TRUE(fixture.display.Start());
  const std::vector<std::uint8_t> picture = WithBlackRows(100, 50);
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, picture));
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kOld, 0, picture));
  ASSERT_TRUE(RowIsWhite(fixture.display.Shown(), 120));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kFast, AfterRefresh::kStayPowered));
  fixture.Finish();
  EXPECT_TRUE(RowIsBlack(fixture.display.Shown(), 120));
  EXPECT_TRUE(RowIsWhite(fixture.display.Shown(), 99));
}

// Shows `picture` with a fast refresh, and writes only the new-image plane.
void StepTo(SimFixture& fixture, const std::vector<std::uint8_t>& picture) {
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, picture));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kFast, AfterRefresh::kStayPowered));
  fixture.Finish();
}

// Writes `picture` into both planes, and shows it with a full refresh.
void StartFrom(SimFixture& fixture, const std::vector<std::uint8_t>& picture) {
  ASSERT_TRUE(fixture.display.Start());
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, picture));
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kOld, 0, picture));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  fixture.Finish();
}

bool Same(std::span<const std::uint8_t> a, const std::vector<std::uint8_t>& b) { return std::ranges::equal(a, b); }

// Returns the X4's panel, but with planes that it keeps by copying, as the X3
// does. The images in these tests have the X4's size.
const bn::hw::DeviceProfile& CopyingX4() {
  static const bn::hw::DeviceProfile kDevice = [] {
    bn::hw::DeviceProfile device = bn::hw::X4();
    device.name = "copying";
    device.planes = bn::hw::PlaneKeeping::kCopying;
    return device;
  }();
  return kDevice;
}

TEST(SimDisplay, AFastRefreshSwapsThePlanes) {
  SimFixture fixture;
  EXPECT_EQ(fixture.display.PlanesKept(), bn::hw::PlaneKeeping::kSwapping);
  const std::vector<std::uint8_t> first = WithBlackRows(100, 50);
  const std::vector<std::uint8_t> second = WithBlackRows(200, 50);
  const std::vector<std::uint8_t> third = WithBlackRows(300, 50);
  StartFrom(fixture, first);
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kNew), first)) << "a full refresh moves nothing";

  // The refresh makes the new image the old one without any write, and the
  // new-image plane then contains the previous image.
  StepTo(fixture, second);
  EXPECT_TRUE(Same(fixture.display.Shown(), second));
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kOld), second));
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kNew), first));
  // ReadRows() returns the same contents.
  std::vector<std::uint8_t> rows(kRowBytes * kRows);
  ASSERT_TRUE(fixture.display.ReadRows(DisplayPlane::kOld, 0, rows));
  EXPECT_EQ(rows, second);

  // So a series of fast refreshes needs writes only to the new-image plane.
  StepTo(fixture, third);
  EXPECT_TRUE(Same(fixture.display.Shown(), third));
  StepTo(fixture, first);
  EXPECT_TRUE(Same(fixture.display.Shown(), first));
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kOld), first));
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kNew), third));
}

TEST(SimDisplay, SwitchingOffReturnsThePlanesToTheirFirstPlaces) {
  SimFixture fixture;
  const std::vector<std::uint8_t> first = WithBlackRows(100, 50);
  const std::vector<std::uint8_t> second = WithBlackRows(200, 50);
  const std::vector<std::uint8_t> third = WithBlackRows(300, 50);

  // After one fast refresh, switching the voltages off swaps the planes back,
  // so the old-image plane contains the image before the shown one.
  StartFrom(fixture, first);
  StepTo(fixture, second);
  ASSERT_TRUE(fixture.display.PowerOff());
  fixture.Finish();
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kNew), second));
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kOld), first));
  // The next fast refresh then compares with the wrong image. Rows 200 to 249
  // are black on the panel but white in both planes, so they stay black.
  StepTo(fixture, third);
  EXPECT_TRUE(RowIsBlack(fixture.display.Shown(), 320));
  EXPECT_TRUE(RowIsBlack(fixture.display.Shown(), 220)) << "left over";

  // Writing the shown image into the old-image plane after the switch-off
  // corrects this.
  StartFrom(fixture, first);
  StepTo(fixture, second);
  ASSERT_TRUE(fixture.display.PowerOff());
  fixture.Finish();
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kOld, 0, second));
  StepTo(fixture, third);
  EXPECT_TRUE(Same(fixture.display.Shown(), third));

  // After two fast refreshes, the planes are already in their first places, so
  // switching the voltages off does not change them.
  StartFrom(fixture, first);
  StepTo(fixture, second);
  StepTo(fixture, third);
  ASSERT_TRUE(fixture.display.PowerOff());
  fixture.Finish();
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kOld), third));
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kNew), second));
  StepTo(fixture, first);
  EXPECT_TRUE(Same(fixture.display.Shown(), first));

  // A switch-off that is part of the refresh has the same effect as a later
  // one.
  StartFrom(fixture, first);
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, second));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kFast, AfterRefresh::kPowerOff));
  fixture.Finish();
  EXPECT_TRUE(Same(fixture.display.Shown(), second));
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kNew), second));
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kOld), first));

  // Start() puts the planes in their first places again.
  StartFrom(fixture, first);
  StepTo(fixture, second);
  ASSERT_TRUE(fixture.display.Start());
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, third));
  StepTo(fixture, third);
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kOld), third));
}

TEST(SimDisplay, OnAPanelThatCopiesEveryRefreshLeavesWhatIsShownInBothPlanes) {
  SimFixture fixture(CopyingX4());
  EXPECT_EQ(fixture.display.PlanesKept(), bn::hw::PlaneKeeping::kCopying);
  const std::vector<std::uint8_t> first = WithBlackRows(100, 50);
  const std::vector<std::uint8_t> second = WithBlackRows(200, 50);
  const std::vector<std::uint8_t> third = WithBlackRows(300, 50);

  // A full refresh also copies. The test writes only the new-image plane.
  ASSERT_TRUE(fixture.display.Start());
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, first));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  fixture.Finish();
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kOld), first));
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kNew), first));

  // After a fast refresh, both planes contain the shown image, although the
  // test wrote only the new-image plane.
  StepTo(fixture, second);
  EXPECT_TRUE(Same(fixture.display.Shown(), second));
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kOld), second));
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kNew), second));
  std::vector<std::uint8_t> rows(kRowBytes * kRows);
  ASSERT_TRUE(fixture.display.ReadRows(DisplayPlane::kOld, 0, rows));
  EXPECT_EQ(rows, second);
  StepTo(fixture, third);
  EXPECT_TRUE(Same(fixture.display.Shown(), third));
  EXPECT_TRUE(RowIsWhite(fixture.display.Shown(), 220)) << "nothing left over";
}

TEST(SimDisplay, OnAPanelThatCopiesSwitchingOffChangesNeitherPlane) {
  SimFixture fixture(CopyingX4());
  const std::vector<std::uint8_t> first = WithBlackRows(100, 50);
  const std::vector<std::uint8_t> second = WithBlackRows(200, 50);
  const std::vector<std::uint8_t> third = WithBlackRows(300, 50);

  // After one fast refresh and a switch-off, both planes contain the shown
  // image. On a panel that swaps, the old-image plane would contain the
  // previous one.
  StartFrom(fixture, first);
  StepTo(fixture, second);
  ASSERT_TRUE(fixture.display.PowerOff());
  fixture.Finish();
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kNew), second));
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kOld), second));
  // So the next fast refresh needs only its new image.
  StepTo(fixture, third);
  EXPECT_TRUE(Same(fixture.display.Shown(), third));
  EXPECT_TRUE(RowIsWhite(fixture.display.Shown(), 220)) << "nothing left over";

  // A switch-off that is part of the refresh has the same effect.
  StartFrom(fixture, first);
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, second));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kFast, AfterRefresh::kPowerOff));
  fixture.Finish();
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kNew), second));
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kOld), second));
}

TEST(SimDisplay, SimulatesTheX3sPanelSizePlaneCopyingAndRefreshTimes) {
  bn::test::FakeClock clock;
  SimDisplay display(clock, bn::hw::X3(), "");
  EXPECT_EQ(display.Size().width, 792u);
  EXPECT_EQ(display.Size().height, 528u);
  EXPECT_EQ(display.ReadingTurn(), bn::core::PanelTurn::kClockwise);
  EXPECT_EQ(display.Levels(), 4u);
  EXPECT_EQ(display.PlanesKept(), bn::hw::PlaneKeeping::kCopying);
  ASSERT_TRUE(display.Start());
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  clock.now = bn::hw::X3().times.fullRefreshUs - 1;
  EXPECT_TRUE(display.Busy());
  clock.now = bn::hw::X3().times.fullRefreshUs;
  EXPECT_FALSE(display.Busy());
}

TEST(SimDisplay, EegoreadPowersUpOnceForBothPasses) {
  for (const auto* device : {&bn::hw::A4(), &bn::hw::A4Lite()}) {
    SCOPED_TRACE(device->name);
    bn::test::FakeClock clock;
    SimDisplay display(clock, *device, "");
    EXPECT_EQ(display.Size().width, 768u);
    EXPECT_EQ(display.Size().height, 552u);
    EXPECT_EQ(display.Size().cornerRadius, 64u);
    EXPECT_EQ(display.ReadingTurn(), bn::core::PanelTurn::kClockwise);
    EXPECT_EQ(display.Levels(), 4u);
    EXPECT_EQ(display.PlanesKept(), bn::hw::PlaneKeeping::kCopying);
    ASSERT_TRUE(display.Start());

    const auto& times = device->times;
    ASSERT_GT(times.powerOnUs, 0u);
    std::vector<std::uint8_t> row(display.Size().RowBytes(), 0);
    ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, row));
    ASSERT_TRUE(display.StartRefresh(RefreshMode::kFast, AfterRefresh::kStayPowered));
    clock.now = times.powerOnUs + times.fastRefreshUs - 1;
    EXPECT_TRUE(display.Busy());
    ++clock.now;
    EXPECT_FALSE(display.Busy());
    EXPECT_EQ(display.Plane(DisplayPlane::kOld).front(), 0);

    std::ranges::fill(row, 0xFF);
    ASSERT_TRUE(display.WriteRows(DisplayPlane::kOld, 0, row));
    ASSERT_TRUE(display.StartGrayRefresh(AfterRefresh::kPowerOff));
    clock.now += times.grayRefreshUs + times.powerOffUs - 1;
    EXPECT_TRUE(display.Busy());
    ++clock.now;
    EXPECT_FALSE(display.Busy());
    EXPECT_FALSE(display.Powered());
    EXPECT_EQ(display.ShownLevels().front(), 2);
  }
}

TEST(SimDisplay, AcceptsNothingWhileItIsBusy) {
  SimFixture fixture;
  const std::vector<std::uint8_t> first = WithBlackRows(100, 50);
  const std::vector<std::uint8_t> second = WithBlackRows(300, 50);
  StartFrom(fixture, first);
  std::vector<std::uint8_t> rows(kRowBytes * 80);

  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, second));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kFast, AfterRefresh::kStayPowered));
  EXPECT_FALSE(fixture.display.WriteRows(DisplayPlane::kOld, 0, second));
  EXPECT_FALSE(fixture.display.WriteRows(DisplayPlane::kNew, 0, first));
  EXPECT_FALSE(fixture.display.ReadRows(DisplayPlane::kNew, 0, rows));
  fixture.Finish();
  EXPECT_TRUE(Same(fixture.display.Shown(), second));
  EXPECT_TRUE(Same(fixture.display.Plane(DisplayPlane::kNew), first)) << "no rejected write changed the plane";

  // The display also rejects calls while it switches the voltages off.
  ASSERT_TRUE(fixture.display.PowerOff());
  EXPECT_FALSE(fixture.display.WriteRows(DisplayPlane::kOld, 0, second));
  EXPECT_FALSE(fixture.display.ReadRows(DisplayPlane::kOld, 0, rows));
  fixture.Finish();
  EXPECT_TRUE(fixture.display.WriteRows(DisplayPlane::kOld, 0, second));
}

TEST(SimDisplay, ReadsBackWhatAPlaneHolds) {
  SimFixture fixture;
  std::vector<std::uint8_t> rows(kRowBytes * 80);
  EXPECT_FALSE(fixture.display.ReadRows(DisplayPlane::kNew, 0, rows)) << "before it is started";
  ASSERT_TRUE(fixture.display.Start());

  const std::vector<std::uint8_t> picture = WithBlackRows(100, 50);
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, picture));
  ASSERT_TRUE(fixture.display.ReadRows(DisplayPlane::kNew, 80, rows));
  EXPECT_TRUE(std::equal(rows.begin(), rows.end(), picture.begin() + static_cast<std::ptrdiff_t>(80 * kRowBytes)));
  ASSERT_TRUE(fixture.display.ReadRows(DisplayPlane::kOld, 80, rows));
  EXPECT_EQ(rows, std::vector<std::uint8_t>(rows.size(), 0xFF)) << "the other plane is still blank";

  // ReadRows() fails for rows that do not fit, and while the panel is busy.
  EXPECT_FALSE(fixture.display.ReadRows(DisplayPlane::kNew, 401, rows));
  EXPECT_FALSE(fixture.display.ReadRows(DisplayPlane::kNew, 0, std::span(rows).first(150)));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kFast, AfterRefresh::kStayPowered));
  EXPECT_FALSE(fixture.display.ReadRows(DisplayPlane::kNew, 80, rows));
  fixture.Finish();
  EXPECT_TRUE(fixture.display.ReadRows(DisplayPlane::kNew, 80, rows));
}

TEST(SimDisplay, RejectsRowsThatDoNotFit) {
  SimFixture fixture;
  ASSERT_TRUE(fixture.display.Start());
  const std::vector<std::uint8_t> rows(kRowBytes * 3, 0x00);
  EXPECT_FALSE(fixture.display.WriteRows(DisplayPlane::kNew, 0, {}));
  EXPECT_FALSE(fixture.display.WriteRows(DisplayPlane::kNew, 0, std::span(rows).first(kRowBytes + 1)));
  EXPECT_FALSE(fixture.display.WriteRows(DisplayPlane::kNew, 478, rows));
  EXPECT_FALSE(fixture.display.WriteRows(DisplayPlane::kOld, 480, std::span(rows).first(kRowBytes)));
  EXPECT_TRUE(fixture.display.WriteRows(DisplayPlane::kOld, 477, rows));
  // No rejected write changed a plane.
  EXPECT_TRUE(RowIsWhite(fixture.display.Plane(DisplayPlane::kNew), 0));
  EXPECT_TRUE(RowIsWhite(fixture.display.Plane(DisplayPlane::kNew), 479));
  EXPECT_TRUE(RowIsBlack(fixture.display.Plane(DisplayPlane::kOld), 479));
}

TEST(SimDisplay, WritesAWindowAndLeavesTheRestOfThePlaneAsItWas) {
  SimFixture fixture;
  const std::vector<std::uint8_t> column(kRows, 0x5A);
  const bn::hw::DisplayWindow wholeColumn = {.firstRow = 0, .rows = kRows, .firstByte = 3, .bytes = 1};
  EXPECT_FALSE(fixture.display.WriteWindow(DisplayPlane::kNew, wholeColumn, column)) << "before it is started";
  ASSERT_TRUE(fixture.display.Start());

  // One window is eight pixels wide and as high as the panel, as for the rows
  // of a page on a panel that is turned a quarter-turn. The other is three
  // bytes wide and two rows high.
  ASSERT_TRUE(fixture.display.WriteWindow(DisplayPlane::kNew, wholeColumn, column));
  const std::vector<std::uint8_t> block = {1, 2, 3, 4, 5, 6};
  ASSERT_TRUE(fixture.display.WriteWindow(DisplayPlane::kOld, {.firstRow = 478, .rows = 2, .firstByte = 97, .bytes = 3},
                                          block));
  const std::span<const std::uint8_t> written = fixture.display.Plane(DisplayPlane::kNew);
  const std::span<const std::uint8_t> other = fixture.display.Plane(DisplayPlane::kOld);
  for (std::size_t row = 0; row < kRows; ++row) {
    for (std::size_t byte = 0; byte < kRowBytes; ++byte) {
      const std::uint8_t newWanted = byte == 3 ? 0x5A : 0xFF;
      ASSERT_EQ(written[(row * kRowBytes) + byte], newWanted) << row << " " << byte;
      const bool inBlock = row >= 478 && byte >= 97;
      const std::uint8_t oldWanted =
          inBlock ? static_cast<std::uint8_t>(1 + ((row - 478) * 3) + (byte - 97)) : std::uint8_t{0xFF};
      ASSERT_EQ(other[(row * kRowBytes) + byte], oldWanted) << row << " " << byte;
    }
  }

  // WriteWindow() fails while the panel is busy.
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  EXPECT_FALSE(fixture.display.WriteWindow(DisplayPlane::kNew, wholeColumn, column));
  fixture.Finish();
  EXPECT_TRUE(fixture.display.WriteWindow(DisplayPlane::kNew, wholeColumn, column));
}

TEST(SimDisplay, RejectsAWindowThatDoesNotFit) {
  SimFixture fixture;
  ASSERT_TRUE(fixture.display.Start());
  const std::vector<std::uint8_t> data(4, 0x00);
  const auto refused = [&fixture, &data](bn::hw::DisplayWindow window, std::size_t bytes) {
    return !fixture.display.WriteWindow(DisplayPlane::kNew, window, std::span(data).first(bytes));
  };
  EXPECT_TRUE(refused({.firstRow = 0, .rows = 0, .firstByte = 0, .bytes = 1}, 0)) << "no rows";
  EXPECT_TRUE(refused({.firstRow = 0, .rows = 1, .firstByte = 0, .bytes = 0}, 0)) << "no bytes";
  EXPECT_TRUE(refused({.firstRow = 479, .rows = 2, .firstByte = 0, .bytes = 1}, 2)) << "past the last row";
  EXPECT_TRUE(refused({.firstRow = 0, .rows = 1, .firstByte = 99, .bytes = 2}, 2)) << "past the end of a row";
  EXPECT_TRUE(refused({.firstRow = 0, .rows = 2, .firstByte = 0, .bytes = 2}, 3)) << "too few bytes";
  EXPECT_TRUE(refused({.firstRow = 0, .rows = 1, .firstByte = 0, .bytes = 2}, 4)) << "too many bytes";
  EXPECT_FALSE(refused({.firstRow = 479, .rows = 1, .firstByte = 98, .bytes = 2}, 2)) << "the last corner";
  // No rejected write changed the plane.
  const std::span<const std::uint8_t> plane = fixture.display.Plane(DisplayPlane::kNew);
  EXPECT_EQ(std::count(plane.begin(), plane.end(), 0x00), 2);
}

TEST(SimDisplay, SleepKeepsThePictureAndStartingAgainClearsThePlanes) {
  SimFixture fixture;
  ASSERT_TRUE(fixture.display.Start());
  const std::vector<std::uint8_t> picture = WithBlackRows(0, 480);
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, picture));
  ASSERT_TRUE(fixture.display.WriteRows(DisplayPlane::kOld, 0, picture));
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  fixture.Finish();

  EXPECT_TRUE(fixture.display.Sleep());
  EXPECT_FALSE(fixture.display.Started());
  EXPECT_FALSE(fixture.display.Powered());
  EXPECT_FALSE(fixture.display.WriteRows(DisplayPlane::kNew, 0, picture));
  EXPECT_TRUE(RowIsBlack(fixture.display.Shown(), 200));

  EXPECT_TRUE(fixture.display.Start());
  EXPECT_TRUE(RowIsWhite(fixture.display.Plane(DisplayPlane::kNew), 200));
  EXPECT_TRUE(RowIsWhite(fixture.display.Plane(DisplayPlane::kOld), 200));
  EXPECT_TRUE(RowIsBlack(fixture.display.Shown(), 200)) << "the panel keeps its picture until refreshed";
}

TEST(SimDisplay, StartingAgainAbandonsARefreshInProgress) {
  // This happens when the program restarts while the panel refreshes.
  SimFixture fixture;
  ASSERT_TRUE(fixture.display.Start());
  ASSERT_TRUE(fixture.display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  ASSERT_TRUE(fixture.display.Busy());

  EXPECT_TRUE(fixture.display.Start());
  EXPECT_FALSE(fixture.display.Busy());
  EXPECT_FALSE(fixture.display.Powered());
  EXPECT_TRUE(fixture.display.WriteRows(DisplayPlane::kNew, 0, WithBlackRows(0, 1)));
}

TEST(SimDisplay, RecordsEachRefreshInTheTraceFromStartToFinish) {
  bn::test::TraceFixture<16> trace;
  SimDisplay display(trace.clock, bn::hw::X4(), "");
  ASSERT_TRUE(display.Start());
  trace.clock.now = 1'000;
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kFast, AfterRefresh::kStayPowered));
  trace.clock.now += bn::hw::X4().times.fastRefreshUs + 250;  // A main loop also notices the end a little late.
  EXPECT_FALSE(display.Busy());
  EXPECT_FALSE(display.Busy());

  std::array<bn::core::TraceRecord, 16> records{};
  ASSERT_EQ(trace.tracer.Drain(records), 1u);
  EXPECT_EQ(records[0].id, bn::hw::kSpanRefreshFast);
  EXPECT_EQ(records[0].startUs, 1'000u);
  EXPECT_EQ(records[0].durationUs, bn::hw::X4().times.fastRefreshUs + 250);
  EXPECT_EQ(records[0].arg, 0u);

  // A switch-off that is part of a refresh adds its time to the refresh.
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kHalf, AfterRefresh::kPowerOff));
  trace.clock.now += bn::hw::X4().times.halfRefreshUs + bn::hw::X4().times.powerOffUs - 1;
  EXPECT_TRUE(display.Busy());
  trace.clock.now += 1;
  EXPECT_FALSE(display.Busy());
  ASSERT_EQ(trace.tracer.Drain(records), 1u);
  EXPECT_EQ(records[0].id, bn::hw::kSpanRefreshHalf);
  EXPECT_EQ(records[0].arg, 1u);
}

TEST(SimDisplay, SwitchingOffTakesAMomentAndKeepsWhatThePlanesHold) {
  bn::test::TraceFixture<16> trace;
  SimDisplay display(trace.clock, bn::hw::X4(), "");
  EXPECT_FALSE(display.PowerOff()) << "not started";
  ASSERT_TRUE(display.Start());

  // The voltages are still off, so PowerOff() finishes immediately.
  EXPECT_TRUE(display.PowerOff());
  EXPECT_FALSE(display.Busy());

  const std::vector<std::uint8_t> picture = WithBlackRows(100, 50);
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, picture));
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kOld, 0, picture));
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  EXPECT_FALSE(display.PowerOff()) << "busy";
  trace.clock.now += bn::hw::X4().times.fullRefreshUs;
  ASSERT_FALSE(display.Busy());
  ASSERT_TRUE(display.Powered());

  trace.clock.now = 20'000'000;
  EXPECT_TRUE(display.PowerOff());
  EXPECT_FALSE(display.Powered());
  EXPECT_TRUE(display.Busy());
  trace.clock.now += bn::hw::X4().times.powerOffUs;
  EXPECT_FALSE(display.Busy());
  EXPECT_TRUE(display.Started());
  EXPECT_TRUE(RowIsBlack(display.Plane(DisplayPlane::kNew), 120));
  EXPECT_TRUE(RowIsBlack(display.Plane(DisplayPlane::kOld), 120));

  std::array<bn::core::TraceRecord, 16> records{};
  const std::size_t count = trace.tracer.Drain(records);
  ASSERT_GE(count, 1u);
  EXPECT_EQ(records[count - 1].id, bn::hw::kSpanPanelPowerOff);
  EXPECT_EQ(records[count - 1].startUs, 20'000'000u);
  EXPECT_EQ(records[count - 1].durationUs, bn::hw::X4().times.powerOffUs);

  // The next refresh switches the voltages on again.
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kFast, AfterRefresh::kStayPowered));
  EXPECT_TRUE(display.Powered());
}

TEST(SimDisplay, CanWorkFasterThanARealPanel) {
  bn::test::FakeClock clock;
  SimDisplay display(clock, bn::hw::X4(), "", 20);
  ASSERT_TRUE(display.Start());
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  clock.now += (bn::hw::X4().times.fullRefreshUs / 20) - 1;
  EXPECT_TRUE(display.Busy());
  clock.now += 1;
  EXPECT_FALSE(display.Busy());

  // A speed-up of 0 has no effect.
  SimDisplay ordinary(clock, bn::hw::X4(), "", 0);
  ASSERT_TRUE(ordinary.Start());
  ASSERT_TRUE(ordinary.StartRefresh(RefreshMode::kFast, AfterRefresh::kStayPowered));
  clock.now += bn::hw::X4().times.fastRefreshUs - 1;
  EXPECT_TRUE(ordinary.Busy());
}

TEST(SimDisplay, SavesThePanelsPictureAtEveryRefresh) {
  const std::string prefix = testing::TempDir() + "bn_sim_display_test";
  for (const char* suffix : {"-001.png", "-002.png"}) {
    std::remove((prefix + suffix).c_str());
  }
  bn::test::FakeClock clock;
  SimDisplay display(clock, bn::hw::X4(), prefix);
  ASSERT_TRUE(display.Start());
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, WithBlackRows(10, 5)));
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  clock.now += 10'000'000;
  ASSERT_FALSE(display.Busy());
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, WithBlackRows(400, 5)));
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));

  for (const auto& [suffix, blackRow] :
       {std::pair{"-001.png", std::size_t{12}}, std::pair{"-002.png", std::size_t{402}}}) {
    std::ifstream file(prefix + suffix, std::ios::binary);
    ASSERT_TRUE(file.good()) << suffix;
    const std::vector<std::uint8_t> png((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const DecodedPng decoded = DecodePng(png);
    EXPECT_EQ(decoded.width, 800u);
    EXPECT_EQ(decoded.height, 480u);
    EXPECT_EQ(decoded.bitDepth, 1);
    EXPECT_EQ(decoded.colourType, 0);  // Grayscale, in which a set bit is white, as in a plane.
    ASSERT_EQ(decoded.rows.size(), kRowBytes * kRows);
    EXPECT_TRUE(RowIsBlack(decoded.rows, blackRow)) << suffix;
    EXPECT_TRUE(RowIsWhite(decoded.rows, 200)) << suffix;
    std::remove((prefix + suffix).c_str());
  }
}

TEST(SimDisplay, SavesItsPictureAtTwoBitsAPixelOnceItShowsGrays) {
  const std::string prefix = testing::TempDir() + "bn_sim_display_gray_test";
  for (const char* suffix : {"-001.png", "-002.png"}) {
    std::remove((prefix + suffix).c_str());
  }
  bn::test::FakeClock clock;
  SimDisplay display(clock, bn::hw::X4(), prefix);
  ASSERT_TRUE(display.Start());
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, WithBlackRows(10, 5)));
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kHalf, AfterRefresh::kStayPowered));
  clock.now += 10'000'000;
  ASSERT_FALSE(display.Busy());
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, std::vector<std::uint8_t>(kRowBytes * kRows, 0x00)));
  std::vector<std::uint8_t> marks(kRowBytes * kRows, 0x00);
  std::fill_n(marks.begin() + (10 * kRowBytes), kRowBytes, 0xFF);
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kOld, 0, marks));
  ASSERT_TRUE(display.StartGrayRefresh(AfterRefresh::kPowerOff));

  for (const auto& [suffix, depth] : {std::pair{"-001.png", 1}, std::pair{"-002.png", 2}}) {
    std::ifstream file(prefix + suffix, std::ios::binary);
    ASSERT_TRUE(file.good()) << suffix;
    const std::vector<std::uint8_t> png((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const DecodedPng decoded = DecodePng(png);
    EXPECT_EQ(decoded.bitDepth, depth) << suffix;
    std::remove((prefix + suffix).c_str());
    if (depth == 2) {
      // Row 10 is light gray (binary 10), row 11 is still black, and row 9 is
      // white.
      ASSERT_EQ(decoded.rows.size(), 200U * kRows);
      EXPECT_EQ(decoded.rows[(10 * 200) + 7], 0xAA);
      EXPECT_EQ(decoded.rows[(11 * 200) + 7], 0x00);
      EXPECT_EQ(decoded.rows[(9 * 200) + 7], 0xFF);
    }
  }
}

// Shows black rows, and then light gray over them and over the white rows
// below, as when a picture replaces a page of text.
void ShowGrayOverBlackRows(bn::test::FakeClock& clock, SimDisplay& display) {
  ASSERT_TRUE(display.Start());
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, WithBlackRows(10, 5)));
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kFull, AfterRefresh::kStayPowered));
  clock.now += 10'000'000;
  ASSERT_FALSE(display.Busy());
  // The fast refresh shows the grays as black.
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, WithBlackRows(10, 10)));
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kFast, AfterRefresh::kStayPowered));
  clock.now += 10'000'000;
  ASSERT_FALSE(display.Busy());
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, std::vector<std::uint8_t>(kRowBytes * kRows, 0x00)));
  std::vector<std::uint8_t> marks(kRowBytes * kRows, 0x00);
  std::fill_n(marks.begin() + (10 * kRowBytes), 10 * kRowBytes, std::uint8_t{0xFF});
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kOld, 0, marks));
  ASSERT_TRUE(display.StartGrayRefresh(AfterRefresh::kPowerOff));
}

TEST(SimDisplay, KeepsGhostsOnlyOnceAskedAndNeverInItsLevels) {
  bn::test::FakeClock clock;
  SimDisplay plain(clock, bn::hw::X4(), "");
  ShowGrayOverBlackRows(clock, plain);
  EXPECT_TRUE(plain.Ghosts().empty());
  EXPECT_TRUE(plain.GhostsBefore().empty());

  SimDisplay ghostly(clock, bn::hw::X4(), "");
  ghostly.KeepGhosts();
  ShowGrayOverBlackRows(clock, ghostly);
  ASSERT_EQ(ghostly.Ghosts().size(), kColumns * kRows);
  ASSERT_EQ(ghostly.GhostsBefore().size(), kColumns * kRows);
  // The gray over the black rows is darker than the gray over the white ones.
  EXPECT_EQ(ghostly.Ghosts()[12 * kColumns], bn::hw::X4().ghosts.grayAfterBlack);
  EXPECT_EQ(ghostly.Ghosts()[17 * kColumns], 0);
  EXPECT_EQ(ghostly.GhostsBefore()[12 * kColumns], 0);
  EXPECT_TRUE(std::ranges::equal(ghostly.ShownLevels(), plain.ShownLevels()));
  EXPECT_TRUE(std::ranges::equal(ghostly.Shown(), plain.Shown()));
}

TEST(SimDisplay, AFastRefreshLeavesAGhostThatAHalfRefreshClears) {
  bn::test::FakeClock clock;
  SimDisplay display(clock, bn::hw::X4(), "");
  display.KeepGhosts();
  ASSERT_TRUE(display.Start());
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, WithBlackRows(10, 5)));
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kFull, AfterRefresh::kPowerOff));
  clock.now += 10'000'000;
  ASSERT_FALSE(display.Busy());
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kOld, 0, WithBlackRows(10, 5)));
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, WithBlackRows(100, 5)));
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kFast, AfterRefresh::kPowerOff));
  clock.now += 10'000'000;
  ASSERT_FALSE(display.Busy());
  EXPECT_EQ(display.Ghosts()[12 * kColumns], bn::hw::X4().ghosts.first);
  EXPECT_EQ(display.Ghosts()[50 * kColumns], 0);
  ASSERT_TRUE(display.WriteRows(DisplayPlane::kNew, 0, WithBlackRows(100, 5)));
  ASSERT_TRUE(display.StartRefresh(RefreshMode::kHalf, AfterRefresh::kPowerOff));
  EXPECT_EQ(display.Ghosts()[12 * kColumns], 0);
  EXPECT_EQ(display.GhostsBefore()[12 * kColumns], bn::hw::X4().ghosts.first);
}

TEST(SimDisplay, SavesItsPictureAtEightBitsAPixelWithItsGhosts) {
  const std::string prefix = testing::TempDir() + "bn_sim_display_ghost_test";
  bn::test::FakeClock clock;
  SimDisplay display(clock, bn::hw::X4(), prefix);
  display.SaveGhosts();
  ShowGrayOverBlackRows(clock, display);
  for (const char* suffix : {"-001.png", "-002.png", "-003.png"}) {
    std::ifstream file(prefix + suffix, std::ios::binary);
    ASSERT_TRUE(file.good()) << suffix;
    const std::vector<std::uint8_t> png((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const DecodedPng decoded = DecodePng(png);
    EXPECT_EQ(decoded.bitDepth, 8) << suffix;
    ASSERT_EQ(decoded.rows.size(), kColumns * kRows) << suffix;
    std::remove((prefix + suffix).c_str());
    if (std::string_view(suffix) == "-003.png") {
      // Light gray is 170, and 12% darker where the panel was black.
      EXPECT_EQ(decoded.rows[17 * kColumns], 170);
      EXPECT_EQ(decoded.rows[12 * kColumns], 150);
      EXPECT_EQ(decoded.rows[50 * kColumns], 255);
    }
  }
}

// Sets the level of pixel `x` in row `y` of an image of levels. A byte holds
// four pixels, the first in its highest two bits (hw/level_frames.h).
void SetLevel(std::span<std::uint8_t> image, std::size_t x, std::size_t y, unsigned level) {
  std::uint8_t& byte = image[(y * bn::hw::LevelRowBytes(960)) + (x / 4)];
  const unsigned shift = 6U - (2U * (x % 4));
  byte = static_cast<std::uint8_t>((byte & ~(3U << shift)) | (level << shift));
}

TEST(SimDisplay, OnTheT5ARefreshShowsTheNextImageIncludingItsGrays) {
  bn::test::FakeClock clock;
  SimDisplay display(clock, bn::hw::T5(), "");
  bn::hw::LevelController& levels = display.AsLevelController();
  EXPECT_TRUE(levels.NextImage().empty());  // There is no image before Start().
  ASSERT_TRUE(levels.Start());
  const std::span<std::uint8_t> next = levels.NextImage();
  ASSERT_EQ(next.size(), bn::hw::LevelRowBytes(960) * 540);
  EXPECT_TRUE(std::ranges::all_of(next, [](std::uint8_t byte) { return byte == 0xFF; }));
  // The first four pixels of row 10 have the four levels, beginning with black.
  for (unsigned level = 0; level < 4; ++level) {
    SetLevel(next, level, 10, level);
  }
  ASSERT_TRUE(levels.StartRefresh(RefreshMode::kHalf));
  EXPECT_TRUE(levels.Busy());
  EXPECT_TRUE(levels.NextImage().empty());  // The controller accepts no image during a refresh.
  EXPECT_FALSE(levels.StartRefresh(RefreshMode::kFast));
  clock.now += bn::hw::T5().times.halfRefreshUs - 1;
  EXPECT_TRUE(levels.Busy());
  clock.now += 1;
  EXPECT_FALSE(levels.Busy());
  EXPECT_TRUE(levels.LastSent());

  for (unsigned level = 0; level < 4; ++level) {
    EXPECT_EQ(display.ShownLevels()[(10 * 960) + level], level);
  }
  EXPECT_EQ(display.ShownLevels()[(10 * 960) + 4], 3);
  // Shown() returns grays as black, so the first three of the row's pixels are
  // black.
  EXPECT_EQ(display.Shown()[std::size_t{10} * (960 / 8)], 0x1F);
  EXPECT_EQ(display.RefreshCount(), 1);
  EXPECT_EQ(display.LastRefresh().mode, RefreshMode::kHalf);
  EXPECT_FALSE(display.LastRefresh().gray);
}

TEST(SimDisplay, OnTheT5AFastRefreshSkipsPixelsWhoseLevelTheShownImageAlreadyHas) {
  bn::test::FakeClock clock;
  SimDisplay display(clock, bn::hw::T5(), "");
  bn::hw::LevelController& levels = display.AsLevelController();
  ASSERT_TRUE(levels.Start());
  SetLevel(levels.NextImage(), 5, 10, 0);
  ASSERT_TRUE(levels.StartRefresh(RefreshMode::kHalf));
  clock.now += 10'000'000;
  ASSERT_FALSE(levels.Busy());
  ASSERT_EQ(display.ShownLevels()[(10 * 960) + 5], 0);

  // After Start(), both images are white, but the panel still shows the black
  // pixel. A fast refresh to white does not drive that pixel, so it stays
  // black.
  ASSERT_TRUE(levels.Start());
  SetLevel(levels.NextImage(), 6, 10, 1);
  ASSERT_TRUE(levels.StartRefresh(RefreshMode::kFast));
  clock.now += 10'000'000;
  EXPECT_EQ(display.ShownLevels()[(10 * 960) + 5], 0);
  EXPECT_EQ(display.ShownLevels()[(10 * 960) + 6], 1);
  // A half refresh drives every pixel and corrects it.
  ASSERT_TRUE(levels.StartRefresh(RefreshMode::kHalf));
  clock.now += 10'000'000;
  EXPECT_EQ(display.ShownLevels()[(10 * 960) + 5], 3);
  EXPECT_EQ(display.ShownLevels()[(10 * 960) + 6], 1);
  // A fast refresh then drives only the changed pixel, from gray to white.
  SetLevel(levels.NextImage(), 6, 10, 3);
  ASSERT_TRUE(levels.StartRefresh(RefreshMode::kFast));
  clock.now += 10'000'000;
  EXPECT_EQ(display.ShownLevels()[(10 * 960) + 6], 3);
  EXPECT_EQ(display.Shown()[std::size_t{10} * (960 / 8)], 0xFF);
}

TEST(SimDisplay, APanelOfOneKindRejectsTheOtherKindsCalls) {
  bn::test::FakeClock clock;
  SimDisplay t5(clock, bn::hw::T5(), "");
  ASSERT_TRUE(t5.Start());
  bn::hw::PlaneController& planes = t5;
  std::vector<std::uint8_t> row(960 / 8, 0);
  EXPECT_FALSE(planes.WriteRows(DisplayPlane::kNew, 0, row));
  EXPECT_FALSE(planes.ReadRows(DisplayPlane::kNew, 0, row));
  EXPECT_FALSE(planes.StartRefresh(RefreshMode::kFull, AfterRefresh::kPowerOff));
  EXPECT_FALSE(planes.StartGrayRefresh(AfterRefresh::kPowerOff));
  EXPECT_FALSE(planes.PowerOff());
  EXPECT_EQ(t5.RefreshCount(), 0);

  SimDisplay x4(clock, bn::hw::X4(), "");
  ASSERT_TRUE(x4.Start());
  bn::hw::LevelController& levels = x4.AsLevelController();
  EXPECT_TRUE(levels.NextImage().empty());
  EXPECT_FALSE(levels.StartRefresh(RefreshMode::kFull));
  EXPECT_EQ(x4.RefreshCount(), 0);
}

// An image for the T5's whole panel in four levels. Each level has a band of
// 240 columns, with black on the left, and each strip has 30 rows.
class BandsPicture final : public bn::core::PanelPicture {
 public:
  std::uint32_t Levels() const noexcept override { return 4; }
  std::size_t StripCount() const noexcept override { return 540 / 30; }
  bn::core::PanelRect StripRect(std::size_t index) const noexcept override {
    return {.firstRow = static_cast<std::uint16_t>(index * 30), .rows = 30, .firstColumn = 0, .columns = 960};
  }
  std::span<const std::uint8_t> Strip(std::size_t /*index*/) noexcept override {
    constexpr std::size_t kBytes = 960 / 4;
    strip_.resize(kBytes * 30);
    for (std::size_t at = 0; at < strip_.size(); ++at) {
      // The four pixels of a byte have the level of their band. The byte 0x55
      // is level 1 four times.
      strip_[at] = static_cast<std::uint8_t>(((at % kBytes) / (kBytes / 4)) * 0x55);
    }
    return strip_;
  }

 private:
  std::vector<std::uint8_t> strip_;
};

TEST(SimDisplay, UnderALevelPanelShowsAPicturesGraysInOneRefresh) {
  bn::test::FakeClock clock;
  SimDisplay display(clock, bn::hw::T5(), "");
  bn::hw::LevelPanel panel(display.AsLevelController(), clock);
  ASSERT_TRUE(panel.Start());
  BandsPicture picture;
  ASSERT_TRUE(panel.Show(picture, RefreshMode::kFull, 0));
  for (int turn = 0; turn < 1000 && panel.Busy(); ++turn) {
    clock.now += 10'000;
    panel.Tick(clock.now + 5'000);
  }
  ASSERT_FALSE(panel.Busy());
  EXPECT_FALSE(panel.Failed());
  EXPECT_EQ(display.RefreshCount(), 1);
  for (unsigned band = 0; band < 4; ++band) {
    EXPECT_EQ(display.ShownLevels()[(270 * 960) + (band * 240) + 100], band) << band;
  }
}

TEST(EncodeFourLevelPng, PacksFourPixelsToAByteWithBlackAsZero) {
  const std::vector<std::uint8_t> levels = {0, 1, 2, 3, 3, 2, 1, 0, 3, 3, 3, 3, 3, 3, 0, 0, 0, 0, 0, 0};
  const DecodedPng decoded = DecodePng(bn::hw::EncodeFourLevelPng({.width = 10, .height = 2}, levels));
  EXPECT_EQ(decoded.width, 10u);
  EXPECT_EQ(decoded.height, 2u);
  EXPECT_EQ(decoded.bitDepth, 2);
  EXPECT_EQ(decoded.colourType, 0);  // Grayscale.
  // The first row is 00 01 10 11, 11 10 01 00, and 11 11 with the rest of the
  // byte empty. The second row is 11 11 11 11, 00 00 00 00, and 00 00.
  EXPECT_EQ(decoded.rows, (std::vector<std::uint8_t>{0x1B, 0xE4, 0xF0, 0xFF, 0x00, 0x00}));
}

TEST(EncodePng, HandlesPicturesTooBigForOneBlock) {
  // An image of 800 by 700 has more than the 65,535 bytes that fit in one
  // stored block.
  const bn::core::DisplaySize size{.width = 800, .height = 700};
  std::vector<std::uint8_t> rows(size.RowBytes() * size.height);
  for (std::size_t i = 0; i < rows.size(); ++i) {
    rows[i] = static_cast<std::uint8_t>(i * 31);
  }
  const DecodedPng decoded = DecodePng(bn::hw::EncodePng(size, rows));
  EXPECT_EQ(decoded.width, 800u);
  EXPECT_EQ(decoded.height, 700u);
  EXPECT_EQ(decoded.storedBlocks, 2);
  EXPECT_EQ(decoded.rows, rows);

  // With a width of 13, a row ends inside a byte.
  const bn::core::DisplaySize narrow{.width = 13, .height = 3};
  const std::vector<std::uint8_t> narrowRows = {0xAA, 0xA8, 0x55, 0x50, 0xFF, 0xF8};
  const DecodedPng small = DecodePng(bn::hw::EncodePng(narrow, narrowRows));
  EXPECT_EQ(small.width, 13u);
  EXPECT_EQ(small.rows, narrowRows);
}

}  // namespace
