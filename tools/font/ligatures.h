#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "draw/face_plan.h"

// Reads from a font's GSUB table the ligatures that the font applies by
// default, and converts them to those of a face in a fonts image (draw/font.h).
// FreeType does not read GSUB. Fonts differ in the letters that they join, and
// a font can have a glyph for a ligature that it does not apply.
//
// The code reads the lookups of the `liga` feature for the default language of
// every script in the font, merged, in the font's order.
// - Of those lookups, it uses the ligature substitutions (type 4, or type 7
//   that holds one), and counts the other subtables.
// - It keeps the font's order, in which a longer ligature usually comes before
//   a shorter one that begins with the same letters.
// - It ignores that a lookup can skip marks, so letters with a mark between
//   them form no ligature.
//
// A font applies a whole lookup to the line before the next lookup, but an
// image has one list, which is tried at each position of the line. The code
// therefore leaves out, and counts, a later lookup's ligature that contains an
// earlier lookup's ligature glyph, or the whole sequence of letters of an
// earlier lookup's ligature. One difference remains. Suppose that a font joins
// f, f, and i in one lookup, and f and f in the next. In the text "fffi", the
// font then joins the last three letters, but the image's list joins the first
// two.
//
// The code does not trust the font's table. It reads any number outside the
// table as 0, and sets `damaged`.

namespace bn::font_tool {

// The letters of a ligature, at least two, and the glyph that replaces them, by
// the font's glyph numbers.
struct FontLigature {
  std::vector<std::uint16_t> letters;
  std::uint16_t glyph = 0;

  bool operator==(const FontLigature&) const = default;
};

struct FontLigatures {
  // The ligatures of the requested glyphs, in the font's order. If two have the
  // same letters, only the first is here, because the font never reaches the
  // second.
  std::vector<FontLigature> ligatures;
  // Subtables of `liga` that are not ligature substitutions.
  std::size_t subtablesLeftOut = 0;
  // Ligatures of later lookups that the image's one list cannot form as the
  // font does.
  std::size_t ligaturesLeftOut = 0;
  // Whether the code tried to read outside the table.
  bool damaged = false;
};

// Reads the ligatures whose letters are all in `glyphs`, which must be sorted
// and unique. The glyph that replaces the letters can be any glyph of the font.
// `gsub` can be empty.
FontLigatures ReadLigatures(std::span<const std::uint8_t> gsub, std::span<const std::uint16_t> glyphs);

// Returns the glyphs of the ligatures with two or three letters, the only
// lengths that an image can hold. Each glyph appears once, in the order of the
// ligatures.
std::vector<std::uint16_t> LigatureGlyphs(const FontLigatures& font);

// A ligature by the face's glyph numbers. `third` is 0 if it has two letters.
using FaceLigature = draw::FacePlan::Ligature;

struct FaceLigatures {
  // In the order in which draw::Face::Ligature() tries them.
  std::vector<FaceLigature> ligatures;
  // The number of the font's ligatures that the face cannot have: those with
  // more than three letters, with a glyph that the face lacks, with a glyph
  // number above 65,535, or after the first 255. Includes the subtables and the
  // ligatures that ReadLigatures() left out.
  std::size_t leftOut = 0;
};

// Converts a font's ligatures to a face's. `drawnFrom` holds the font's number
// for each glyph of the face. If the face draws several characters with one
// glyph of the font, it gets a ligature for each combination of them. If it has
// several glyphs for the ligature itself, the first one counts. Glyph 0 of the
// face, the missing glyph, is in no ligature.
FaceLigatures FaceLigaturesOf(const FontLigatures& font, std::span<const std::uint32_t> drawnFrom);

}  // namespace bn::font_tool
