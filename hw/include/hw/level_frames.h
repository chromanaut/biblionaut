#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/display.h"
#include "hw/drive_codes.h"
#include "hw/frame_clock.h"

// Makes a frame's rows from two pictures of four levels, two bits per pixel:
// what a panel driven frame by frame shows (the old image) and what it
// should show (the new image). A table gives the drive for each pixel from
// its old level and its new one. So a refresh shows a picture's grays at
// once, from whatever the panel shows, whereas a controller with two planes
// of one bit per pixel needs a refresh in black and white and then a gray
// pass (hw/plane_controller.h).
//
// An image is the panel's rows, each LevelRowBytes(width) bytes, with four
// pixels per byte and the first pixel in the top two bits. Each pixel holds
// its level: 0 black, 1 dark gray, 2 light gray, 3 white, as in a picture of
// four levels (core/display.h).

namespace bn::hw {

// The levels of an image's pixels.
inline constexpr std::uint8_t kBlackLevel = 0;
inline constexpr std::uint8_t kDarkGrayLevel = 1;
inline constexpr std::uint8_t kLightGrayLevel = 2;
inline constexpr std::uint8_t kWhiteLevel = 3;

// The bytes that a row of `columns` pixels of an image occupies.
constexpr std::size_t LevelRowBytes(std::size_t columns) noexcept { return (columns + 3) / 4; }

// The drive for each pixel, by the level it shows and the level it should
// show: `drives[4 * from + to]`.
struct LevelTable {
  std::array<Drive, 16> drives{};

  constexpr Drive At(std::uint32_t from, std::uint32_t to) const noexcept { return drives.at((4 * from) + to); }
};

// One phase of a refresh: `frames` frames, in which `table` gives each
// pixel's drive.
struct LevelPhase {
  LevelTable table;
  std::uint16_t frames = 0;
};

// Makes rows of codes for one drive table, from rows of two images. It holds
// two lookup tables of 256 bytes, computed once, so that two pixels of the
// old image and the same two of the new image produce their codes in one
// lookup. A byte of codes then needs two lookups: one for its first two
// pixels and one for its second two.
class LevelRows {
 public:
  LevelRows(const LevelTable& table, PixelOrder order) noexcept;

  // Writes the codes for a row of `columns` pixels, from what the row shows
  // (`from`) and what it should show (`to`), each LevelRowBytes(columns)
  // bytes. `out` receives DriveRowBytes(columns) bytes, and the pixels past
  // `columns` in the last byte are not driven. Returns false, and writes
  // nothing, if a span is too short.
  [[nodiscard]] bool Make(std::span<const std::uint8_t> from, std::span<const std::uint8_t> to, std::size_t columns,
                          std::span<std::uint8_t> out) const noexcept;

 private:
  PixelOrder order_;
  // Indexed by the two pixels' old levels in the top half of the index and
  // their new levels in the bottom half, with the first pixel's level in the
  // higher two bits of each half. The tables hold the codes in the positions
  // of a byte's first two pixels and of its second two.
  std::array<std::uint8_t, 256> firstTwo_{};
  std::array<std::uint8_t, 256> secondTwo_{};
};

class LevelFrameRows final : public FrameRows {
 public:
  // Rows of `size`, from `from` (what the panel shows) to `to` (what it
  // should show), each LevelRowBytes(size.width) * size.height bytes.
  LevelFrameRows(const LevelTable& table, PixelOrder order, core::DisplaySize size, std::span<const std::uint8_t> from,
                 std::span<const std::uint8_t> to) noexcept;

  // Writes the codes for row `row` into the first DriveRowBytes(size.width)
  // bytes of `codes`, and leaves the rest of `codes` as it is. A row past the
  // panel's last row, or one that the images are too short for, gets codes
  // that drive nothing.
  void Row(std::uint16_t row, std::span<std::uint8_t> codes) noexcept override;

 private:
  LevelRows rows_;
  core::DisplaySize size_;
  std::span<const std::uint8_t> from_;
  std::span<const std::uint8_t> to_;
  // A table that drives every pixel the same way makes its rows without
  // reading the images.
  bool flat_ = false;
  std::uint8_t flatByte_ = 0;
};

// The refreshes of the T5's panel, the ED047TC1, in four levels, with the
// frame counts that its first light and its gray pass found (docs/t5.md).
// Four frames of 50 us move a pixel from white to black, and eight move it
// from black to white. A gray is a black pixel driven toward white for two
// frames (dark) or four (light). These counts are a first guess at a third
// and two thirds of the way, and the project has yet to settle them by eye
// on the panel. Every refresh ends each pixel at its new level from any old
// one, on the assumption that driving a pixel toward black or white for
// longer than it needs to get there leaves it there.
//
// Fast: drives only the pixels whose level changes. Four frames drive those
// becoming black or gray toward black, and those becoming white toward
// white. Two frames drive those becoming white or either gray toward white,
// and two more drive those becoming white or light gray.
//
// Half and full: drive every pixel toward black and then toward white, for
// four frames each (half) or ten each (full), which leaves no trace of the
// previous picture. Then four frames drive those becoming black or gray
// toward black, and the grays' frames drive the grays toward white.
std::span<const LevelPhase> LevelPhasesFor(core::RefreshMode mode) noexcept;

}  // namespace bn::hw
