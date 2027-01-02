#include "hw/drive_codes.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace {

using bn::hw::Drive;
using bn::hw::DriveByte;
using bn::hw::DriveRowBytes;
using bn::hw::DriveRows;
using bn::hw::DriveTable;
using bn::hw::PixelOrder;

// Returns the code of the pixel at `column`. The first of each four pixels is
// in the lowest two bits of its byte.
Drive CodeAt(const std::vector<std::uint8_t>& codes, std::size_t column) {
  return static_cast<Drive>((static_cast<unsigned>(codes[column / 4]) >> (2U * (column % 4U))) & 3U);
}

// Returns a row of a two-level image, in which a pixel is white if its entry in
// `white` is true.
std::vector<std::uint8_t> RowOf(const std::vector<bool>& white) {
  std::vector<std::uint8_t> row((white.size() + 7) / 8, 0);
  for (std::size_t column = 0; column < white.size(); ++column) {
    if (white[column]) {
      row[column / 8] = static_cast<std::uint8_t>(row[column / 8] | (0x80U >> (column % 8)));
    }
  }
  return row;
}

TEST(DriveCodes, AByteOfOneDriveIsThatCodeFourTimes) {
  EXPECT_EQ(DriveByte(Drive::kNone), 0x00);
  EXPECT_EQ(DriveByte(Drive::kBlack), 0x55);
  EXPECT_EQ(DriveByte(Drive::kWhite), 0xAA);
  EXPECT_EQ(DriveRowBytes(960), 240U);
}

TEST(DriveCodes, MapsEachPixelThroughTheTableByWhatItShowsAndShouldShowWithTheFirstPixelLowest) {
  const DriveTable table{Drive::kNone, Drive::kWhite, Drive::kBlack, Drive::kWhite};
  // Every pair of `from` and `to` values, at every position of a pixel in a
  // byte of the image and in a byte of the codes.
  std::vector<bool> from;
  std::vector<bool> to;
  for (std::size_t column = 0; column < 64; ++column) {
    from.push_back(((column / 2) % 2) == 1);
    to.push_back((column % 2) == 1);
  }
  std::vector<std::uint8_t> codes(DriveRowBytes(from.size()), 0xFF);
  ASSERT_TRUE(DriveRows(table, PixelOrder::kFirstLowest).Make(RowOf(from), RowOf(to), codes));
  for (std::size_t column = 0; column < from.size(); ++column) {
    const Drive expected = from[column] ? (to[column] ? table.whiteToWhite : table.whiteToBlack)
                                        : (to[column] ? table.blackToWhite : table.blackToBlack);
    EXPECT_EQ(CodeAt(codes, column), expected) << "column " << column;
  }
}

TEST(DriveCodes, TheFirstPixelOfARowIsInTheLowestBitsOfItsFirstByte) {
  // The first pixel is driven white. The others stay black and are not driven.
  std::vector<bool> to(8, false);
  to[0] = true;
  std::vector<std::uint8_t> codes(2, 0);
  ASSERT_TRUE(DriveRows(bn::hw::kDriveChanges, PixelOrder::kFirstLowest)
                  .Make(RowOf(std::vector<bool>(8, false)), RowOf(to), codes));
  EXPECT_EQ(codes[0], 0x02);
  EXPECT_EQ(codes[1], 0x00);
}

TEST(DriveCodes, TheFirstPixelCanBeInTheHighestBitsInstead) {
  // The first of each four pixels is driven white, and the others are not
  // driven. The first pixel's code is in bits 7 and 6 of the first byte, and
  // the fifth pixel's code is in bits 7 and 6 of the second byte.
  std::vector<bool> to(8, false);
  to[0] = true;
  to[4] = true;
  std::vector<std::uint8_t> codes(2, 0);
  const DriveRows rows(bn::hw::kDriveChanges, PixelOrder::kFirstHighest);
  ASSERT_TRUE(rows.Make(RowOf(std::vector<bool>(8, false)), RowOf(to), codes));
  EXPECT_EQ(codes[0], 0x80);
  EXPECT_EQ(codes[1], 0x80);
}

TEST(DriveCodes, WritesEveryPixelsDriveInItsPlaceWithTheFirstPixelHighest) {
  const DriveTable table{Drive::kNone, Drive::kWhite, Drive::kBlack, Drive::kWhite};
  std::vector<bool> from;
  std::vector<bool> to;
  for (std::size_t column = 0; column < 40; ++column) {
    from.push_back(((column / 3) % 2) == 1);
    to.push_back((column % 5) < 2);
  }
  std::vector<std::uint8_t> codes(DriveRowBytes(from.size()), 0);
  ASSERT_TRUE(DriveRows(table, PixelOrder::kFirstHighest).Make(RowOf(from), RowOf(to), codes));
  for (std::size_t column = 0; column < from.size(); ++column) {
    const Drive expected = from[column] ? (to[column] ? table.whiteToWhite : table.whiteToBlack)
                                        : (to[column] ? table.blackToWhite : table.blackToBlack);
    const auto code =
        static_cast<Drive>((static_cast<unsigned>(codes[column / 4]) >> (2U * (3U - (column % 4U)))) & 3U);
    EXPECT_EQ(code, expected) << "column " << column;
  }
}

TEST(DriveCodes, RejectsSpansOfOtherSizesAndWritesNothing) {
  const DriveRows rows(bn::hw::kDriveToPicture, PixelOrder::kFirstLowest);
  const std::vector<std::uint8_t> row(2, 0);
  const std::vector<std::uint8_t> shortRow(1, 0);
  std::vector<std::uint8_t> codes(5, 0x77);
  EXPECT_FALSE(rows.Make(shortRow, row, std::span(codes).first(4)));
  EXPECT_FALSE(rows.Make(row, shortRow, std::span(codes).first(4)));
  EXPECT_FALSE(rows.Make(row, row, std::span(codes).first(3)));
  EXPECT_FALSE(rows.Make(row, row, codes));
  EXPECT_EQ(codes, std::vector<std::uint8_t>(5, 0x77));
}

}  // namespace
