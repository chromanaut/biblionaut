#include "hw/plane_frames.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

using bn::hw::Drive;
using bn::hw::DriveByte;
using bn::hw::DriveRowBytes;
using bn::hw::DriveRows;
using bn::hw::PixelOrder;
using bn::hw::PlaneFrameRows;

constexpr bn::core::DisplaySize kSize{.width = 16, .height = 3};  // Two bytes a row; four bytes of codes.
constexpr std::size_t kRowBytes = 2;

TEST(PlaneFrames, MakesEachRowFromThatRowOfBothPlanes) {
  const std::vector<std::uint8_t> from = {0x00, 0xFF, 0x0F, 0xF0, 0xAA, 0x55};
  const std::vector<std::uint8_t> to = {0xFF, 0x00, 0x33, 0xCC, 0x55, 0xAA};
  PlaneFrameRows rows(bn::hw::kDriveChanges, PixelOrder::kFirstHighest, kSize, from, to);
  const DriveRows expected(bn::hw::kDriveChanges, PixelOrder::kFirstHighest);
  for (std::uint16_t row = 0; row < kSize.height; ++row) {
    std::vector<std::uint8_t> codes(DriveRowBytes(kSize.width), 0x77);
    rows.Row(row, codes);
    std::vector<std::uint8_t> want(DriveRowBytes(kSize.width), 0);
    const std::size_t at = row * kRowBytes;
    ASSERT_TRUE(expected.Make(std::span<const std::uint8_t>(from).subspan(at, kRowBytes),
                              std::span<const std::uint8_t>(to).subspan(at, kRowBytes), kSize.width, want));
    EXPECT_EQ(codes, want) << "row " << row;
  }
}

TEST(PlaneFrames, LeavesTheBytesPastARowsCodesAsTheyWere) {
  const std::vector<std::uint8_t> plane(kRowBytes * kSize.height, 0xFF);
  PlaneFrameRows rows(bn::hw::kDriveToPicture, PixelOrder::kFirstHighest, kSize, plane, plane);
  std::vector<std::uint8_t> codes(DriveRowBytes(kSize.width) + 2, 0x00);
  rows.Row(1, codes);
  EXPECT_EQ(codes[DriveRowBytes(kSize.width)], 0x00);
  EXPECT_EQ(codes[DriveRowBytes(kSize.width) + 1], 0x00);
  EXPECT_EQ(codes[0], DriveByte(Drive::kWhite));
}

TEST(PlaneFrames, ATableThatDrivesEveryPixelAlikeDrivesEveryPixelSoWhateverThePlanesHold) {
  const std::vector<std::uint8_t> plane(kRowBytes * kSize.height, 0x5A);
  PlaneFrameRows rows(bn::hw::kDriveAllBlack, PixelOrder::kFirstHighest, kSize, plane, plane);
  std::vector<std::uint8_t> codes(DriveRowBytes(kSize.width), 0);
  rows.Row(2, codes);
  EXPECT_EQ(codes, std::vector<std::uint8_t>(codes.size(), DriveByte(Drive::kBlack)));
}

TEST(PlaneFrames, ARowPastThePanelOrThePlanesDrivesNothing) {
  const std::vector<std::uint8_t> shortPlane(kRowBytes * 2, 0x00);
  PlaneFrameRows rows(bn::hw::kDriveAllWhite, PixelOrder::kFirstHighest, kSize, shortPlane, shortPlane);
  std::vector<std::uint8_t> codes(DriveRowBytes(kSize.width), 0x77);
  rows.Row(2, codes);
  EXPECT_EQ(codes, std::vector<std::uint8_t>(codes.size(), DriveByte(Drive::kNone)));
  codes.assign(codes.size(), 0x77);
  rows.Row(3, codes);
  EXPECT_EQ(codes, std::vector<std::uint8_t>(codes.size(), DriveByte(Drive::kNone)));
}

}  // namespace
