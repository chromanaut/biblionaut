#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "font/preset.h"

// From a preset's font files, builds the fonts image that draw/font.h reads,
// rasterizing each glyph with FreeType.
//
// The builder rasterizes each face of the preset at each size. A glyph's
// picture is FreeType's rendering with light hinting, which snaps outlines
// to the pixel grid vertically but not horizontally, with its 256 gray
// levels reduced to four levels of ink. In a face that is not italic, the
// builder first aligns the glyph's vertical stems with the pixel grid
// (font/stems.h), and the glyph's record stores how far that moved its
// sides, so that the pen step can include the moves. A font whose letters
// all have one width records no moves: it keeps that width, each letter the
// same number of pixels after the one before, so that its columns line up.
// A glyph's advance width is the outline's, in quarters of a pixel, so that
// the widths of a line's characters add up to the line's width as the face
// measures it, at any size. Glyph 0 of each face is the font's own glyph for
// a character that the font lacks.
//
// The fallback may be named more than once for a style (font/preset.h). Its
// face comes from the first file, with that file's metrics, lines, glyph 0,
// kerning and ligatures. The builder rasterizes a character that the first
// font has no glyph for from the first of the other files that has one, at
// the same size, and neither kerns it nor joins it into a ligature.
//
// A face is kerned as its font is (font/kerning.h describes which parts of a
// font's kerning the builder reads, and which it leaves out). The builder
// rounds each pair to the nearest quarter of a pixel at the face's size, so
// a pair kerned by less than an eighth of a pixel there is not kerned in
// that face. A face whose font has no kerning, as a monospace font has none,
// has none.
//
// A face has the ligatures that its font applies by default, of two or three
// glyphs (font/ligatures.h describes which parts of the font the builder
// reads). If no character has a ligature's glyph, the builder rasterizes
// that glyph with the face's other glyphs, after all of them, and kerns it
// as the font kerns it.
//
// Where the preset requests them, a face of the serif or the sans includes its
// font's small capitals of the letters a to z that the face draws, and its
// font's old-style figures of the figures 0 to 9 that the face draws, where its
// font has them. They are separate characters (font/small_capitals.h),
// rasterized and kerned as the face's other characters are.
//
// A face has its font's underline and strike-out: the top of each and its
// thickness, as the font's `post` and `OS/2` tables state them in its units.
// The builder rounds each value to the nearest pixel at the face's size,
// rounding halves up, and makes a line with any thickness at all at least a
// pixel thick. A line for which the font specifies no thickness, or has no
// table, is 0 thick, and the image records nothing for it.
//
// Where the preset requests outlines, each style of the serif, the sans and
// the fallback also has a face of outlines from the same file, and a
// monospace face has none. It holds the font's own outline of each requested
// character that the font has, in the font's units and not aligned to any
// pixels, with the glyph's advance width, and the font's metrics in those
// units. The cap height is the font's own value, or the height of its H
// where the font specifies none. The builder leaves out, and counts, a glyph
// whose outline is larger than an image can hold. A font whose glyphs are
// bitmaps rather than outlines has no face of outlines.

namespace bn::font_tool {

// What went into one face of the image.
struct BuiltFace {
  draw::FaceRole role = draw::FaceRole::kSerif;
  std::uint8_t style = 0;
  std::uint16_t size = 0;
  std::size_t glyphs = 0;   // Glyph 0 among them.
  std::size_t lacking = 0;  // Requested characters that neither the font nor any lending font has a glyph for.
  std::size_t lent = 0;     // Its glyphs rasterized from the files named after the face's own.
  std::size_t pictureBytes = 0;
  std::int16_t ascent = 0;
  std::int16_t descent = 0;
  std::uint16_t lineHeight = 0;
  std::uint16_t xHeight = 0;
  // Its lines, as the image has them (draw::FaceLines).
  std::int16_t underline = 0;
  std::uint16_t underlineThickness = 0;
  std::int16_t strikeout = 0;
  std::uint16_t strikeoutThickness = 0;
  // Its kerning: whether the image kerns it, how many pairs of its glyphs
  // are kerned, and how many classes its glyphs fall into as the first glyph
  // of a pair and as the second. A face with more classes than an image can
  // hold still has the last three counts, but is not kerned.
  bool kerned = false;
  std::size_t kernedPairs = 0;
  std::size_t kernFirsts = 0;
  std::size_t kernSeconds = 0;
  // The kerning in its font that the builder left out: lookups that look at
  // more than two glyphs, and pairs that adjust more than an advance width.
  std::size_t kernLookupsLeftOut = 0;
  std::size_t kernAdjustmentsLeftOut = 0;
  // Its ligatures: how many it has, how many of its glyphs exist only to
  // stand for a ligature (`glyphs` counts them), and how many of its font's
  // ligatures the builder left out: substitutions stored with them that are
  // not ligatures, and ligatures that an image cannot hold.
  std::size_t ligatures = 0;
  std::size_t ligatureGlyphs = 0;
  std::size_t ligaturesLeftOut = 0;
  // How many of its characters are small capitals, and how many old-style
  // figures (font/small_capitals.h).
  std::size_t smallCapitals = 0;
  std::size_t oldstyleFigures = 0;
  // How many of its glyphs had their stems aligned with the pixel grid
  // (font/stems.h): none in an italic face.
  std::size_t stemsLinedUp = 0;
};

// What went into one face of outlines.
struct BuiltOutlines {
  draw::FaceRole role = draw::FaceRole::kSerif;
  std::uint8_t style = 0;
  std::uint16_t units = 0;
  std::size_t glyphs = 0;
  std::size_t lacking = 0;  // Characters requested that the font has no glyph for.
  std::size_t leftOut = 0;  // Glyphs whose outlines are larger than an image can hold.
  std::size_t points = 0;
  std::size_t outlineBytes = 0;
  std::int16_t ascent = 0;
  std::int16_t descent = 0;
  std::uint16_t capHeight = 0;
  std::uint16_t xHeight = 0;
};

struct Built {
  bool ok = false;
  std::string error;  // If not: what went wrong, and with which file.
  std::vector<std::uint8_t> image;
  std::vector<BuiltFace> faces;
  std::vector<BuiltOutlines> outlines;
  // Where the image differs from what the preset requested, such as a style
  // that the preset does not name.
  std::vector<std::string> warnings;
};

Built BuildImage(const Preset& preset);

// A glyph as FreeType rasterizes it from a font file at a size, with nothing
// aligned to the pixel grid, so that a letter filled from an image's outline
// (draw/letter.h) can be compared with the same letter drawn another way.
struct DrawnLetter {
  bool ok = false;
  std::string error;
  int width = 0;
  int height = 0;
  int left = 0;                   // Pixels from the pen to the picture's left edge,
  int top = 0;                    // and from the baseline up to its top row.
  std::vector<std::uint8_t> ink;  // A byte a pixel, rows from the top: 0 for paper to 3 for full ink.
};

// `size` is in pixels per em, and need not be a whole number.
DrawnLetter DrawWithFreeType(const std::string& fontPath, std::uint32_t codePoint, double size);

}  // namespace bn::font_tool
