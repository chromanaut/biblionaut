#include "hw/drive_codes.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

using bn::hw::Drive;
using bn::hw::DriveByte;
using bn::hw::DriveRowBytes;
using bn::hw::DriveRows;
using bn::hw::DriveTable;
using bn::hw::PixelOrder;

// The code of pixel `column` in a row of codes, where the first pixel of each
// four is in the lowest two bits.
Drive CodeAt(const std::vector<std::uint8_t>& codes, std::size_t column) {
  return static_cast<Drive>((static_cast<unsigned>(codes[column / 4]) >> (2U * (column % 4U))) & 3U);
}

// A row of a two-level picture, with each pixel white where the matching entry
// of `white` is true.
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
  EXPECT_EQ(DriveRowBytes(961), 241U);
}

TEST(DriveCodes, MapsEachPixelThroughTheTableByWhatItShowsAndShouldShowWithTheFirstPixelLowest) {
  const DriveTable table{Drive::kNone, Drive::kWhite, Drive::kBlack, Drive::kWhite};
  // Every pair of `from` and `to` values, in every position a pixel can occupy
  // in a byte of the picture and in a byte of the codes.
  std::vector<bool> from;
  std::vector<bool> to;
  for (std::size_t column = 0; column < 64; ++column) {
    from.push_back(((column / 2) % 2) == 1);
    to.push_back((column % 2) == 1);
  }
  std::vector<std::uint8_t> codes(DriveRowBytes(from.size()), 0xFF);
  ASSERT_TRUE(DriveRows(table, PixelOrder::kFirstLowest).Make(RowOf(from), RowOf(to), from.size(), codes));
  for (std::size_t column = 0; column < from.size(); ++column) {
    const Drive expected = from[column] ? (to[column] ? table.whiteToWhite : table.whiteToBlack)
                                        : (to[column] ? table.blackToWhite : table.blackToBlack);
    EXPECT_EQ(CodeAt(codes, column), expected) << "column " << column;
  }
}

TEST(DriveCodes, TheFirstPixelOfARowIsInTheLowestBitsOfItsFirstByte) {
  // One white pixel, the first, which is to be driven white; the rest stay
  // black and are not driven.
  std::vector<bool> to(8, false);
  to[0] = true;
  std::vector<std::uint8_t> codes(2, 0);
  ASSERT_TRUE(DriveRows(bn::hw::kDriveChanges, PixelOrder::kFirstLowest)
                  .Make(RowOf(std::vector<bool>(8, false)), RowOf(to), 8, codes));
  EXPECT_EQ(codes[0], 0x02);
  EXPECT_EQ(codes[1], 0x00);
}

TEST(DriveCodes, TheFirstPixelCanBeInTheHighestBitsInstead) {
  // The first pixel of each four is driven white and the rest are not driven.
  // The first pixel's code is in bits 7 and 6 of the first byte, and the fifth
  // pixel's is in bits 7 and 6 of the second.
  std::vector<bool> to(8, false);
  to[0] = true;
  to[4] = true;
  std::vector<std::uint8_t> codes(2, 0);
  const DriveRows rows(bn::hw::kDriveChanges, PixelOrder::kFirstHighest);
  ASSERT_TRUE(rows.Make(RowOf(std::vector<bool>(8, false)), RowOf(to), 8, codes));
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
  ASSERT_TRUE(DriveRows(table, PixelOrder::kFirstHighest).Make(RowOf(from), RowOf(to), from.size(), codes));
  for (std::size_t column = 0; column < from.size(); ++column) {
    const Drive expected = from[column] ? (to[column] ? table.whiteToWhite : table.whiteToBlack)
                                        : (to[column] ? table.blackToWhite : table.blackToBlack);
    const auto code =
        static_cast<Drive>((static_cast<unsigned>(codes[column / 4]) >> (2U * (3U - (column % 4U)))) & 3U);
    EXPECT_EQ(code, expected) << "column " << column;
  }
}

TEST(DriveCodes, DrivesNoPixelPastTheRowsEndWithTheFirstPixelHighest) {
  std::vector<std::uint8_t> codes(DriveRowBytes(6), 0xFF);
  const std::array<std::uint8_t, 1> black{0x00};
  ASSERT_TRUE(DriveRows(bn::hw::kDriveAllWhite, PixelOrder::kFirstHighest).Make(black, black, 6, codes));
  EXPECT_EQ(codes[0], 0xAA);
  EXPECT_EQ(codes[1], 0xA0);
}

TEST(DriveCodes, DrivesNoPixelPastTheRowsEndWithTheFirstPixelLowest) {
  // Six pixels: the last byte of codes holds two pixels and two places past the
  // row's end.
  std::vector<std::uint8_t> codes(DriveRowBytes(6), 0xFF);
  const std::array<std::uint8_t, 1> black{0x00};
  ASSERT_TRUE(DriveRows(bn::hw::kDriveAllWhite, PixelOrder::kFirstLowest).Make(black, black, 6, codes));
  EXPECT_EQ(codes[0], 0xAA);
  EXPECT_EQ(codes[1], 0x0A);
}

TEST(DriveCodes, WritesEachPixelsDriveInEitherOrderAtEveryRowWidth) {
  // Widths that fill whole bytes of the pictures and widths that do not, so
  // that the test checks both the part that DriveRows makes eight pixels at a
  // time and the rest against a pixel-by-pixel reading. It also checks that the
  // places past the row's end get no drive.
  const DriveTable table{Drive::kNone, Drive::kWhite, Drive::kBlack, Drive::kWhite};
  for (const PixelOrder order : {PixelOrder::kFirstLowest, PixelOrder::kFirstHighest}) {
    const DriveRows rows(table, order);
    for (std::size_t columns = 1; columns <= 41; ++columns) {
      std::vector<bool> from;
      std::vector<bool> to;
      for (std::size_t column = 0; column < columns; ++column) {
        from.push_back(((column * 7) % 3) == 1);
        to.push_back(((column * 5) % 4) < 2);
      }
      std::vector<std::uint8_t> codes(DriveRowBytes(columns), 0xFF);
      ASSERT_TRUE(rows.Make(RowOf(from), RowOf(to), columns, codes));
      for (std::size_t place = 0; place < 4 * codes.size(); ++place) {
        const unsigned shift = order == PixelOrder::kFirstLowest ? 2U * (place % 4U) : 2U * (3U - (place % 4U));
        const auto code = static_cast<Drive>((static_cast<unsigned>(codes[place / 4]) >> shift) & 3U);
        Drive expected = Drive::kNone;
        if (place < columns) {
          expected = from[place] ? (to[place] ? table.whiteToWhite : table.whiteToBlack)
                                 : (to[place] ? table.blackToWhite : table.blackToBlack);
        }
        EXPECT_EQ(code, expected) << "width " << columns << ", place " << place;
      }
    }
  }
}

TEST(DriveCodes, RejectsSpansTooShortForTheRowAndWritesNothing) {
  const DriveRows rows(bn::hw::kDriveToPicture, PixelOrder::kFirstLowest);
  std::vector<std::uint8_t> row(2, 0);
  std::vector<std::uint8_t> codes(4, 0x77);
  EXPECT_FALSE(rows.Make(std::span<const std::uint8_t>(row).first(1), row, 16, codes));
  EXPECT_FALSE(rows.Make(row, std::span<const std::uint8_t>(row).first(1), 16, codes));
  EXPECT_FALSE(rows.Make(row, row, 16, std::span<std::uint8_t>(codes).first(3)));
  EXPECT_EQ(codes, std::vector<std::uint8_t>(4, 0x77));
}

}  // namespace
