#pragma once

#include <ft2build.h>  // IWYU pragma: keep (it defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <cstddef>
#include <cstdint>
#include <vector>

#include "fonts/glyph_buffer.h"
#include "fonts/stems.h"

// Draws one glyph of a font file as a two-bit bitmap (draw/font.h). First,
// FreeType's light hinting fits the outline to the pixel grid vertically, and
// LineUpStems() (fonts/stems.h) aligns its stems horizontally. FreeType then
// rasterizes the outline, and this code reduces the 256 grays to four levels of
// ink.
//
// The font builder, the book viewer, and the render check all draw with this
// code, so they produce the same bitmaps from the same outline.

namespace bn::fonts {

struct StemWork;

// The measurements and the bitmap of a glyph, with the meanings that
// draw::Glyph gives them.
struct Picture {
  std::uint16_t advance = 0;  // The outline's advance width, in quarters of a pixel.
  std::uint8_t width = 0;
  std::uint8_t height = 0;
  std::int8_t left = 0;
  std::int8_t top = 0;
  GlyphBuffer<std::uint8_t> bytes;  // The bitmap, as draw/font.h packs it.
  bool stemsLinedUp = false;        // Whether LineUpStems() aligned any stems.
  std::int8_t leftMoved = 0;        // The moves of its sides, in 64ths of a pixel.
  std::int8_t rightMoved = 0;
};

enum class DrawStatus : std::uint8_t {
  kDrawn,
  kNotLoaded,    // FreeType could not load the glyph.
  kNotRendered,  // FreeType could not rasterize it.
  kNotGray,      // The glyph has no outline, or FreeType did not draw it in grays.
  kTooLarge,     // The bitmap or the working data exceeds its limit.
};

// The total time of each step for all glyphs, in the units of `now`. If `now`
// is null, the functions below do not measure times.
struct DrawTimes {
  std::uint64_t (*now)() noexcept = nullptr;
  std::uint64_t hinting = 0;    // Loading and hinting in FreeType.
  std::uint64_t stems = 0;      // The stem alignment.
  std::uint64_t rendering = 0;  // FreeType's rasterizer.
  std::uint64_t levels = 0;     // Reducing the grays to four levels.
};

// Returns a checksum of a glyph's measurements and its bitmap.
[[nodiscard]] std::uint32_t ChecksumOf(const Picture& picture) noexcept;

// Returns whether `face` is an italic. Callers do not align an italic's stems.
[[nodiscard]] bool IsItalic(FT_Face face) noexcept;

// The working memory of DrawGlyph(). Reuse one for any number of glyphs. It
// grows to the size that the largest glyph needs, or has the fixed sizes that
// OutlineBuffers (fonts/font_work.h) binds to it.
struct GlyphWork {
  // Returns the number of bytes that it has for the outline and the stem
  // alignment.
  std::size_t Bytes() const noexcept;
  GlyphBuffer<OutlinePoint> points;
  StemWork stems;
};

// Measures glyph `index` of `face` exactly as DrawGlyph() does, without a
// bitmap: loads it, aligns its stems, and computes its bounds. Adds the time of
// those steps to `times`.
DrawStatus MeasureGlyph(FT_Face face, FT_UInt index, bool lineUpStems, Picture& picture, GlyphWork& work,
                        DrawTimes* times = nullptr, bool lightHint = true);

// Draws glyph `index` of `face` into `picture`, and replaces what was there.
// The caller sets the size of `face` first. Aligns the stems if both
// `lineUpStems` and `lightHint` are true. Without `lightHint`, it draws the
// font's outline unchanged and does not use `work`, so an intricate symbol
// cannot exceed the limits of a fixed GlyphWork.
DrawStatus DrawGlyph(FT_Face face, FT_UInt index, bool lineUpStems, Picture& picture, GlyphWork& work,
                     DrawTimes* times = nullptr, bool lightHint = true);

// Draws several glyphs with the same results as DrawGlyph(), but finishes each
// step for all of them before it starts the next step. Call Clear(), then
// Hint() for each glyph, LineUpStems(), and Render() for each glyph by the
// number of its Hint() call.
//
// The ESP32-C3 runs code from flash through a cache of 16 KB. DrawGlyph() runs
// the hinter, the stem alignment, and the rasterizer for every glyph, so each
// step evicts the code of the others. A batch loads each step's code once. In
// exchange, it needs memory for all of the outlines (Bytes()).
class GlyphBatch {
 public:
  void Clear() noexcept;
  // Loads glyph `index` of `face` with light hinting, and keeps its outline.
  // The caller sets the size of `face` first.
  void Hint(FT_Face face, FT_UInt index);
  // Aligns the stems of every outline.
  void LineUpStems(GlyphWork& work);
  // Draws outline `at` into `picture`. Adds the time of the rasterizer and of
  // the reduction to four levels to `times`.
  DrawStatus Render(FT_Library library, std::size_t at, Picture& picture, DrawTimes* times = nullptr);

  [[nodiscard]] std::size_t Size() const noexcept { return kept_.size(); }
  // Returns the number of bytes that it has for the outlines and for one
  // glyph's grays.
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
    int flags = 0;     // FreeType's flags for the outline.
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

}  // namespace bn::fonts
