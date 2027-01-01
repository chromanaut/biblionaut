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

namespace bn::draw {

// Reads the size in pixels of a PNG, JPEG, GIF, or SVG from the start of its
// file, and stops as soon as it knows the size. docs/pictures.md explains the
// design. The chapter importer calls this class through core::PictureSizer,
// which describes the order of the calls.
//
// The size of a GIF is the size of its logical screen. The size of an SVG is
// SvgSize::Natural(), rounded to the nearest pixel, and at least one pixel.
//
// A JPEG or a PNG has a size even if its reader cannot decode the picture, such
// as a JPEG with arithmetic coding or an interlaced PNG.
//
// Size() returns false if the file has an error before its size is known, if a
// side is zero, or if the picture is of another kind.
//
// The object holds all of the memory that it uses. Used by one task.
class PictureSizes final : public core::PictureSizer {
 public:
  // The most bytes of an SVG that one Step() reads.
  static constexpr std::size_t kSvgBytes = 512;
  // The bytes of a GIF that hold its size: the signature, the width, and the
  // height.
  static constexpr std::size_t kGifBytes = 10;
  // The most tokens that one Step() reads from an SVG.
  static constexpr std::uint32_t kSvgTokensPerStep = 16;
  // The most bytes that one Step() reads from its source. The largest step
  // reads part of a JPEG segment: a marker, the segment's length,
  // kSegmentBytes, and the bytes that the JPEG reader buffers. The assertion
  // compares that step with the steps for a PNG (the signature, a chunk's
  // start, kChunkBytes, and the CRC) and for an SVG.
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
  // Ends the reading and returns false. The picture has no size if either side
  // is zero.
  bool Done(std::uint32_t width, std::uint32_t height) noexcept;

  PngReader png_;
  JpegReader jpeg_;
  SvgTagReader svgTags_;
  SvgSizeReader svgSize_;
  core::ByteSource* source_ = nullptr;
  core::PictureKind kind_ = core::PictureKind::kOther;
  bool more_ = false;
  std::uint32_t width_ = 0;  // 0 if the picture has no size.
  std::uint32_t height_ = 0;
  std::array<std::uint8_t, kSvgBytes> bytes_{};
  std::size_t fill_ = 0;  // The number of bytes of the file in bytes_.
  std::size_t at_ = 0;    // The next byte of an SVG to parse.
  bool ended_ = false;    // Whether the SVG's file has ended.
};

}  // namespace bn::draw
