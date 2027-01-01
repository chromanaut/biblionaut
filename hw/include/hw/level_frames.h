#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>

#include "core/display.h"
#include "hw/drive_codes.h"
#include "hw/frame_clock.h"

// Makes the rows of a refresh's frames from two images of four levels: what the
// panel shows, and what it should show. A table gives the drive for each pixel
// from its old and its new level, so one refresh can change any level into any
// other. docs/panel-and-buttons.md (Refreshing the panel) explains the phases.
//
// An image is the panel's rows, each of LevelRowBytes(width) bytes. A byte
// holds four pixels of two bits, with the first pixel in the top two bits.

namespace bn::hw {

// The levels of an image's pixels, as in a picture of four levels
// (core/display.h).
inline constexpr std::uint8_t kBlackLevel = 0;
inline constexpr std::uint8_t kDarkGrayLevel = 1;
inline constexpr std::uint8_t kLightGrayLevel = 2;
inline constexpr std::uint8_t kWhiteLevel = 3;

// Returns the size of a row of `columns` pixels, in bytes.
constexpr std::size_t LevelRowBytes(std::size_t columns) noexcept { return (columns + 3) / 4; }

// The drive for a pixel from its old and its new level: `drives[4 * from +
// to]`.
struct LevelTable {
  std::array<Drive, 16> drives{};

  constexpr Drive At(std::uint32_t from, std::uint32_t to) const noexcept { return drives.at((4 * from) + to); }
};

// A phase of a refresh: `frames` frames that use the same table.
struct LevelPhase {
  LevelTable table;
  std::uint16_t frames = 0;
};

// Makes rows of codes for one table, from rows of two images. Two lookup tables
// give the codes for two pixels at a time, so a byte of codes takes two
// lookups.
class LevelRows {
 public:
  LevelRows(const LevelTable& table, PixelOrder order) noexcept;

  // Writes the codes for a row of `columns` pixels into the first
  // DriveRowBytes(columns) bytes of `out`. `from` is what the row shows, and
  // `to` what it should show. The codes past `columns` in the last byte drive
  // nothing. Returns false, and writes nothing, if a span is too short.
  [[nodiscard]] bool Make(std::span<const std::uint8_t> from, std::span<const std::uint8_t> to, std::size_t columns,
                          std::span<std::uint8_t> out) const noexcept;

 private:
  PixelOrder order_;
  // The codes of a byte's first two pixels, and of its second two. The top half
  // of the index is the old levels of two pixels, and the bottom half the new
  // levels.
  std::array<std::uint8_t, 256> firstTwo_{};
  std::array<std::uint8_t, 256> secondTwo_{};
};

// Makes the rows of a frame from two whole images, for ClockFrame().
class LevelFrameRows final : public FrameRows {
 public:
  // `from` is what the panel shows, and `to` what it should show. Each holds
  // LevelRowBytes(size.width) * size.height bytes, and must outlive this
  // object.
  LevelFrameRows(const LevelTable& table, PixelOrder order, core::DisplaySize size, std::span<const std::uint8_t> from,
                 std::span<const std::uint8_t> to) noexcept;

  // Writes the codes for row `row` into the first DriveRowBytes(size.width)
  // bytes of `codes`. The codes of a row outside the panel, or past the end of
  // an image, drive nothing.
  void Row(std::uint16_t row, std::span<std::uint8_t> codes) noexcept override;

 private:
  LevelRows rows_;
  core::DisplaySize size_;
  std::span<const std::uint8_t> from_;
  std::span<const std::uint8_t> to_;
  // Whether the table drives every pixel in the same way, so that a row needs
  // neither image.
  bool flat_ = false;
  std::uint8_t flatByte_ = 0;
};

// How many frames move a pixel to each level. Each panel states its own counts,
// because panels differ in how far a frame moves a pixel (S3PanelShape in
// s3panel/panel_bus.h).
struct LevelFrameCounts {
  std::uint16_t toBlack = 0;    // From white to black.
  std::uint16_t darkGray = 0;   // From black toward white, to dark gray.
  std::uint16_t lightGray = 0;  // From black toward white, to light gray: more than to dark gray.
  // From black to white in a fast refresh, so that no trace of the black
  // remains. A fast refresh lasts at least toBlack plus lightGray frames, so a
  // smaller count has no effect.
  std::uint16_t toWhite = 0;
};

// The phases of one refresh, in order.
class LevelPhases {
 public:
  constexpr LevelPhases(std::initializer_list<LevelPhase> phases) noexcept {
    for (const LevelPhase& phase : phases) {
      if (count_ < phases_.size()) {
        phases_.at(count_) = phase;
        ++count_;
      }
    }
  }

  constexpr std::span<const LevelPhase> All() const noexcept { return std::span(phases_).first(count_); }

 private:
  std::array<LevelPhase, 5> phases_{};
  std::size_t count_ = 0;
};

// Returns the phases of a refresh, after which every pixel is at its new level.
// This requires a panel on which driving a black pixel further toward black, or
// a white one further toward white, changes nothing.
//
// A fast refresh drives only the pixels whose level changes, in four phases:
//
//  - `toBlack` frames drive the new black and gray pixels toward black, and the
//    new white pixels toward white.
//  - `darkGray` frames drive the new gray and white pixels toward white.
//  - The rest of the `lightGray` frames drive the new light gray and white
//    pixels toward white.
//  - The rest of the `toWhite` frames, which include all of the frames above,
//    drive the new white pixels toward white.
//
// A half or full refresh first drives every pixel to black and then to white,
// to clear the old image. It then drives the new black and gray pixels toward
// black, and the new grays toward white.
LevelPhases LevelPhasesFor(core::RefreshMode mode, const LevelFrameCounts& counts) noexcept;

}  // namespace bn::hw
