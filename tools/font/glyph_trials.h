#pragma once

#include <cstdint>
#include <span>

#include "font/render_check.h"

// The glyph trials draw sets of glyphs that the render check
// (font/render_check.h) does not draw, such as Latin characters beyond ASCII,
// glyphs from across the font, or every glyph.
//
// A trial draws its set one glyph at a time (DrawGlyph()) and in batches
// (GlyphBatch). For each way it reports the time per glyph and per step, the
// cache misses, and a checksum that does not depend on the order of the glyphs.
//
// docs/render-check.md describes the sets and how to run them.

namespace bn::font_tool {

struct GlyphTrials {
  bool sets = false;       // ASCII characters, and as many Latin characters beyond them.
  bool spread = false;     // Glyphs at even steps through the font.
  bool allGlyphs = false;  // Every glyph of the font.
  bool profile = false;    // Samples the processor while drawing ASCII at the first size.
  // With allGlyphs, lists the metrics and a checksum of each glyph at the first
  // size. Compare two machines' lists to find the glyphs that differ.
  bool list = false;
  // Leaves glyphs that belong to no script unhinted, like a FreeType built
  // without its CJK hinter. FreeType otherwise hints them as CJK glyphs.
  bool plainFallback = false;
  // The most bytes that FreeType may hold, or 0 for no limit. The trials refuse
  // requests beyond it, and FreeType then fails to draw the glyph.
  std::size_t mostMemory = 0;
};

// Runs `trials` on `font` at each of `sizes`, with `passes` passes over each
// set. Returns false if FreeType cannot open the font.
bool RunGlyphTrials(const RenderCheckHost& host, const RenderCheckFont& font, std::span<const std::uint16_t> sizes,
                    int passes, const GlyphTrials& trials) noexcept;

}  // namespace bn::font_tool
