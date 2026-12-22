#include "font/glyph.h"

#include <ft2build.h>  // IWYU pragma: keep (it defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>

#include "draw/font.h"
#include "font/stems.h"

namespace bn::font_tool {

namespace {

PointKind KindOf(unsigned char tag) {
  switch (FT_CURVE_TAG(tag)) {
    case FT_CURVE_TAG_CONIC:
      return PointKind::kQuadratic;
    case FT_CURVE_TAG_CUBIC:
      return PointKind::kCubic;
    default:
      return PointKind::kOn;
  }
}

// Aligns the vertical stems of the outline that FreeType has loaded into
// `slot` (font/stems.h). Records in `picture` how far its sides moved, except
// for a font whose letters all have one width. Returns true if the outline
// has any stems.
bool LineUpOutline(FT_GlyphSlot slot, Picture& picture, GlyphWork& work) {
  const FT_Outline& outline = slot->outline;
  if (slot->format != FT_GLYPH_FORMAT_OUTLINE || outline.n_points == 0 || outline.n_contours == 0) {
    return false;
  }
  std::vector<OutlinePoint>& points = work.points;
  points.resize(outline.n_points);
  for (std::size_t i = 0; i < points.size(); ++i) {
    points[i] = OutlinePoint{.x = static_cast<std::int32_t>(outline.points[i].x),
                             .y = static_cast<std::int32_t>(outline.points[i].y),
                             .kind = KindOf(outline.tags[i])};
  }
  // The advance width, converted from 16.16 pixels to 64ths of a pixel.
  const StemsLinedUp lined = LineUpStems(points, std::span<const std::uint16_t>(outline.contours, outline.n_contours),
                                         static_cast<std::uint16_t>(slot->face->size->metrics.x_ppem),
                                         static_cast<std::int32_t>(slot->linearHoriAdvance / 1024), work.stems);
  if (lined.moved) {
    for (std::size_t i = 0; i < points.size(); ++i) {
      outline.points[i].x = points[i].x;
    }
  }
  // A font whose letters all have one width keeps that width, each letter
  // the same whole number of pixels after the one before, so that its
  // columns line up. So its glyphs record no side moves for the pen step.
  if (!FT_IS_FIXED_WIDTH(slot->face)) {
    picture.leftMoved = lined.left;
    picture.rightMoved = lined.right;
  }
  return lined.stems > 0;
}

}  // namespace

DrawStatus DrawGlyph(FT_Face face, FT_UInt index, bool lineUpStems, Picture& picture, GlyphWork& work) {
  if (FT_Load_Glyph(face, index, FT_LOAD_TARGET_LIGHT) != 0) {
    return DrawStatus::kNotLoaded;
  }
  picture.stemsLinedUp = lineUpStems && LineUpOutline(face->glyph, picture, work);
  if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_LIGHT) != 0) {
    return DrawStatus::kNotRendered;
  }
  const FT_GlyphSlotRec* slot = face->glyph;
  const FT_Bitmap& bitmap = slot->bitmap;
  if (bitmap.width > 0 && bitmap.pixel_mode != FT_PIXEL_MODE_GRAY) {
    return DrawStatus::kNotGray;
  }
  // What a record's signed byte holds.
  constexpr int kLeast = -128;
  constexpr int kMost = 127;
  if (bitmap.width > 255 || bitmap.rows > 255 || slot->bitmap_left < kLeast || slot->bitmap_left > kMost ||
      slot->bitmap_top < kLeast || slot->bitmap_top > kMost) {
    return DrawStatus::kTooLarge;
  }
  // The outline's advance width, from 16.16 pixels to quarters of a pixel.
  const double quarters = std::round(static_cast<double>(slot->linearHoriAdvance) * 4.0 / 65536.0);
  picture.advance = static_cast<std::uint16_t>(std::clamp(quarters, 0.0, 65535.0));
  picture.width = static_cast<std::uint8_t>(bitmap.width);
  picture.height = static_cast<std::uint8_t>(bitmap.rows);
  picture.left = static_cast<std::int8_t>(slot->bitmap_left);
  picture.top = static_cast<std::int8_t>(slot->bitmap_top);
  picture.bytes.assign(draw::PictureBytes(picture.width, picture.height), 0);
  for (unsigned y = 0; y < bitmap.rows; ++y) {
    for (unsigned x = 0; x < bitmap.width; ++x) {
      const unsigned gray = bitmap.buffer[(static_cast<std::ptrdiff_t>(y) * bitmap.pitch) + x];
      const unsigned ink = ((gray * 3) + 127) / 255;
      const std::size_t bit = ((static_cast<std::size_t>(y) * bitmap.width) + x) * 2;
      picture.bytes[bit / 8] = static_cast<std::uint8_t>(picture.bytes[bit / 8] | (ink << (6 - (bit % 8))));
    }
  }
  return DrawStatus::kDrawn;
}

}  // namespace bn::font_tool
