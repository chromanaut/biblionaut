#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "draw/font.h"

// Measures how many bytes a fonts image's bitmaps would occupy in encodings
// other than the image's own, to help choose an encoding or the sizes of a
// preset. It does not change the image, and the firmware reads none of these
// encodings.
//
//   uncompressed    The image's own encoding: two bits per pixel, in rows,
//                   padded to a byte at the end of each glyph.
//   run-length      Each glyph as runs of pixels of one level (RunLength()). A
//                   run is a byte: the level in the two highest bits, and the
//                   length minus one in the other six.
//   DEFLATE         Each glyph compressed by zlib at its highest level, without
//                   a header.
//   smallest        Each glyph in the smallest of these three. An image would
//                   also need two bits per glyph for the choice, which these
//                   sizes leave out.
//   in groups       16, 64, or 256 consecutive glyphs of a face, or all of
//                   them, compressed together by DEFLATE. To draw one glyph, the
//                   firmware would have to decompress its group.
//
// The sizes leave out a face's tables, although groups would also need a table
// of their offsets.

namespace bn::font_tool {

// Encodes a glyph's bitmap as runs. Returns nothing for a glyph without pixels.
std::vector<std::uint8_t> RunLength(const draw::Glyph& glyph);

// Compresses `bytes` with DEFLATE, without a header or a checksum.
std::vector<std::uint8_t> Deflated(std::span<const std::uint8_t> bytes);

// The size of the bitmaps in each encoding, in bytes.
struct PictureSizes {
  std::size_t asTheyAre = 0;
  std::size_t runLength = 0;
  std::size_t deflate = 0;
  std::size_t best = 0;
  std::size_t groupsOf16 = 0;
  std::size_t groupsOf64 = 0;
  std::size_t groupsOf256 = 0;
  std::size_t wholeFaces = 0;
  // The number of glyphs for which each encoding is the smallest. A glyph
  // without pixels counts as uncompressed.
  std::size_t bestAsTheyAre = 0;
  std::size_t bestRunLength = 0;
  std::size_t bestDeflate = 0;

  PictureSizes& operator+=(const PictureSizes& other) noexcept;
};

// All faces of one size.
struct SizeOfFaces {
  std::uint16_t size = 0;  // Pixels per em.
  std::size_t faces = 0;
  std::size_t glyphs = 0;
  PictureSizes pictures;
};

struct ImageSizes {
  bool ok = false;
  std::string error;               // If `ok` is false, the reason.
  std::size_t imageBytes = 0;      // The length in the image's header.
  std::size_t tableBytes = 0;      // All bytes except the bitmaps.
  std::vector<SizeOfFaces> sizes;  // In order of size.
  SizeOfFaces all;                 // All faces. Its `size` is 0.
};

// Measures every glyph of `image`. Fails if the image is not valid.
ImageSizes MeasureImage(std::span<const std::uint8_t> image);

}  // namespace bn::font_tool
