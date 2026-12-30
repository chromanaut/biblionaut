#include "font/glyph.h"

#include <ft2build.h>  // IWYU pragma: keep (it defines FT_FREETYPE_H and the names like it)
#include FT_FREETYPE_H
#include FT_OUTLINE_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/checksum.h"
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
// for a font whose letters all have one width. Returns false if the outline
// or stem buffers are too small.
bool LineUpOutline(FT_GlyphSlot slot, Picture& picture, GlyphWork& work) {
  const FT_Outline& outline = slot->outline;
  if (slot->format != FT_GLYPH_FORMAT_OUTLINE || outline.n_points == 0 || outline.n_contours == 0) {
    return true;
  }
  if (!work.points.Resize(static_cast<std::size_t>(outline.n_points))) {
    return false;
  }
  const auto points = work.points.Items();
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
  picture.stemsLinedUp = lined.stems > 0;
  return !lined.overflowed;
}

// Reads the clock of `times`, if there is one.
std::uint64_t Now(const DrawTimes* times) noexcept {
  return times != nullptr && times->now != nullptr ? times->now() : 0;
}

std::uint16_t Quarters(long advance) {
  // The advance width, from 16.16 pixels to quarters of a pixel.
  const double quarters = std::round(static_cast<double>(advance) * 4.0 / 65536.0);
  return static_cast<std::uint16_t>(std::clamp(quarters, 0.0, 65535.0));
}

// Fills in a picture from a glyph's grays, `pitch` bytes to a row, top row
// first, and its measurements. `advance` is the outline's advance width in
// 16.16 pixels.
bool Pack(const unsigned char* grays, unsigned width, unsigned rows, int pitch, int left, int top, long advance,
          Picture& picture) {
  picture.advance = Quarters(advance);
  picture.width = static_cast<std::uint8_t>(width);
  picture.height = static_cast<std::uint8_t>(rows);
  picture.left = static_cast<std::int8_t>(left);
  picture.top = static_cast<std::int8_t>(top);
  if (!picture.bytes.Resize(draw::PictureBytes(picture.width, picture.height))) {
    return false;
  }
  const auto pixels = picture.bytes.Items();
  std::ranges::fill(pixels, std::uint8_t{0});
  for (unsigned y = 0; y < rows; ++y) {
    for (unsigned x = 0; x < width; ++x) {
      const unsigned gray = grays[(static_cast<std::ptrdiff_t>(y) * pitch) + x];
      const unsigned ink = ((gray * 3) + 127) / 255;
      const std::size_t bit = ((static_cast<std::size_t>(y) * width) + x) * 2;
      pixels[bit / 8] = static_cast<std::uint8_t>(pixels[bit / 8] | (ink << (6 - (bit % 8))));
    }
  }
  return true;
}

// The pixel that a coordinate in 64ths of a pixel lies in.
long PixelFloor(long x) noexcept { return (x / 64) - (x % 64 < 0 ? 1 : 0); }

// What a glyph's record holds in a signed byte.
constexpr int kLeastByte = -128;
constexpr int kMostByte = 127;

struct PixelBox {
  long left;
  long top;
  long width;
  long rows;

  bool Fits() const noexcept {
    return width <= 255 && rows <= 255 && left >= kLeastByte && left <= kMostByte && top >= kLeastByte &&
           top <= kMostByte;
  }
};

// Use the same outward rounding for layout and batched rendering.
PixelBox Bounds(const FT_Outline& outline) {
  FT_BBox box{};
  FT_Outline_Get_CBox(&outline, &box);
  const long left = PixelFloor(box.xMin);
  const long bottom = PixelFloor(box.yMin);
  const long right = PixelFloor(box.xMax + 63);
  const long top = PixelFloor(box.yMax + 63);
  return {left, top, right - left, top - bottom};
}

}  // namespace

std::uint32_t ChecksumOf(const Picture& picture) noexcept {
  const std::array<std::uint8_t, 8> measurements{static_cast<std::uint8_t>(picture.advance & 0xFFU),
                                                 static_cast<std::uint8_t>(picture.advance >> 8U),
                                                 picture.width,
                                                 picture.height,
                                                 static_cast<std::uint8_t>(picture.left),
                                                 static_cast<std::uint8_t>(picture.top),
                                                 static_cast<std::uint8_t>(picture.leftMoved),
                                                 static_cast<std::uint8_t>(picture.rightMoved)};
  return core::Crc32(picture.bytes, core::Crc32(measurements));
}

bool IsItalic(FT_Face face) noexcept {
  return (static_cast<unsigned long>(face->style_flags) & static_cast<unsigned long>(FT_STYLE_FLAG_ITALIC)) != 0;
}

