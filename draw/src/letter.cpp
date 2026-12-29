#include "draw/letter.h"

#include <algorithm>
#include <expected>

#include "draw/flatten.h"
#include "draw/outline.h"

namespace bn::draw {

namespace {

// How many pixels a unit is, at `size` pixels to an em of `units` units.
constexpr Coefficient ScaleOf(Fixed size, std::uint16_t units) noexcept {
  // A size is at most 1,024 pixels, so the result fits in 32 bits even for an
  // em of one unit.
  return static_cast<Coefficient>((std::int64_t{size} * (kCoefficientOne / kFixedOne)) / units);
}

// Converts `units` to 4096ths of a pixel in the same way that the flattener
// places a point of the outline, so that the picture's box is the box of what
// the painter draws.
constexpr std::int64_t InPixels(std::int32_t units, Coefficient scale) noexcept {
  return ShiftDown(std::int64_t{units} * kFixedOne * scale, kCoefficientBits);
}

constexpr std::int64_t WholeBelow(std::int64_t fixed) noexcept { return ShiftDown(fixed, kFixedBits); }
constexpr std::int64_t WholeAbove(std::int64_t fixed) noexcept {
  return ShiftDown(fixed + (kFixedOne - 1), kFixedBits);
}

constexpr std::int64_t kMostPixels = 255;
constexpr std::int64_t kFurthest = 32767;

}  // namespace

const char* LetterStatusName(LetterStatus status) noexcept {
  switch (status) {
    case LetterStatus::kOk:
      return "ok";
    case LetterStatus::kNotBegun:
      return "not begun";
    case LetterStatus::kBadSize:
      return "bad size";
    case LetterStatus::kDamaged:
      return "damaged";
    case LetterStatus::kTooLarge:
      return "too large";
    case LetterStatus::kNoMemory:
      return "no memory";
  }
  return "unknown";
}

std::expected<LetterMeasures, LetterStatus> LetterPainter::Measure(const OutlineGlyph& glyph, std::uint16_t units,
                                                                   Fixed size) noexcept {
  if (units == 0 || size <= 0 || size > kMostSize) {
    return std::unexpected(LetterStatus::kBadSize);
  }
  OutlineBox box;
  std::uint32_t points = 0;
  if (!OutlineReader::Measure(glyph.outline, box, points)) {
    return std::unexpected(LetterStatus::kDamaged);
  }
  LetterMeasures measures;
  // To the nearest quarter of a pixel.
  const std::int64_t quarters =
      ShiftDown(((std::int64_t{glyph.advance} * size * 4) / units) + (kFixedOne / 2), kFixedBits);
  measures.advance = static_cast<std::uint16_t>(std::min<std::int64_t>(quarters, 65535));
  if (!box.any) {
    return measures;
  }
  const Coefficient scale = ScaleOf(size, units);
  const std::int64_t left = WholeBelow(InPixels(box.left, scale));
  const std::int64_t right = WholeAbove(InPixels(box.right, scale));
  const std::int64_t bottom = WholeBelow(InPixels(box.bottom, scale));
  const std::int64_t top = WholeAbove(InPixels(box.top, scale));
  if (right - left > kMostPixels || top - bottom > kMostPixels || left < -kFurthest || left > kFurthest ||
      top < -kFurthest || top > kFurthest) {
    return std::unexpected(LetterStatus::kTooLarge);
  }
  if (right == left || top == bottom) {
    return measures;  // No part of it covers a pixel.
  }
  measures.width = static_cast<std::uint8_t>(right - left);
  measures.height = static_cast<std::uint8_t>(top - bottom);
  measures.left = static_cast<std::int16_t>(left);
  measures.top = static_cast<std::int16_t>(top);
  return measures;
}

std::uint32_t LetterPainter::CapitalsAt(const OutlineFace& face, Fixed size) noexcept {
  if (face.Units() == 0 || size <= 0) {
    return 0;
  }
  // Converts 4096ths of a pixel to 64ths.
  return static_cast<std::uint32_t>((std::int64_t{face.CapHeight()} * std::min(size, kMostSize)) /
                                    (std::int64_t{face.Units()} * (kFixedOne / 64)));
}

Fixed LetterPainter::SizeForCapitals(const OutlineFace& face, std::uint32_t height) noexcept {
  if (face.CapHeight() == 0) {
    return 0;
  }
  const std::int64_t size = (std::int64_t{height} * (kFixedOne / 64) * face.Units()) / face.CapHeight();
  return static_cast<Fixed>(std::min<std::int64_t>(size, kMostSize));
}

LetterPainter::LetterPainter(std::span<std::int16_t> cells, std::span<std::uint8_t> gray) noexcept
    : cells_(cells), gray_(gray) {}

LetterStatus LetterPainter::Begin(const OutlineGlyph& glyph, std::uint16_t units, Fixed size,
                                  std::span<std::uint8_t> picture) noexcept {
  drawing_ = false;
  row_ = 0;
  stripRows_ = 0;
  lines_ = 0;
  cellsTouched_ = 0;
  pixelsVisited_ = 0;
  const std::expected<LetterMeasures, LetterStatus> measures = Measure(glyph, units, size);
  measures_ = measures.value_or(LetterMeasures{});
  status_ = measures ? LetterStatus::kOk : measures.error();
  if (status_ != LetterStatus::kOk) {
    return status_;
  }
  const std::size_t width = measures_.width;
  const std::size_t height = measures_.height;
  const std::size_t bytes = PictureBytes(measures_.width, measures_.height);
  if (picture.size() < bytes) {
    status_ = LetterStatus::kNoMemory;
    return status_;
  }
  picture_ = picture.first(bytes);
  std::fill(picture_.begin(), picture_.end(), std::uint8_t{0});
  if (width == 0) {
    return status_;  // Nothing to draw: the picture is done.
  }
  // Fills as many rows at once as the cells and the gray have room for.
  stripRows_ = std::min({kMostStripRows, height, gray_.size() / width, cells_.size() / (width + 2)});
  if (stripRows_ == 0) {
    status_ = LetterStatus::kNoMemory;
    return status_;
  }
  // Maps units to the picture's pixels: it flips y, and puts the box's left
  // edge at the picture's left edge and the box's top at the picture's first
  // row.
  const Coefficient scale = ScaleOf(size, units);
  matrix_ =
      Matrix{.a = scale, .b = 0, .c = 0, .d = -scale, .e = -measures_.left * kFixedOne, .f = measures_.top * kFixedOne};
  outline_ = glyph.outline;
  drawing_ = true;
  return status_;
}

bool LetterPainter::Step() noexcept {
  if (!drawing_) {
    return false;
  }
  const std::size_t width = measures_.width;
  const std::size_t rows = std::min<std::size_t>(stripRows_, measures_.height - row_);
  const std::span<std::uint8_t> strip = gray_.first(rows * width);
  std::fill(strip.begin(), strip.end(), std::uint8_t{255});
  const auto top = static_cast<std::int32_t>(row_);
  Filler filler;
  if (!filler.Begin(strip, width, top, cells_)) {
    status_ = LetterStatus::kNoMemory;
    drawing_ = false;
    return false;
  }
  PathFlattener flattener(filler, matrix_);
  flattener.KeepTo({0, top * kFixedOne},
                   {static_cast<Fixed>(width) * kFixedOne, (top + static_cast<Fixed>(rows)) * kFixedOne});
  if (!OutlineReader::Tell(outline_, flattener)) {
    status_ = LetterStatus::kDamaged;
    drawing_ = false;
    return false;
  }
  filler.Fill(FillRule::kNonZero, 0);
  lines_ += flattener.Lines();
  cellsTouched_ += filler.CellsTouched();
  pixelsVisited_ += filler.PixelsVisited();
  // Converts the strip's grays to ink, to the nearest third.
  for (std::size_t y = 0; y < rows; ++y) {
    for (std::size_t x = 0; x < width; ++x) {
      const std::uint32_t ink = (((255U - strip[(y * width) + x]) * 3U) + 127U) / 255U;
      const std::size_t bit = (((row_ + y) * width) + x) * 2;
      picture_[bit / 8] = static_cast<std::uint8_t>(picture_[bit / 8] | (ink << (6U - (bit % 8))));
    }
  }
  row_ += rows;
  if (row_ >= measures_.height) {
    drawing_ = false;
    return false;
  }
  return true;
}

}  // namespace bn::draw
