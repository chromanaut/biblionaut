#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/display.h"
#include "hw/drive_codes.h"
#include "hw/frame_clock.h"

// A frame's rows made from two pictures of four levels: what a panel driven
// frame by frame shows (the old image) and what it is to show (the new),
// two bits a pixel, each pixel driven by a table from its old level to its
// new. So a refresh shows a picture's grays at once, from whatever the
// panel shows, where a controller of two planes of a bit a pixel takes a
// refresh in black and white and a gray pass after it
// (hw/plane_controller.h).
//
// An image is the panel's rows, each LevelRowBytes(width) bytes, four
// pixels a byte with the first in the top two bits, each its level: 0
// black, 1 dark gray, 2 light gray, 3 white, as a picture of four levels
// has them (core/display.h).

namespace bn::hw {

// The levels of an image's pixels.
inline constexpr std::uint8_t kBlackLevel = 0;
inline constexpr std::uint8_t kDarkGrayLevel = 1;
inline constexpr std::uint8_t kLightGrayLevel = 2;
inline constexpr std::uint8_t kWhiteLevel = 3;

// Bytes a row of `columns` pixels of an image takes.
constexpr std::size_t LevelRowBytes(std::size_t columns) noexcept { return (columns + 3) / 4; }

// The drive for each pixel, by the level it shows and the level it is to
// show: `drives[4 * from + to]`.
struct LevelTable {
  std::array<Drive, 16> drives{};

  constexpr Drive At(std::uint32_t from, std::uint32_t to) const noexcept { return drives.at((4 * from) + to); }
};

// A refresh's frames of one kind: `frames` frames, each pixel driven by
// `table`.
struct LevelPhase {
  LevelTable table;
  std::uint16_t frames = 0;
};

// Makes rows of codes for one table, from rows of two images. Holds two
// tables of 256 bytes, worked out once: two pixels of the old image and the
// same two of the new give their codes at one look, so a byte of codes is
// two looks, for the first two of its pixels and the second two.
class LevelRows {
 public:
  LevelRows(const LevelTable& table, PixelOrder order) noexcept;

  // The codes for a row of `columns` pixels, from what it shows (`from`) and
  // what it is to show (`to`), each LevelRowBytes(columns) bytes. `out`
  // takes DriveRowBytes(columns) bytes; the pixels past `columns` in the
  // last byte are given nothing. False, writing nothing, if a span is too
  // short.
  [[nodiscard]] bool Make(std::span<const std::uint8_t> from, std::span<const std::uint8_t> to, std::size_t columns,
                          std::span<std::uint8_t> out) const noexcept;

 private:
  PixelOrder order_;
  // By the two pixels' old levels in the top half of the index and new in
  // the bottom, the first pixel's in the higher two bits of each half: their
  // codes where a byte's first two pixels go, and where its second two go.
  std::array<std::uint8_t, 256> firstTwo_{};
  std::array<std::uint8_t, 256> secondTwo_{};
};

class LevelFrameRows final : public FrameRows {
 public:
  // Rows of `size`, from `from` (what the panel shows) to `to` (what it is
  // to show), each LevelRowBytes(size.width) * size.height bytes.
  LevelFrameRows(const LevelTable& table, PixelOrder order, core::DisplaySize size, std::span<const std::uint8_t> from,
                 std::span<const std::uint8_t> to) noexcept;

  // The codes for row `row` into the first DriveRowBytes(size.width) bytes
  // of `codes`; the rest of `codes` is left as it is. A row past the
  // panel's, or images too short for it, is given nothing.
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

// The refreshes of the T5's panel, the ED047TC1, in four levels, as its
// first light and its gray pass found them (docs/t5.md). Four frames of 50
// us take a pixel from white to black, and eight from black to white; the
// grays are a black driven toward white for two frames (dark) and four
// (light), a first guess at a third and two thirds of the way, for the eye
// to settle on the panel. Every refresh ends each pixel at its new level
// from any old one, driving a pixel toward black or white for longer than
// it takes to get there being taken to leave it there.
//
// Fast: only the pixels whose level changes are driven. Four frames, those
// to be black or gray toward black and those to be white toward white; two,
// those to be white and either gray toward white; and two more, those to be
// white and the light grays.
//
// Half and full: every pixel driven toward black and toward white, four
// frames each and ten each, which leaves no trace of the picture before;
// then four frames of those to be black or gray toward black, and the
// grays' frames toward white.
std::span<const LevelPhase> LevelPhasesFor(core::RefreshMode mode) noexcept;

}  // namespace bn::hw