DrawStatus MeasureGlyph(FT_Face face, FT_UInt index, bool lineUpStems, Picture& picture, GlyphWork& work,
                        DrawTimes* times, bool lightHint) {
  const auto start = Now(times);
  if (FT_Load_Glyph(face, index, lightHint ? FT_LOAD_TARGET_LIGHT : FT_LOAD_NO_HINTING) != 0) {
    return DrawStatus::kNotLoaded;
  }
  const auto hinted = Now(times);
  const auto slot = face->glyph;
  if (slot->format != FT_GLYPH_FORMAT_OUTLINE) {
    return DrawStatus::kNotGray;
  }
  picture.bytes.Clear();
  picture.leftMoved = 0;
  picture.rightMoved = 0;
  picture.stemsLinedUp = false;
  if (lightHint && lineUpStems && !LineUpOutline(slot, picture, work)) {
    return DrawStatus::kTooLarge;
  }
  if (times) {
    times->hinting += hinted - start;
    times->stems += Now(times) - hinted;
  }
  picture.advance = Quarters(slot->linearHoriAdvance);
  const auto box = Bounds(slot->outline);
  if (!box.Fits()) {
    return DrawStatus::kTooLarge;
  }
  picture.width = static_cast<std::uint8_t>(box.width);
  picture.height = static_cast<std::uint8_t>(box.rows);
  picture.left = static_cast<std::int8_t>(box.left);
  picture.top = static_cast<std::int8_t>(box.top);
  return DrawStatus::kDrawn;
}

DrawStatus DrawGlyph(FT_Face face, FT_UInt index, bool lineUpStems, Picture& picture, GlyphWork& work, DrawTimes* times,
                     bool lightHint) {
  const std::uint64_t start = Now(times);
  if (FT_Load_Glyph(face, index, lightHint ? FT_LOAD_TARGET_LIGHT : FT_LOAD_NO_HINTING) != 0) {
    return DrawStatus::kNotLoaded;
  }
  const std::uint64_t hinted = Now(times);
  // A reused picture may follow a glyph with stems, even for a space.
  picture.leftMoved = 0;
  picture.rightMoved = 0;
  picture.stemsLinedUp = false;
  if (lightHint && lineUpStems && !LineUpOutline(face->glyph, picture, work)) {
    return DrawStatus::kTooLarge;
  }
  const std::uint64_t linedUp = Now(times);
  if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_LIGHT) != 0) {
    return DrawStatus::kNotRendered;
  }
  const std::uint64_t rendered = Now(times);
  const FT_GlyphSlotRec* slot = face->glyph;
  const FT_Bitmap& bitmap = slot->bitmap;
  if (bitmap.width > 0 && bitmap.pixel_mode != FT_PIXEL_MODE_GRAY) {
    return DrawStatus::kNotGray;
  }
  if (bitmap.width > 255 || bitmap.rows > 255 || slot->bitmap_left < kLeastByte || slot->bitmap_left > kMostByte ||
      slot->bitmap_top < kLeastByte || slot->bitmap_top > kMostByte) {
    return DrawStatus::kTooLarge;
  }
  if (!Pack(bitmap.buffer, bitmap.width, bitmap.rows, bitmap.pitch, slot->bitmap_left, slot->bitmap_top,
            slot->linearHoriAdvance, picture)) {
    return DrawStatus::kTooLarge;
  }
  if (times != nullptr) {
    times->hinting += hinted - start;
    times->stems += linedUp - hinted;
    times->rendering += rendered - linedUp;
    times->levels += Now(times) - rendered;
  }
  return DrawStatus::kDrawn;
}

std::size_t GlyphWork::Bytes() const noexcept {
  return points.Capacity() * sizeof(OutlinePoint) + stems.edges.Capacity() * sizeof(StemWork::Edge) +
         (stems.stems.Capacity() + stems.merged.Capacity()) * sizeof(StemWork::Stem) +
         (stems.crossings.Capacity() + stems.moves.Capacity()) * sizeof(std::int32_t);
}

void GlyphBatch::Clear() noexcept {
  kept_.clear();
  points_.clear();
  tags_.clear();
  contours_.clear();
}

void GlyphBatch::Hint(FT_Face face, FT_UInt index) {
  Kept kept;
  kept.firstPoint = points_.size();
  kept.firstContour = contours_.size();
  if (FT_Load_Glyph(face, index, FT_LOAD_TARGET_LIGHT) == 0) {
    const FT_GlyphSlotRec* slot = face->glyph;
    kept.loaded = true;
    kept.outline = slot->format == FT_GLYPH_FORMAT_OUTLINE;
    kept.fixedWidth = FT_IS_FIXED_WIDTH(face);
    kept.size = static_cast<std::uint16_t>(face->size->metrics.x_ppem);
    kept.advance = slot->linearHoriAdvance;
    if (kept.outline) {
      const FT_Outline& outline = slot->outline;
      kept.points = static_cast<std::uint16_t>(outline.n_points);
      kept.contours = static_cast<std::uint16_t>(outline.n_contours);
      kept.flags = outline.flags;
      points_.insert(points_.end(), outline.points, outline.points + outline.n_points);
      tags_.insert(tags_.end(), outline.tags, outline.tags + outline.n_points);
      contours_.insert(contours_.end(), outline.contours, outline.contours + outline.n_contours);
    }
  }
  kept_.push_back(kept);
}

