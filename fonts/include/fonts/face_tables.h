#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

#include "core/endian.h"
#include "draw/face_plan.h"
#include "draw/font.h"

namespace bn::fonts {

// The same layout records serve installed images and faces built in RAM.
struct FaceHeader {
  draw::FaceRole role = draw::FaceRole::kSerif;
  std::uint8_t style = 0;
  std::uint16_t size = 0;
  std::int16_t ascent = 0;
  std::int16_t descent = 0;
  std::uint16_t lineHeight = 0;
  std::uint16_t xHeight = 0;
  // Its lines, as the image has them (draw::FaceLines).
  std::int16_t underline = 0;
  std::uint16_t underlineThickness = 0;
  std::int16_t strikeout = 0;
  std::uint16_t strikeoutThickness = 0;
  bool kerned = false;
};
FaceHeader FaceMetrics(FT_Face face, draw::FaceId id, std::uint16_t size);

inline constexpr std::size_t kHeaderBytes = 16;
inline constexpr std::size_t kFaceBytes = 48;
inline constexpr std::size_t kRangeBytes = 12;
inline constexpr std::size_t kGlyphBytes = 12;
inline constexpr std::size_t kMovedGlyphBytes = 14;  // In a face whose records store its glyphs' moves.
inline constexpr std::size_t kLigatureBytes = 8;
inline constexpr std::size_t kLinesBytes = 8;
inline constexpr std::uint8_t kVersion = 2;

// Writes the low 16 bits of `value`, or all 32, at `at` in `out`.
inline void Put16(std::span<std::uint8_t> out, std::size_t at, std::uint32_t value) {
  core::StoreLe16(out, at, static_cast<std::uint16_t>(value));
}
inline void Put32(std::span<std::uint8_t> out, std::size_t at, std::uint32_t value) { core::StoreLe32(out, at, value); }

std::uint32_t LayoutChecksum(std::span<const std::uint8_t> image, std::size_t faces, std::size_t checksumAt);
void PutHeader(std::span<std::uint8_t> image, std::size_t faces, std::size_t outlines);

struct Range {
  std::uint32_t first;
  std::uint32_t count;
  std::uint32_t glyph;
};

// Only consecutive characters with consecutive glyphs can share a range.
void Ranges(std::size_t count, const auto& character, const auto& append) {
  Range run{};
  for (std::size_t i = 1; i < count; ++i) {
    const auto code = character(i);
    if (code == draw::FacePlan::kUnencoded) {
      continue;
    }
    if (run.count && run.first + run.count == code && run.glyph + run.count == i) {
      ++run.count;
    } else {
      if (run.count) {
        append(run);
      }
      run = {code, 1, static_cast<std::uint32_t>(i)};
    }
  }
  if (run.count) {
    append(run);
  }
}

// Both the offline writer and the runtime reader use this layout. Compute
// all offsets before writing so a short buffer leaves the old face intact.
struct FaceTables {
  std::span<Range> ranges;
  std::span<const draw::FacePlan::Ligature> ligatures;
  std::span<const std::uint8_t> firstOf;
  std::span<const std::uint8_t> secondOf;
  std::span<const std::byte> pairs;
  std::size_t firsts;
  std::size_t seconds;
};

struct FaceLayout {
  bool moves;
  std::size_t rangesAt;
  std::size_t glyphsAt;
  std::size_t kerningAt;
  std::size_t ligaturesAt;
  std::size_t picturesAt;

  FaceLayout(std::size_t start, const FaceTables& tables, const auto& glyphs)
      : moves(std::ranges::any_of(glyphs,
                                  [](const auto& glyph) { return glyph.leftMoved != 0 || glyph.rightMoved != 0; })),
        rangesAt(start),
        glyphsAt(start + tables.ranges.size() * kRangeBytes),
        kerningAt(glyphsAt + glyphs.size() * (moves ? kMovedGlyphBytes : kGlyphBytes)),
        ligaturesAt(kerningAt + tables.pairs.size()),
        picturesAt(ligaturesAt + tables.ligatures.size() * kLigatureBytes) {
    // A later paragraph may add an earlier character. Sort the ranges
    // without changing the glyph numbers.
    std::ranges::sort(tables.ranges, {}, &Range::first);
  }

