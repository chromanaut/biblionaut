#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

// The codes that a panel without a controller chip receives for each pixel in
// each frame of a refresh (hw/frame_clock.h). A code moves the pixel a step
// toward black or toward white, or does not move it. The time for which the
// panel drives the row determines the size of the step.
//
// A byte holds four codes of two bits. The codes have the values that epdiy
// uses for the ED047TC1 on an eight-line bus (THIRD_PARTY.md). The panel's
// shape states which end of a byte holds its first pixel (S3PanelShape in
// s3panel/panel_bus.h).
//
// LevelRows (hw/level_frames.h) makes the rows of a picture. DriveRows makes
// rows of two levels, for the T5's first light (docs/t5.md, First light).

namespace bn::hw {

enum class Drive : std::uint8_t {
  kNone = 0,   // Does not move the pixel.
  kBlack = 1,  // A step toward black.
  kWhite = 2,  // A step toward white.
};

// The drive for a pixel, which depends on the level that the pixel shows and
// the level that it should show.
struct DriveTable {
  Drive blackToBlack = Drive::kNone;
  Drive blackToWhite = Drive::kNone;
  Drive whiteToBlack = Drive::kNone;
  Drive whiteToWhite = Drive::kNone;
};

// Drives every pixel toward white.
inline constexpr DriveTable kDriveAllWhite{Drive::kWhite, Drive::kWhite, Drive::kWhite, Drive::kWhite};
// Drives every pixel toward what it should show.
inline constexpr DriveTable kDriveToPicture{Drive::kBlack, Drive::kWhite, Drive::kBlack, Drive::kWhite};
// Drives only the pixels that change.
inline constexpr DriveTable kDriveChanges{Drive::kNone, Drive::kWhite, Drive::kBlack, Drive::kNone};

// The position of the first of a byte's four pixels.
enum class PixelOrder : std::uint8_t {
  kFirstLowest = 0,   // In bits 1 and 0, and the next in 3 and 2.
  kFirstHighest = 1,  // In bits 7 and 6, and the next in 5 and 4.
};

// Returns the size of the codes for a row of `columns` pixels, in bytes.
constexpr std::size_t DriveRowBytes(std::size_t columns) noexcept { return (columns + 3) / 4; }

// Returns the byte that gives all four pixels the same drive.
constexpr std::uint8_t DriveByte(Drive drive) noexcept {
  const auto code = unsigned{std::to_underlying(drive)};
  return static_cast<std::uint8_t>(code | (code << 2U) | (code << 4U) | (code << 6U));
}

// Makes rows of codes for one table, from rows of two levels. A lookup table
// gives the byte of codes for four pixels at a time.
class DriveRows {
 public:
  DriveRows(const DriveTable& table, PixelOrder order) noexcept;

  // Writes the codes for a row of `columns` pixels into the first
  // DriveRowBytes(columns) bytes of `out`. `from` is what the row shows, and
  // `to` is what it should show. Each holds one bit per pixel, with the first
  // pixel in the top bit of the first byte, and a set bit is white. The codes
  // past `columns` in the last byte drive nothing. Returns false, and writes
  // nothing, if a span is too short.
  [[nodiscard]] bool Make(std::span<const std::uint8_t> from, std::span<const std::uint8_t> to, std::size_t columns,
                          std::span<std::uint8_t> out) const noexcept;

 private:
  PixelOrder order_;
  // The top four bits of the index are four pixels of `from`, and the bottom
  // four bits are the same pixels of `to`.
  std::array<std::uint8_t, 256> codes_{};
};

}  // namespace bn::hw
