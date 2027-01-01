#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

#include "font_image.h"

// Builds outlines for tests from the formats in draw/outline.h and draw/font.h.
// It writes an outline from its points, and adds faces of outlines to an image
// that FontImageBytes() built. This code shares nothing with the font builder
// or with the code that reads the image.

namespace bn::test {

// A point of an outline: its position in the font's units, and its kind, which
// is 0 on the outline, 1 for a quadratic control point, and 2 for a cubic one.
struct OutlinePoint {
  int x = 0;
  int y = 0;
  unsigned kind = 0;
};
using OutlineContour = std::vector<OutlinePoint>;

// Appends a number as an outline stores it.
inline void PutOutlineNumber(std::vector<std::uint8_t>& out, std::uint32_t value) {
  while (value > 0x7FU) {
    out.push_back(static_cast<std::uint8_t>(0x80U | (value & 0x7FU)));
    value >>= 7U;
  }
  out.push_back(static_cast<std::uint8_t>(value));
}

// Folds a number that may be negative, as draw/outline.h describes.
inline std::uint32_t FoldedNumber(int value) {
  return value >= 0 ? static_cast<std::uint32_t>(value) * 2U : (static_cast<std::uint32_t>(-value) * 2U) - 1U;
}

// Returns the bytes of an outline with these contours.
inline std::vector<std::uint8_t> OutlineOf(const std::vector<OutlineContour>& contours) {
  std::vector<std::uint8_t> out;
  PutOutlineNumber(out, static_cast<std::uint32_t>(contours.size()));
  int x = 0;
  int y = 0;
  for (const OutlineContour& contour : contours) {
    PutOutlineNumber(out, static_cast<std::uint32_t>(contour.size()));
    for (const OutlinePoint& point : contour) {
      PutOutlineNumber(out, (FoldedNumber(point.x - x) << 2U) | point.kind);
      PutOutlineNumber(out, FoldedNumber(point.y - y));
      x = point.x;
      y = point.y;
    }
  }
  return out;
}

// Returns a rectangle from (left, bottom) to (right, top) with its corners on
// the outline, traced in the direction of a letter's outer contour.
inline OutlineContour BoxContour(int left, int bottom, int right, int top) {
  return {{left, bottom, 0}, {left, top, 0}, {right, top, 0}, {right, bottom, 0}};
}

struct ImageOutlineGlyph {
  std::uint16_t advance = 0;        // Units.
  std::vector<std::uint8_t> bytes;  // The outline that OutlineOf() returned, which a test may corrupt.
};

struct ImageOutlines {
  std::uint8_t role = 0;
  std::uint8_t style = 0;
  std::uint16_t units = 1000;
  std::int16_t ascent = 800;
  std::int16_t descent = 200;
  std::uint16_t capHeight = 700;
  std::uint16_t xHeight = 500;
  std::map<std::uint32_t, ImageOutlineGlyph> glyphs;  // By code point.
};

// The offsets at which WithOutlines() writes the parts of a face of outlines.
struct ImageOutlinePlaces {
  std::size_t record = 0;
  std::size_t ranges = 0;
  std::size_t rangeCount = 0;
  std::size_t glyphs = 0;
  std::size_t glyphCount = 0;
  std::size_t outlines = 0;
  std::size_t outlineBytes = 0;
};

// Returns `image`, which FontImageBytes() built, with these faces of outlines
// added. Their records follow the records of the image's faces. The function
// shifts everything after those by the size of the new records, and puts the
// new tables and outlines at the end.
inline std::vector<std::uint8_t> WithOutlines(std::vector<std::uint8_t> image,
                                              const std::vector<ImageOutlines>& outlines,
                                              std::vector<ImageOutlinePlaces>* places = nullptr) {
  constexpr std::size_t kHeader = 16;
  constexpr std::size_t kFace = 48;
  constexpr std::size_t kOutlineFace = 36;
  const std::size_t faces = image[6] | (std::size_t{image[7]} << 8U);
  const std::size_t records = kHeader + (faces * kFace);
  const std::size_t moved = outlines.size() * kOutlineFace;
  image.insert(image.begin() + static_cast<std::ptrdiff_t>(records), moved, 0);
  const auto get32 = [&image](std::size_t at) {
    return std::uint32_t{image[at]} | (std::uint32_t{image[at + 1]} << 8U) | (std::uint32_t{image[at + 2]} << 16U) |
           (std::uint32_t{image[at + 3]} << 24U);
  };
  for (std::size_t f = 0; f < faces; ++f) {
    for (const std::size_t field : {16U, 24U, 28U, 36U, 44U}) {
      const std::size_t at = kHeader + (f * kFace) + field;
      PutLe32(image, at, get32(at) + static_cast<std::uint32_t>(moved));
    }
  }
  PutLe16(image, 12, static_cast<std::uint32_t>(outlines.size()));
  if (places != nullptr) {
    places->clear();
  }
  for (std::size_t f = 0; f < outlines.size(); ++f) {
    const ImageOutlines& face = outlines[f];
    ImageOutlinePlaces put;
    put.record = records + (f * kOutlineFace);
    put.ranges = image.size();
    std::uint32_t number = 0;
    std::uint32_t last = 0;
    std::size_t rangeAt = 0;
    for (const auto& [codePoint, glyph] : face.glyphs) {
      if (put.rangeCount != 0 && codePoint == last + 1) {
        PutLe32(image, rangeAt + 4, get32(rangeAt + 4) + 1);
      } else {
        rangeAt = image.size();
        image.resize(rangeAt + 12, 0);
        PutLe32(image, rangeAt, codePoint);
        PutLe32(image, rangeAt + 4, 1);
        PutLe32(image, rangeAt + 8, number);
        ++put.rangeCount;
      }
      last = codePoint;
      ++number;
    }
    put.glyphs = image.size();
    put.glyphCount = face.glyphs.size();
    image.resize(put.glyphs + (face.glyphs.size() * 8), 0);
    std::vector<std::uint8_t> bytes;
    std::size_t g = 0;
    for (const auto& [codePoint, glyph] : face.glyphs) {
      const std::size_t at = put.glyphs + (g * 8);
      PutLe16(image, at, glyph.advance);
      PutLe16(image, at + 2, static_cast<std::uint32_t>(glyph.bytes.size()));
      PutLe32(image, at + 4, static_cast<std::uint32_t>(bytes.size()));
      bytes.insert(bytes.end(), glyph.bytes.begin(), glyph.bytes.end());
      ++g;
    }
    put.outlines = image.size();
    put.outlineBytes = bytes.size();
    image.insert(image.end(), bytes.begin(), bytes.end());
    image[put.record] = face.role;
    image[put.record + 1] = face.style;
    PutLe16(image, put.record + 2, face.units);
    PutLe16(image, put.record + 4, static_cast<std::uint16_t>(face.ascent));
    PutLe16(image, put.record + 6, static_cast<std::uint16_t>(face.descent));
    PutLe16(image, put.record + 8, face.capHeight);
    PutLe16(image, put.record + 10, face.xHeight);
    PutLe32(image, put.record + 12, static_cast<std::uint32_t>(put.rangeCount));
    PutLe32(image, put.record + 16, static_cast<std::uint32_t>(put.ranges));
    PutLe32(image, put.record + 20, static_cast<std::uint32_t>(put.glyphCount));
    PutLe32(image, put.record + 24, static_cast<std::uint32_t>(put.glyphs));
    PutLe32(image, put.record + 28, static_cast<std::uint32_t>(put.outlines));
    PutLe32(image, put.record + 32, static_cast<std::uint32_t>(put.outlineBytes));
    if (places != nullptr) {
      places->push_back(put);
    }
  }
  PutLe32(image, 8, static_cast<std::uint32_t>(image.size()));
  return image;
}

}  // namespace bn::test
