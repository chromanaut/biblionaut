#include "hw/soft_planes.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

using bn::hw::DisplayPlane;
using bn::hw::DisplayWindow;
using bn::hw::SoftPlanes;

constexpr bn::core::DisplaySize kSize{.width = 20, .height = 6};  // Three bytes a row.
constexpr std::size_t kRowBytes = 3;
constexpr std::size_t kBytes = kRowBytes * 6;

struct Planes {
  std::vector<std::uint8_t> newPlane = std::vector<std::uint8_t>(kBytes, 0x11);
  std::vector<std::uint8_t> oldPlane = std::vector<std::uint8_t>(kBytes, 0x22);
  SoftPlanes planes{kSize, newPlane, oldPlane};
};

TEST(SoftPlanes, FillsBothPlanesWhite) {
  Planes p;
  ASSERT_TRUE(p.planes.Valid());
  p.planes.FillWhite();
  EXPECT_EQ(p.newPlane, std::vector<std::uint8_t>(kBytes, 0xFF));
  EXPECT_EQ(p.oldPlane, std::vector<std::uint8_t>(kBytes, 0xFF));
}

TEST(SoftPlanes, WritesWholeRowsIntoThePlaneNamedAndReadsThemBack) {
  Planes p;
  p.planes.FillWhite();
  const std::vector<std::uint8_t> rows = {1, 2, 3, 4, 5, 6};
  ASSERT_TRUE(p.planes.WriteRows(DisplayPlane::kOld, 4, rows));
  EXPECT_EQ(std::vector<std::uint8_t>(p.oldPlane.begin() + 12, p.oldPlane.end()), rows);
  EXPECT_EQ(p.newPlane, std::vector<std::uint8_t>(kBytes, 0xFF));
  std::vector<std::uint8_t> back(6, 0);
  ASSERT_TRUE(p.planes.ReadRows(DisplayPlane::kOld, 4, back));
  EXPECT_EQ(back, rows);
}

TEST(SoftPlanes, WritesAWindowAndLeavesTheRestAsItWas) {
  Planes p;
  p.planes.FillWhite();
  // Two rows from row 1, one byte from byte 1.
  const std::vector<std::uint8_t> data = {0xA0, 0xB0};
  ASSERT_TRUE(p.planes.WriteWindow(DisplayPlane::kNew, {.firstRow = 1, .rows = 2, .firstByte = 1, .bytes = 1}, data));
  std::vector<std::uint8_t> expected(kBytes, 0xFF);
  expected[(1 * kRowBytes) + 1] = 0xA0;
  expected[(2 * kRowBytes) + 1] = 0xB0;
  EXPECT_EQ(p.newPlane, expected);
  EXPECT_EQ(p.oldPlane, std::vector<std::uint8_t>(kBytes, 0xFF));
}

TEST(SoftPlanes, RefusesWhatDoesNotFitAndWritesNothing) {
  Planes p;
  p.planes.FillWhite();
  const std::vector<std::uint8_t> partRow(2, 0);
  const std::vector<std::uint8_t> twoRows(6, 0);
  EXPECT_FALSE(p.planes.WriteRows(DisplayPlane::kNew, 0, partRow));
  EXPECT_FALSE(p.planes.WriteRows(DisplayPlane::kNew, 5, twoRows));
  EXPECT_FALSE(p.planes.WriteRows(DisplayPlane::kNew, 0, {}));
  const std::vector<std::uint8_t> window(4, 0);
  EXPECT_FALSE(
      p.planes.WriteWindow(DisplayPlane::kNew, {.firstRow = 5, .rows = 2, .firstByte = 0, .bytes = 2}, window));
  EXPECT_FALSE(
      p.planes.WriteWindow(DisplayPlane::kNew, {.firstRow = 0, .rows = 2, .firstByte = 2, .bytes = 2}, window));
  EXPECT_FALSE(
      p.planes.WriteWindow(DisplayPlane::kNew, {.firstRow = 0, .rows = 2, .firstByte = 0, .bytes = 1}, window));
  EXPECT_EQ(p.newPlane, std::vector<std::uint8_t>(kBytes, 0xFF));
  std::vector<std::uint8_t> back(6, 0x77);
  EXPECT_FALSE(p.planes.ReadRows(DisplayPlane::kNew, 5, back));
  EXPECT_EQ(back, std::vector<std::uint8_t>(6, 0x77));
}

TEST(SoftPlanes, ARefreshLeavesTheNewImageInBoth) {
  Planes p;
  p.planes.FillWhite();
  const std::vector<std::uint8_t> rows(kBytes, 0x5A);
  ASSERT_TRUE(p.planes.WriteRows(DisplayPlane::kNew, 0, rows));
  p.planes.CopyNewToOld();
  EXPECT_EQ(p.oldPlane, rows);
  EXPECT_EQ(p.newPlane, rows);
}

TEST(SoftPlanes, PlanesTooShortAreNotValidAndTakeNothing) {
  std::vector<std::uint8_t> shortPlane(kBytes - 1, 0);
  std::vector<std::uint8_t> plane(kBytes, 0);
  SoftPlanes planes(kSize, shortPlane, plane);
  EXPECT_FALSE(planes.Valid());
  EXPECT_FALSE(planes.WriteRows(DisplayPlane::kOld, 0, std::vector<std::uint8_t>(kRowBytes, 1)));
  EXPECT_TRUE(planes.Plane(DisplayPlane::kNew).empty());
}

}  // namespace
