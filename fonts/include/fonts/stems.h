#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "fonts/glyph_buffer.h"

// Aligns a glyph's vertical stems with the pixel grid before FreeType
// rasterizes it. FreeType's light hinting aligns an outline only vertically.
// Without this step, a stem could be two full columns of ink in one letter, and
// a full column between two partial columns in the next. A panel that shows one
// bit for each pixel would then draw the same stem two pixels wide in one
// letter and three in another.
//
// LineUpStems() moves each stem so that its left edge is on a pixel boundary,
// and keeps its width. It chooses the moves so that the space between the stems
// of a letter stays within half a pixel of the font's. Stems of the same width
// then look the same in every letter of a face.
//
// The advance width does not change. LineUpStems() returns how far each side of
// the glyph moved. layout::FaceMeasure corrects the pen's step between two
// letters for these moves (layout/face_measure.h). The spacing then equals the
// font's to the nearest pixel.
//
// A stem is a straight vertical part of the outline, at least a sixth of an em
// high, with ink at most a sixth of an em wide beside it. Round and slanted
// strokes are not stems. LineUpStems() does not move a glyph without a stem.
// All arithmetic is in whole 64ths of a pixel, so that every compiler produces
// the same bitmaps.

namespace bn::fonts {

// The kind of a point in an outline: on the outline, or a control point of a
// quadratic (TrueType) or a cubic curve.
enum class PointKind : std::uint8_t { kOn, kQuadratic, kCubic };

struct OutlinePoint {
  std::int32_t x = 0;  // In 64ths of a pixel, y up.
  std::int32_t y = 0;
  PointKind kind = PointKind::kOn;
};

// The limits of a side's move, in 64ths of a pixel. A signed byte stores the
// move.
inline constexpr std::int32_t kLeastSideMove = -128;
inline constexpr std::int32_t kMostSideMove = 127;

// The largest coordinate, positive or negative, that LineUpStems() accepts, in
// 64ths of a pixel. Within it, 32-bit arithmetic is exact.
inline constexpr std::int32_t kMostStemCoordinate = 1048576;

struct StemsLinedUp {
  bool overflowed = false;  // Whether StemWork was too small. If so, no point moved.
  std::size_t stems = 0;    // The number of stems. Overlapping stems count as one.
  bool moved = false;       // Whether any point moved.
  // The moves of the points left of the first stem and right of the last, in
  // 64ths of a pixel, or 0 without stems.
  std::int8_t left = 0;
  std::int8_t right = 0;
};

// The working memory of LineUpStems(). Reuse one for any number of glyphs.
struct StemWork {
  // A straight vertical edge of the outline.
  struct Edge {
    std::int32_t x = 0;
    std::int32_t bottom = 0;
    std::int32_t top = 0;
    bool up = false;  // The direction of the outline along it.
  };
  struct Stem {
    std::int32_t left = 0;
    std::int32_t right = 0;
    std::int32_t move = 0;
  };
  GlyphBuffer<Edge> edges;
  GlyphBuffer<std::int32_t> crossings;
  GlyphBuffer<Stem> stems;
  GlyphBuffer<Stem> merged;
  GlyphBuffer<std::int32_t> moves;
};

// Aligns the stems of an outline at `size` pixels per em. `contourEnds` lists
// the last point of each contour, and `advance` is the advance width in 64ths
// of a pixel. Moves no point, and returns no stems, in each of these cases: the
// contours do not match the points, a coordinate exceeds kMostStemCoordinate, a
// side would move further than its limit, or the glyph would extend over its
// neighbors.
StemsLinedUp LineUpStems(std::span<OutlinePoint> points, std::span<const std::uint16_t> contourEnds, std::uint16_t size,
                         std::int32_t advance, StemWork& work);

}  // namespace bn::fonts
