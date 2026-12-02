#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "draw/font.h"

// The small capitals a font draws in place of its small letters, read out
// of the font's own table, for the font builder to put in a fonts image
// (draw/font.h).
//
// A font says in the table called GSUB which glyphs it puts in place of
// which, and under the feature called `smcp` the small capitals it draws
// for small letters. FreeType, which draws the glyphs, reads none of that,
// so it is read here. What is read:
//
//   - The lookups of `smcp` for the default language of every script the
//     font names, taken together, in the order the font has them.
//   - Of those, the subtables that are single substitutions (type 1, or
//     type 7 holding one), in either of their two forms: a number added to
//     every glyph covered, or a glyph for each.
//   - A glyph is put through the lookups in turn, each taking what the one
//     before gave, and in a lookup the first subtable that covers it gives
//     its glyph, as a font does.
//
// The image keeps them as characters of their own: the small capitals of a
// to z at U+F761 to U+F77A, where the Adobe Glyph List has them (`Asmall`
// to `Zsmall`), so that a reader of the image finds them as it finds any
// character, and the measure asks for one in place of a small letter in
// text set in small capitals.
//
// What is left out, and counted: subtables of `smcp` that are not single
// substitutions. The table is a font's, and is not trusted to be whole: a
// number that would be read from outside it is read as nothing, and said.

namespace bn::font_tool {

// The first character the image draws a small capital as: that of a, the
// rest of the alphabet after it in order.
inline constexpr std::uint32_t kFirstSmallCapital = draw::kFirstSmallCapital;

struct FontSmallCapitals {
  // For each glyph asked about, in order, the glyph the font draws as its
  // small capital, or 0 if it draws none: the font's own numbers.
  std::vector<std::uint16_t> glyphs;
  std::size_t subtablesLeftOut = 0;  // Of `smcp`, not single substitutions.
  bool damaged = false;              // The table is cut short, or points outside itself.
};

// The small capitals of `glyphs` in the font whose GSUB is `gsubBytes`: no
// table, an empty one, or one without `smcp`, gives none.
FontSmallCapitals ReadSmallCapitals(std::span<const std::uint8_t> gsubBytes, std::span<const std::uint16_t> glyphs);

}  // namespace bn::font_tool