  void Put(std::span<std::uint8_t> image, std::size_t record, std::size_t lines, const FaceHeader& built,
           const FaceTables& tables, const auto& glyphs, std::size_t blankBytes) const {
    Put16(image, lines, static_cast<std::uint16_t>(built.underline));
    Put16(image, lines + 2, built.underlineThickness);
    Put16(image, lines + 4, static_cast<std::uint16_t>(built.strikeout));
    Put16(image, lines + 6, built.strikeoutThickness);

    for (std::size_t i = 0; i < tables.ranges.size(); ++i) {
      const auto at = rangesAt + i * kRangeBytes;
      const auto& range = tables.ranges[i];
      Put32(image, at, range.first);
      Put32(image, at + 4, range.count);
      Put32(image, at + 8, range.glyph);
    }
    const bool kerned = built.kerned;
    std::size_t picture = 0;
    for (std::size_t g = 0; g < glyphs.size(); ++g) {
      const auto& drawn = glyphs[g];
      const auto at = glyphsAt + g * (moves ? kMovedGlyphBytes : kGlyphBytes);
      Put16(image, at, drawn.advance);
      image[at + 2] = drawn.width;
      image[at + 3] = drawn.height;
      image[at + 4] = static_cast<std::uint8_t>(drawn.left);
      image[at + 5] = static_cast<std::uint8_t>(drawn.top);
      image[at + 6] = kerned ? tables.firstOf[g] : 0;
      image[at + 7] = kerned ? tables.secondOf[g] : 0;
      Put32(image, at + 8, static_cast<std::uint32_t>(picture));
      if (moves) {
        image[at + 12] = static_cast<std::uint8_t>(drawn.leftMoved);
        image[at + 13] = static_cast<std::uint8_t>(drawn.rightMoved);
      }

      if constexpr (requires { drawn.bytes; }) {
        picture += drawn.bytes.size();
      }
    }
    if (!tables.pairs.empty()) {
      std::memcpy(image.data() + kerningAt, tables.pairs.data(), tables.pairs.size());
    }
    for (std::size_t i = 0; i < tables.ligatures.size(); ++i) {
      const auto& ligature = tables.ligatures[i];
      const auto at = ligaturesAt + i * kLigatureBytes;
      Put16(image, at, ligature.first);
      Put16(image, at + 2, ligature.second);
      Put16(image, at + 4, ligature.third);
      Put16(image, at + 6, ligature.glyph);
    }
    picture += blankBytes;
    image[record] = std::to_underlying(built.role);
    image[record + 1] = built.style;
    Put16(image, record + 2, built.size);
    Put16(image, record + 4, static_cast<std::uint16_t>(built.ascent));
    Put16(image, record + 6, static_cast<std::uint16_t>(built.descent));
    Put16(image, record + 8, built.lineHeight);
    Put16(image, record + 10, built.xHeight);
    Put32(image, record + 12, static_cast<std::uint32_t>(tables.ranges.size()));
    Put32(image, record + 16, static_cast<std::uint32_t>(rangesAt));
    Put32(image, record + 20, static_cast<std::uint32_t>(glyphs.size()));
    Put32(image, record + 24, static_cast<std::uint32_t>(glyphsAt));
    Put32(image, record + 28, static_cast<std::uint32_t>(picturesAt));
    Put32(image, record + 32, static_cast<std::uint32_t>(picture));
    if (kerned) {
      Put32(image, record + 36, static_cast<std::uint32_t>(kerningAt));
      image[record + 40] = static_cast<std::uint8_t>(tables.firsts);
      image[record + 41] = static_cast<std::uint8_t>(tables.seconds);
    }
    if (!tables.ligatures.empty()) {
      image[record + 42] = static_cast<std::uint8_t>(tables.ligatures.size());
      Put32(image, record + 44, static_cast<std::uint32_t>(ligaturesAt));
    }
    image[record + 43] = moves ? 1 : 0;
  }
};

}  // namespace bn::fonts
