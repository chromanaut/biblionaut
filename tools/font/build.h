#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "font/preset.h"
#include "fonts/face_tables.h"

// Builds a fonts image (draw/font.h) from the font files that a preset names.
// docs/fonts.md describes the image and the program that makes one, bn-font.
//
// For each face and each size, the builder draws the preset's characters with
// fonts::DrawGlyph() (fonts/glyph.h).
// - Glyph 0 is the font's own glyph for a character that the font lacks.
// - If the preset names several files for a fallback face, the metrics, glyph
//   0, the kerning, the ligatures, and the outlines come from the first. A
//   later file supplies only characters that the earlier files lack, and the
//   builder leaves those out of the kerning and the ligatures.
// - font/kerning.h and font/ligatures.h describe which parts of a font's
//   kerning and ligatures the builder reads. Ligature glyphs that no requested
//   character maps to come after the glyphs of all the characters.
// - Small capitals and old-style figures are separate characters
//   (font/small_capitals.h).
// - The underline and the strike-out come from the font's `post` and `OS/2`
//   tables, rounded to whole pixels and at least one pixel thick. If the font
//   gives no thickness for one of them, the face does not have that line.
// - A face of outlines uses the font's units, and the builder does not move its
//   points to the pixel grid. Only the serif, the sans, and the fallback can
//   have outlines.

namespace bn::font_tool {

// The contents of one face of the image.
struct BuiltFace : fonts::FaceHeader {
  std::size_t glyphs = 0;   // Includes glyph 0.
  std::size_t lacking = 0;  // Requested characters that none of the face's font files has.
  std::size_t lent = 0;     // Glyphs drawn from the files that the preset names after the face's first.
  std::size_t pictureBytes = 0;
  // The kerned pairs of glyphs, and the numbers of classes of first glyphs and
  // of second glyphs. If a face needs more classes than an image can hold, the
  // builder fills these in but does not kern the face.
  std::size_t kernedPairs = 0;
  std::size_t kernFirsts = 0;
  std::size_t kernSeconds = 0;
  // Kerning that the builder left out (FontKerning): lookups that are not pair
  // adjustments, and pairs with other adjustments.
  std::size_t kernLookupsLeftOut = 0;
  std::size_t kernAdjustmentsLeftOut = 0;
  // The face's ligatures, the glyphs that only ligatures use (also counted in
  // `glyphs`), and what the builder left out (FaceLigatures::leftOut).
  std::size_t ligatures = 0;
  std::size_t ligatureGlyphs = 0;
  std::size_t ligaturesLeftOut = 0;
  // Characters that are small capitals or old-style figures
  // (font/small_capitals.h).
  std::size_t smallCapitals = 0;
  std::size_t oldstyleFigures = 0;
  // Glyphs whose stems the builder aligned with the pixel grid (fonts/stems.h).
  // It aligns none in an italic face.
  std::size_t stemsLinedUp = 0;
};

// The contents of one face of outlines.
struct BuiltOutlines {
  draw::FaceRole role = draw::FaceRole::kSerif;
  std::uint8_t style = 0;
  std::uint16_t units = 0;
  std::size_t glyphs = 0;
  std::size_t lacking = 0;  // Requested characters that the font lacks.
  std::size_t leftOut = 0;  // Glyphs whose outlines are too large for an image, or that FreeType could not load as
                            // outlines.
  std::size_t points = 0;
  std::size_t outlineBytes = 0;
  std::int16_t ascent = 0;
  std::int16_t descent = 0;
  std::uint16_t capHeight = 0;
  std::uint16_t xHeight = 0;
};

struct Built {
  bool ok = false;
  std::string error;  // If `ok` is false, the reason, with the file's path if a file caused it.
  std::vector<std::uint8_t> image;
  std::vector<BuiltFace> faces;
  std::vector<BuiltOutlines> outlines;
  // Differences between the image and the preset, such as a style that the
  // preset does not name.
  std::vector<std::string> warnings;
};

Built BuildImage(const Preset& preset);

// A glyph that FreeType draws from a font file without hinting or stem
// alignment. bn-font compares it with the letter that the firmware fills from
// an image's outline (draw/letter.h).
struct DrawnLetter {
  bool ok = false;
  std::string error;
  int width = 0;
  int height = 0;
  int left = 0;                   // Pixels from the pen to the bitmap's left edge.
  int top = 0;                    // Pixels from the baseline up to the bitmap's top row.
  std::vector<std::uint8_t> ink;  // One byte for each pixel, from the top row: 0 for paper to 3 for full ink.
};

// `size` is in pixels per em, and can be a fraction.
DrawnLetter DrawWithFreeType(const std::string& fontPath, std::uint32_t codePoint, double size);

}  // namespace bn::font_tool
