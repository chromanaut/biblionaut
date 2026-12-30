#pragma once

#include <ft2build.h>  // IWYU pragma: keep (it defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <cstddef>
#include <cstdint>
#include <vector>

#include "font/glyph_buffer.h"
#include "font/stems.h"

// Draws one glyph of a font file as a fonts image holds it: FreeType's light
// hinting, which fits the outline to the pixel grid vertically, then the stem
// alignment, which fits it horizontally (font/stems.h), then FreeType's
// rasterizer, and the reduction of its 256 grays to the image's four levels
// of ink.
//
// The font builder draws every glyph of an image with this (font/build.h),
// and the render check draws glyphs with it on a device
// (font/render_check.h), so the two produce the same pictures from the same
// font wherever FreeType computes the same outline.

namespace bn::font_tool {

struct StemWork;

// One glyph, drawn.
struct Picture {
  std::uint16_t advance = 0;  // The outline's advance width, in quarters of a pixel.
  std::uint8_t width = 0;
  std::uint8_t height = 0;
  std::int8_t left = 0;
  std::int8_t top = 0;
  GlyphBuffer<std::uint8_t> bytes;  // Two bits for each pixel, as draw/font.h packs them.
  bool stemsLinedUp = false;        // Whether its outline had stems, aligned with the pixel grid (font/stems.h).
  std::int8_t leftMoved = 0;        // How far that moved its sides, in 64ths of a pixel.
  std::int8_t rightMoved = 0;
};

enum class DrawStatus : std::uint8_t {
  kDrawn,
  kNotLoaded,    // FreeType could not load the glyph.
  kNotRendered,  // FreeType could not render it.
  kNotGray,      // FreeType did not render it in grays, as for a bitmap font.
  kTooLarge,     // The picture or the working data exceeds its limit.
};

// How long the steps of drawing took, added up over the glyphs drawn with
// one of these, in the units of its clock.
struct DrawTimes {
  std::uint64_t (*now)() noexcept = nullptr;
  std::uint64_t hinting = 0;    // FreeType loading the glyph with light hinting.
  std::uint64_t stems = 0;      // The stem alignment.
  std::uint64_t rendering = 0;  // FreeType's rasterizer.
  std::uint64_t levels = 0;     // Reducing the grays to four levels.
};

// A checksum of a glyph's measurements and its picture, which is the same
// wherever the picture is.
[[nodiscard]] std::uint32_t ChecksumOf(const Picture& picture) noexcept;

// Whether `face` is an italic. The builder does not align an italic's stems.
[[nodiscard]] bool IsItalic(FT_Face face) noexcept;

// The working memory of DrawGlyph(). One of these serves any number of
// glyphs, one at a time, and grows to what the largest of them needs.
struct GlyphWork {
  // Storage retained across glyphs for the outline and stem alignment.
  std::size_t Bytes() const noexcept;
  GlyphBuffer<OutlinePoint> points;
  StemWork stems;
};

// Without light hinting both paths leave the entire outline unchanged.
// This also bypasses the fixed stem buffers for intricate symbols.
// Apply the same hinting and stem alignment as DrawGlyph, stopping before
// rasterization. Compute the bounds from the aligned outline, including
// the top that gives the face its x-height. The picture holds no pixels.
// If requested, time just the hinted load and stem alignment.
DrawStatus MeasureGlyph(FT_Face face, FT_UInt index, bool lineUpStems, Picture& picture, GlyphWork& work,
                        DrawTimes* times = nullptr, bool lightHint = true);

// Rasterizes glyph `index` of `face`, whose size is already set, first
// aligning its stems with the pixel grid if `lineUpStems`. `picture` may be
// one that held another glyph: a glyph that is drawn replaces all of it. Adds
// the time of each step to `times`, if there is one.
DrawStatus DrawGlyph(FT_Face face, FT_UInt index, bool lineUpStems, Picture& picture, GlyphWork& work,
                     DrawTimes* times = nullptr, bool lightHint = true);

// Draws several glyphs a step at a time: hints them all, then aligns the
// stems of them all, then rasterizes them all. The pictures are those that
// DrawGlyph() draws.
//
// A small processor keeps only a little code at hand (the cache of an
// ESP32-C3 holds 16 KB), and fetches the rest from flash each time it runs.
// DrawGlyph() runs FreeType's loader and hinter, the stem alignment and the
// rasterizer in turn for every glyph, so each pushes the others out. A batch
// runs each of them over all its glyphs before the next. The cost is the
// memory for the outlines of a batch, which Bytes() reports.
//
// Use: Clear(), Hint() for each glyph, LineUpStems() once, then Render() for
// each glyph, by the number of its Hint() call.
class GlyphBatch {
 public:
  void Clear() noexcept;
  // Loads glyph `index` of `face`, whose size is set, with light hinting,
  // and keeps its outline.
  void Hint(FT_Face face, FT_UInt index);
  // Aligns the stems of every kept outline (font/stems.h).
  void LineUpStems(GlyphWork& work);
  // Rasterizes kept outline `at` into `picture`. Adds the time of the
  // rasterizer and of the reduction to four levels to `times`, if there is
  // one.
  DrawStatus Render(FT_Library library, std::size_t at, Picture& picture, DrawTimes* times = nullptr);

  [[nodiscard]] std::size_t Size() const noexcept { return kept_.size(); }
  // The memory that the batch holds for outlines and for one glyph's grays.
  [[nodiscard]] std::size_t Bytes() const noexcept;

 private:
  struct Kept {
    bool loaded = false;
    bool tooLarge = false;  // The outline or its stems exceed the working memory.
    bool outline = false;
    bool fixedWidth = false;
    bool stemsLinedUp = false;
    std::int8_t leftMoved = 0;
    std::int8_t rightMoved = 0;
    std::uint16_t size = 0;  // Pixels per em.
    std::uint16_t points = 0;
    std::uint16_t contours = 0;
    int flags = 0;     // The outline's, as FreeType set them.
    long advance = 0;  // The outline's advance width, in 16.16 pixels.
    std::size_t firstPoint = 0;
    std::size_t firstContour = 0;
  };
  FT_Outline OutlineOf(const Kept& kept) noexcept;

  std::vector<Kept> kept_;
  std::vector<FT_Vector> points_;
  std::vector<unsigned char> tags_;
  std::vector<std::uint16_t> contours_;
  std::vector<unsigned char> grays_;
};

}  // namespace bn::font_tool
