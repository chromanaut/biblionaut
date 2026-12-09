#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "draw/font.h"

// The small capitals that a font substitutes for its lowercase letters, and
// the old-style figures that it substitutes for its figures, read from the
// font's own table, for the font builder to store in a fonts image
// (draw/font.h).
//
// A font lists in its GSUB table which glyphs it substitutes for which:
// under the `smcp` feature the small capitals for lowercase letters, and
// under `onum` the old-style figures for figures. FreeType, which
// rasterizes the glyphs, reads none of that, so this code reads it. For the
// one requested feature, it reads:
//
//   - The lookups of the feature for the default language of every script
//     that the font names, merged, in the font's order.
//   - Of those, the subtables that are single substitutions (type 1, or
//     type 7 holding one), in either of their two formats: a number added to
//     every covered glyph's number, or a substitute listed for each glyph.
//   - The code passes a glyph through the lookups in turn, each applied to
//     the previous lookup's result. Within a lookup, the first subtable that
//     covers the glyph provides its substitute, as in a font.
//
// The image stores them as separate characters, at the code points where the
// Adobe Glyph List puts them: the small capitals of a to z at U+F761 to U+F77A
// (`Asmall` to `Zsmall`), and the old-style figures 0 to 9 at U+F730 to U+F739
// (`zerooldstyle` to `nineoldstyle`). So code that reads the image finds them
// as it finds any character, and the measure looks one up in place of a
// lowercase letter in text styled in small capitals, or in place of a figure in
// text styled with old-style figures.
//
// The code leaves out, and counts, subtables of the feature that are not
// single substitutions. The table comes from a font, and the code does not
// trust it to be whole: it reads a number from outside the table as 0, and
// reports that.

namespace bn::font_tool {

// The code point at which the image stores the small capital of a; the
// rest of the alphabet follows in order.
inline constexpr std::uint32_t kFirstSmallCapital = draw::kFirstSmallCapital;
// The code point at which the image stores the old-style figure 0; the
// other figures follow in order.
inline constexpr std::uint32_t kFirstOldstyleFigure = draw::kFirstOldstyleFigure;

// The features' tags, with their four bytes read as one number.
inline constexpr std::uint32_t kSmallCapitalsFeature = 0x736D6370U;    // "smcp"
inline constexpr std::uint32_t kOldstyleFiguresFeature = 0x6F6E756DU;  // "onum"

struct FontSubstitutes {
  // For each requested glyph, in order, the font's number for the glyph that
  // substitutes for it under the feature, or 0 if there is none.
  std::vector<std::uint16_t> glyphs;
  std::size_t subtablesLeftOut = 0;  // Subtables of the feature that are not single substitutions.
  bool damaged = false;              // The table is cut short, or points outside itself.
};

// The glyphs that the font whose GSUB table is `gsubBytes` substitutes for
// each of `glyphs` under `feature`. A missing or empty table, or one without
// the feature, yields no substitutes.
FontSubstitutes ReadSubstitutes(std::span<const std::uint8_t> gsubBytes, std::uint32_t feature,
                                std::span<const std::uint16_t> glyphs);

// The small capitals of `glyphs` (`smcp`), and their old-style figures
// (`onum`).
FontSubstitutes ReadSmallCapitals(std::span<const std::uint8_t> gsubBytes, std::span<const std::uint16_t> glyphs);
FontSubstitutes ReadOldstyleFigures(std::span<const std::uint8_t> gsubBytes, std::span<const std::uint16_t> glyphs);

}  // namespace bn::font_tool
