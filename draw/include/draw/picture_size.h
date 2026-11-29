#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/byte_source.h"
#include "core/picture_size.h"
#include "draw/jpeg.h"
#include "draw/png.h"
#include "draw/svg_render.h"

// A picture's size in pixels, read from the start of its file by the
// readers of draw: what importing a chapter asks of a core::PictureSizer.
//
//   - PNG: the header, which has to be the first chunk. Nothing after it
//     is read.
//   - JPEG: the frame header, which comes after whatever segments a file
//     has before it; those are passed over, a step at a time. A header
//     the reader takes is a size, whether or not the picture is one it
//     draws (of 12 bits, of four components, coded arithmetically).
//   - GIF: the logical screen's width and height, which follow the
//     signature ("GIF87a" or "GIF89a"); nothing else of it is read.
//   - SVG: the first element's size, as the drawing viewer sizes a
//     drawing (SvgSize::Natural()): its `width` and `height` in something
//     other than a percentage, one taken from the other and the view box
//     where it is missing, the view box's where both are, and 300 by 150
//     where it says nothing. Rounded to the nearest pixel, and one at the
//     least.
//
// A picture that its reader does not take for one of its kind (a header
// that is wrong, a file that ends first, a drawing that goes wrong before
// its first tag ends), a size of nothing, or a kind it does not read, has
// no size.
//
// Its memory is this object: an SVG reader, the readers of PNG and JPEG
// with no rows, and 512 bytes for an SVG's text. Used by one task.
namespace bn::draw {

class PictureSizes final : public core::PictureSizer {
 public:
  // What a Step() reads of an SVG, and of a GIF, at the most.
  static constexpr std::size_t kSvgBytes = 512;
  static constexpr std::size_t kGifBytes = 10;
  // The most bytes one Step() takes from its source: a JPEG segment's call
  // (a marker, its length and kSegmentBytes, and what the reader buffers),
  // or a PNG chunk's (the signature, a chunk's start, kChunkBytes and the
  // checksum), or kSvgBytes.
  static constexpr std::size_t kMostBytesPerStep = JpegReader::kSegmentBytes + 4 + JpegReader::kInputBytes;
  static_assert(kMostBytesPerStep >= 8 + 8 + PngReader::kChunkBytes + 4 && kMostBytesPerStep >= kSvgBytes);

  PictureSizes() noexcept;

  PictureSizes(const PictureSizes&) = delete;
  PictureSizes& operator=(const PictureSizes&) = delete;
  ~PictureSizes() = default;

  void Begin(core::ByteSource& source, core::PictureKind kind) noexcept override;
  [[nodiscard]] bool Step() noexcept override;
  [[nodiscard]] bool Size(std::uint32_t& width, std::uint32_t& height) const noexcept override;
  std::size_t MostBytesPerStep() const noexcept override { return kMostBytesPerStep; }

 private:
  bool StepGif() noexcept;
  bool StepSvg() noexcept;
  // The reading is over, with this size or none.
  bool Done(std::uint32_t width, std::uint32_t height) noexcept;

  PngReader png_;
  JpegReader jpeg_;
  SvgRenderer svg_;
  core::ByteSource* source_ = nullptr;
  core::PictureKind kind_ = core::PictureKind::kOther;
  bool more_ = false;
  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  std::array<std::uint8_t, kSvgBytes> bytes_{};
  std::size_t fill_ = 0;  // Bytes of an SVG read and not yet taken,
  std::size_t at_ = 0;    // from here.
  bool ended_ = false;    // The SVG's file has ended.
};

}  // namespace bn::draw
