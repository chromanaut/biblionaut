#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "draw/font.h"

// How many bytes a fonts image's pictures would occupy in encodings other
// than the image's own, which stores them uncompressed. It helps in
// choosing an encoding, and in choosing the sizes of the ladder from the
// fonts themselves. Nothing here changes an image, and the firmware reads
// none of these encodings.
//
// The encodings, for the pictures of one face:
//
//   uncompressed    two bits per pixel, each glyph's rows end to end and
//                   padded to a byte: what the image stores.
//   run-length      each glyph by itself, as runs of pixels of one level:
//                   a byte per run, with its level in the highest two bits
//                   and one less than its length, which is at most 64, in
//                   the other six (RunLength()).
//   DEFLATE         each glyph by itself, its bytes compressed by zlib at
//                   its highest level, with nothing around the stream.
//   smallest        each glyph by itself in whichever of the three is
//                   smallest for it. (The choice has to be stored too: two
//                   bits per glyph, which a glyph's record has spare.)
//   in groups       the glyphs in the order the face stores them, a fixed
//                   number at a time, each group's bytes compressed
//                   together by DEFLATE: 16, 64 and 256 per group, and the
//                   whole face as one group. Drawing one glyph requires
//                   decompressing its group, and keeping the group if the
//                   next glyph is to be quick.
//
// A face's tables (its record, its ranges, its glyphs' records) are the
// same in every encoding, except for whatever records where a group begins,
// which is not counted.

namespace bn::font_tool {

// A glyph's picture as runs. Empty for a picture of no pixels.
std::vector<std::uint8_t> RunLength(const draw::Glyph& glyph);

// `bytes` compressed by DEFLATE, with no header or checksum around it.
std::vector<std::uint8_t> Deflated(std::span<const std::uint8_t> bytes);

// The bytes of the pictures, in each encoding.
struct PictureSizes {
  std::size_t asTheyAre = 0;
  std::size_t runLength = 0;
  std::size_t deflate = 0;
  std::size_t best = 0;
  std::size_t groupsOf16 = 0;
  std::size_t groupsOf64 = 0;
  std::size_t groupsOf256 = 0;
  std::size_t wholeFaces = 0;
  // Of the glyphs encoded one at a time, how many were smallest in each
  // encoding: uncompressed (counting a glyph with no pixels), as runs, and
  // by DEFLATE.
  std::size_t bestAsTheyAre = 0;
  std::size_t bestRunLength = 0;
  std::size_t bestDeflate = 0;

  PictureSizes& operator+=(const PictureSizes& other) noexcept;
};

// The faces of one size, taken together.
struct SizeOfFaces {
  std::uint16_t size = 0;  // Pixels per em.
  std::size_t faces = 0;
  std::size_t glyphs = 0;
  PictureSizes pictures;
};

struct ImageSizes {
  bool ok = false;
  std::string error;               // If not: why the image could not be measured.
  std::size_t imageBytes = 0;      // The length that the image's header states.
  std::size_t tableBytes = 0;      // The bytes that are not pictures.
  std::vector<SizeOfFaces> sizes;  // In order of size.
  SizeOfFaces all;                 // Every face; its `size` is 0.
};

// Measures every glyph of `image`.
ImageSizes MeasureImage(std::span<const std::uint8_t> image);

}  // namespace bn::font_tool
