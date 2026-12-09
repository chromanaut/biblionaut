#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

// The codes that a panel without a controller receives for each pixel in
// each frame of a refresh (hw/frame_clock.h): two bits, which move the pixel
// a step toward black or a step toward white, or leave it as it is. A
// refresh is a number of frames of these codes, and how long a pixel's row
// is driven sets how far the pixel moves in a frame.
//
// A byte holds four pixels. The codes are those that epdiy uses for the
// ED047TC1 on an eight-line bus (THIRD_PARTY.md): 01 toward black, 10
// toward white, 00 nothing. epdiy and M5GFX place the pixels in a byte in
// opposite orders for the same panel on the same pins: epdiy puts the first
// pixel in the lowest two bits, and M5GFX in the highest two. So both orders
// are available (PixelOrder) until a test on the panel shows which one is
// right. The code is our own.

namespace bn::hw {

enum class Drive : std::uint8_t {
  kNone = 0,   // Left as it is.
  kBlack = 1,  // A step toward black.
  kWhite = 2,  // A step toward white.
};

// The drive for each pixel, by what it shows and what it should show, for
// pictures of two levels (a set bit is white, as in core/display.h).
struct DriveTable {
  Drive blackToBlack = Drive::kNone;
  Drive blackToWhite = Drive::kNone;
  Drive whiteToBlack = Drive::kNone;
  Drive whiteToWhite = Drive::kNone;
};

// Every pixel toward black, or toward white, regardless of what it shows.
inline constexpr DriveTable kDriveAllBlack{Drive::kBlack, Drive::kBlack, Drive::kBlack, Drive::kBlack};
inline constexpr DriveTable kDriveAllWhite{Drive::kWhite, Drive::kWhite, Drive::kWhite, Drive::kWhite};
// Every pixel toward what it should show.
inline constexpr DriveTable kDriveToPicture{Drive::kBlack, Drive::kWhite, Drive::kBlack, Drive::kWhite};
// Only the pixels that change, toward what they should show.
inline constexpr DriveTable kDriveChanges{Drive::kNone, Drive::kWhite, Drive::kBlack, Drive::kNone};

// Where the first of a byte's four pixels goes.
enum class PixelOrder : std::uint8_t {
  kFirstLowest = 0,   // Bits 1 and 0, the next in 3 and 2.
  kFirstHighest = 1,  // Bits 7 and 6, the next in 5 and 4.
};

// Bytes of codes for a row of `columns` pixels.
constexpr std::size_t DriveRowBytes(std::size_t columns) noexcept { return (columns + 3) / 4; }

// The byte for each four pixels of a row when all of them are driven by
// `drive`.
constexpr std::uint8_t DriveByte(Drive drive) noexcept {
  const auto code = unsigned{std::to_underlying(drive)};
  return static_cast<std::uint8_t>(code | (code << 2U) | (code << 4U) | (code << 6U));
}

// Makes rows of codes for one drive table. It holds a lookup table of 256
// bytes, computed once, so that four pixels of what a row shows and the same
// four of what it should show produce a byte of codes in a single lookup. The
// pixel order is the panel's and has no default, because two drivers of the
// same panel read it in different ways.
class DriveRows {
 public:
  DriveRows(const DriveTable& table, PixelOrder order) noexcept;

  // Writes the codes for a row of `columns` pixels, from what the row shows
  // (`from`) and what it should show (`to`). Each is a row of a picture of
  // two levels: one bit per pixel, with the first pixel in the top bit of the
  // first byte. `out` receives DriveRowBytes(columns) bytes, and the pixels
  // past `columns` in the last byte are not driven. Returns false, and writes
  // nothing, if a span is too short.
  [[nodiscard]] bool Make(std::span<const std::uint8_t> from, std::span<const std::uint8_t> to, std::size_t columns,
                          std::span<std::uint8_t> out) const noexcept;

 private:
  PixelOrder order_;
  // Indexed by four pixels of `from` in the top half of the index and the
  // same four of `to` in the bottom half, each with its first pixel in the
  // top bit.
  std::array<std::uint8_t, 256> codes_{};
};

}  // namespace bn::hw
