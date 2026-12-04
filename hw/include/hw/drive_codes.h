#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

// What a panel with no controller of its own is told for each pixel in each
// frame of a refresh (hw/frame_clock.h): two bits, which move the pixel a
// step toward black, a step toward white, or leave it as it is. A refresh is
// some frames of these, and how far a pixel moves in a frame is how long
// its row is driven.
//
// Four pixels go in a byte. The codes are those epdiy uses for the
// ED047TC1 on an eight-line bus (THIRD_PARTY.md): 01 toward black, 10
// toward white, 00 nothing. Which pixel goes in which bits is read one way
// in epdiy (the first in the lowest two) and the other in M5GFX (the first
// in the highest two), for the same panel on the same pins; so either can
// be had (PixelOrder), until the panel has said. The code is our own.

namespace bn::hw {

enum class Drive : std::uint8_t {
  kNone = 0,   // Left as it is.
  kBlack = 1,  // A step toward black.
  kWhite = 2,  // A step toward white.
};

// The drive for each pixel, by what it shows and what it is to show, for
// pictures of two levels (a set bit is white, as in core/display.h).
struct DriveTable {
  Drive blackToBlack = Drive::kNone;
  Drive blackToWhite = Drive::kNone;
  Drive whiteToBlack = Drive::kNone;
  Drive whiteToWhite = Drive::kNone;
};

// Every pixel toward black, or toward white, whatever it shows.
inline constexpr DriveTable kDriveAllBlack{Drive::kBlack, Drive::kBlack, Drive::kBlack, Drive::kBlack};
inline constexpr DriveTable kDriveAllWhite{Drive::kWhite, Drive::kWhite, Drive::kWhite, Drive::kWhite};
// Every pixel toward what it is to show.
inline constexpr DriveTable kDriveToPicture{Drive::kBlack, Drive::kWhite, Drive::kBlack, Drive::kWhite};
// Only the pixels that change, toward what they are to show.
inline constexpr DriveTable kDriveChanges{Drive::kNone, Drive::kWhite, Drive::kBlack, Drive::kNone};

// Where the first of a byte's four pixels goes.
enum class PixelOrder : std::uint8_t {
  kFirstLowest = 0,   // Bits 1 and 0, the next in 3 and 2.
  kFirstHighest = 1,  // Bits 7 and 6, the next in 5 and 4.
};

// Bytes of codes for a row of `columns` pixels.
constexpr std::size_t DriveRowBytes(std::size_t columns) noexcept { return (columns + 3) / 4; }

// The byte every four pixels of a row take when all of them are driven so.
constexpr std::uint8_t DriveByte(Drive drive) noexcept {
  const auto code = unsigned{std::to_underlying(drive)};
  return static_cast<std::uint8_t>(code | (code << 2U) | (code << 4U) | (code << 6U));
}

// Makes rows of codes for one table. Holds a table of 256 bytes, worked out
// once: four pixels of what a row shows and of what it is to show give a
// byte of codes at one look. The order is the panel's, and has no default:
// two drivers of one panel read it each their own way.
class DriveRows {
 public:
  DriveRows(const DriveTable& table, PixelOrder order) noexcept;

  // The codes for a row of `columns` pixels, from what it shows (`from`) and
  // what it is to show (`to`), each a row of a picture of two levels: a bit
  // a pixel, the first pixel in the top bit of the first byte. `out` takes
  // DriveRowBytes(columns) bytes; the pixels past `columns` in the last byte
  // are given nothing. False, writing nothing, if a span is too short.
  [[nodiscard]] bool Make(std::span<const std::uint8_t> from, std::span<const std::uint8_t> to, std::size_t columns,
                          std::span<std::uint8_t> out) const noexcept;

 private:
  PixelOrder order_;
  // By four pixels of `from` in the top half of the index, and of `to` in
  // the bottom, each with its first pixel in the top bit.
  std::array<std::uint8_t, 256> codes_{};
};

}  // namespace bn::hw