void GlyphBatch::LineUpStems(GlyphWork& work) {
  for (Kept& kept : kept_) {
    if (!kept.loaded || !kept.outline || kept.points == 0 || kept.contours == 0) {
      continue;
    }
    if (!work.points.Resize(kept.points)) {
      kept.tooLarge = true;
      continue;
    }
    const auto points = work.points.Items();
    for (std::size_t i = 0; i < points.size(); ++i) {
      const FT_Vector& from = points_[kept.firstPoint + i];
      points[i] = OutlinePoint{.x = static_cast<std::int32_t>(from.x),
                               .y = static_cast<std::int32_t>(from.y),
                               .kind = KindOf(tags_[kept.firstPoint + i])};
    }
    const std::span<const std::uint16_t> ends(contours_.data() + kept.firstContour, kept.contours);
    const StemsLinedUp lined =
        font_tool::LineUpStems(points, ends, kept.size, static_cast<std::int32_t>(kept.advance / 1024), work.stems);
    if (lined.overflowed) {
      kept.tooLarge = true;
      continue;
    }
    if (lined.moved) {
      for (std::size_t i = 0; i < points.size(); ++i) {
        points_[kept.firstPoint + i].x = points[i].x;
      }
    }
    if (!kept.fixedWidth) {
      kept.leftMoved = lined.left;
      kept.rightMoved = lined.right;
    }
    kept.stemsLinedUp = lined.stems > 0;
  }
}

FT_Outline GlyphBatch::OutlineOf(const Kept& kept) noexcept {
  FT_Outline outline{};
  outline.n_points = kept.points;
  outline.n_contours = kept.contours;
  outline.points = points_.data() + kept.firstPoint;
  outline.tags = tags_.data() + kept.firstPoint;
  outline.contours = contours_.data() + kept.firstContour;
  outline.flags = kept.flags;
  return outline;
}

DrawStatus GlyphBatch::Render(FT_Library library, std::size_t at, Picture& picture, DrawTimes* times) {
  const Kept& kept = kept_[at];
  if (!kept.loaded) {
    return DrawStatus::kNotLoaded;
  }
  if (!kept.outline) {
    return DrawStatus::kNotGray;
  }
  if (kept.tooLarge) {
    return DrawStatus::kTooLarge;
  }
  const std::uint64_t start = Now(times);
  // The picture spans the pixels that the outline touches, as FreeType's own
  // rendering of a glyph has it.
  FT_Outline outline = OutlineOf(kept);
  const auto box = Bounds(outline);
  if (!box.Fits()) {
    return DrawStatus::kTooLarge;
  }
  const auto& [left, top, width, rows] = box;
  const long bottom = top - rows;
  grays_.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(rows), 0);
  if (width > 0 && rows > 0) {
    FT_Outline_Translate(&outline, -left * 64, -bottom * 64);
    FT_Bitmap bitmap{};
    bitmap.rows = static_cast<unsigned>(rows);
    bitmap.width = static_cast<unsigned>(width);
    bitmap.pitch = static_cast<int>(width);
    bitmap.buffer = grays_.data();
    bitmap.num_grays = 256;
    bitmap.pixel_mode = FT_PIXEL_MODE_GRAY;
    if (FT_Outline_Get_Bitmap(library, &outline, &bitmap) != 0) {
      return DrawStatus::kNotRendered;
    }
  }
  const std::uint64_t rendered = Now(times);
  picture.stemsLinedUp = kept.stemsLinedUp;
  picture.leftMoved = kept.leftMoved;
  picture.rightMoved = kept.rightMoved;
  if (!Pack(grays_.data(), static_cast<unsigned>(width), static_cast<unsigned>(rows), static_cast<int>(width),
            static_cast<int>(left), static_cast<int>(top), kept.advance, picture)) {
    return DrawStatus::kTooLarge;
  }
  if (times != nullptr) {
    times->rendering += rendered - start;
    times->levels += Now(times) - rendered;
  }
  return DrawStatus::kDrawn;
}

std::size_t GlyphBatch::Bytes() const noexcept {
  return (kept_.capacity() * sizeof(Kept)) + (points_.capacity() * sizeof(FT_Vector)) + tags_.capacity() +
         (contours_.capacity() * sizeof(std::uint16_t)) + grays_.capacity();
}

}  // namespace bn::font_tool
