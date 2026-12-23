#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/byte_source.h"
#include "core/picture_size.h"
#include "draw/jpeg.h"
#include "draw/png.h"
#include "draw/svg_size.h"
#include "draw/svg_tags.h"

// Reads a picture's size in pixels from the start of its file, using draw's
// readers. The chapter importer requests this size from a core::PictureSizer.
//
//   - PNG: the header, which must be the first chunk. The sizer reads
//     nothing after it.
//   - JPEG: the frame header, which comes after any segments that the file
//     has before it; the JPEG reader skips those, a step at a time. Any
//     header that the JPEG reader accepts yields a size, whether or not it
//     can decode the picture (one of 12 bits, of four components, or with
//     arithmetic coding).
//   - GIF: the logical screen's width and height, which follow the
//     signature ("GIF87a" or "GIF89a"); the sizer reads no more of the file.
//   - SVG: the first element's size, as the drawing viewer sizes a drawing
//     (SvgSize::Natural()): its `width` and `height` in any unit other than
//     a percentage. If one of them is missing, the sizer derives it from the
//     other and the view box; if both are missing, the size is the view
//     box's; if the element specifies no size at all, it is 300 by 150. The
//     sizer rounds the size to the nearest pixel, with a minimum of one.
//
// A picture has no size if its reader does not accept it as a file of its
// kind (a wrong header, a file that ends early, a drawing that fails before
// its first tag ends), if its size is zero, or if it is of a kind that the
// sizer does not read.
//
// Its memory is this object: the PNG and JPEG readers with no room for rows, a
// reader of an SVG's tags, SvgSizeReader, and 512 bytes for an SVG's text. The
// object is 13,464 bytes on the device. Used by one task.
namespace bn::draw {

class PictureSizes final : public core::PictureSizer {
 public:
  // The most bytes of an SVG, and of a GIF, that one Step() reads.
  static constexpr std::size_t kSvgBytes = 512;
  static constexpr std::size_t kGifBytes = 10;
  // The most items that one Step() reads from an SVG's tags.
  static constexpr std::uint32_t kSvgTokensPerStep = 16;
  // The most bytes that one Step() consumes from its source: for a call that
  // reads a JPEG segment (a marker, its length and kSegmentBytes, plus what
  // the JPEG reader buffers), for a call that reads a PNG chunk (the
  // signature, a chunk's start, kChunkBytes and the CRC), or kSvgBytes.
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
  // Ends the reading, with this size or with none.
  bool Done(std::uint32_t width, std::uint32_t height) noexcept;

  PngReader png_;
  JpegReader jpeg_;
  SvgTagReader svgTags_;
  SvgSizeReader svgSize_;
  core::ByteSource* source_ = nullptr;
  core::PictureKind kind_ = core::PictureKind::kOther;
  bool more_ = false;
  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  std::array<std::uint8_t, kSvgBytes> bytes_{};
  std::size_t fill_ = 0;  // Bytes of an SVG read and not yet consumed,
  std::size_t at_ = 0;    // starting here.
  bool ended_ = false;    // The SVG's file has ended.
};

}  // namespace bn::draw
