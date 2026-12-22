#pragma once

#include <cstdint>
#include <span>

#include "font/render_check.h"

// Trials of drawing glyphs that the render check (font/render_check.h) does
// not make: sets of glyphs other than the printable ASCII characters, and a
// profile.
//
// For a font at a size, a trial draws a set of glyphs one at a time
// (DrawGlyph()) and in batches of 12
// (GlyphBatch), and reports for each the time a glyph takes, how it divides
// among the steps, how often the processor went to flash for code and for
// data, and a checksum of the pictures that does not depend on their order.
// The sets:
//
//   - the printable ASCII characters, in order and shuffled;
//   - as many Latin characters beyond ASCII, in order and shuffled;
//   - as many glyphs taken at even steps through the whole font, in order
//     and shuffled, so that their data lies far apart in the file;
//   - every glyph of the font.
//
// With a profile, it also draws the ASCII characters several times each way
// while the host samples what the processor runs.

namespace bn::font_tool {

struct GlyphTrials {
  bool sets = false;       // The ASCII characters and the Latin characters beyond them.
  bool spread = false;     // The glyphs at even steps through the font.
  bool allGlyphs = false;  // Every glyph of the font.
  bool profile = false;    // A profile of the ASCII characters, at the first size.
  // With allGlyphs, a line for every four glyphs at the first size: each
  // glyph's number, advance, width, height, left, top and how far its sides
  // moved, and a checksum of its pixels. For finding the glyphs that two
  // machines draw differently.
  bool list = false;
  // Leaves the glyphs that the hinter assigns to no script unhinted, as a
  // build of FreeType without its CJK hinter does. FreeType otherwise hints
  // them as CJK glyphs.
  bool plainFallback = false;
  // The most memory that FreeType may hold, in bytes; 0 for no limit. Past
  // it FreeType is refused memory, and the glyph it is drawing fails.
  std::size_t mostMemory = 0;
};

// Runs `trials` on `font` at each of `sizes`, with `passes` passes over each
// set. Returns false if FreeType could not open the font.
bool RunGlyphTrials(const RenderCheckHost& host, const RenderCheckFont& font, std::span<const std::uint16_t> sizes,
                    int passes, const GlyphTrials& trials) noexcept;

}  // namespace bn::font_tool
