#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "draw/font.h"

// Reads from a font's GSUB table the glyphs that the font substitutes for
// lowercase letters in small capitals (the `smcp` feature) and for figures in
// old-style figures (`onum`). FreeType does not read GSUB.
//
// The code reads the feature's lookups for the default language of every script
// in the font, merged, in the font's order.
// - Of those lookups, it uses the single substitutions (type 1, or type 7 that
//   holds one), and counts the other subtables.
// - It applies each lookup to the result of the previous one. Within a lookup,
//   the first subtable that covers a glyph decides.
//
// The image stores these glyphs as separate characters, where the Adobe Glyph
// List puts them: small capitals of a to z at U+F761 to U+F77A (`Asmall` to
// `Zsmall`), and old-style figures 0 to 9 at U+F730 to U+F739 (`zerooldstyle`
// to `nineoldstyle`). Layout code looks up those characters in place of the
// letters and the figures.
//
// The code does not trust the font's table. It reads any number outside the
// table as 0, and sets `damaged`.

namespace bn::font_tool {

// The image's character for a small a. The characters for b to z follow.
inline constexpr std::uint32_t kFirstSmallCapital = draw::kFirstSmallCapital;
// The image's character for an old-style 0. The characters for 1 to 9 follow.
inline constexpr std::uint32_t kFirstOldstyleFigure = draw::kFirstOldstyleFigure;

// The tags of the two features.
inline constexpr std::uint32_t kSmallCapitalsFeature = 0x736D6370U;    // "smcp"
inline constexpr std::uint32_t kOldstyleFiguresFeature = 0x6F6E756DU;  // "onum"

struct FontSubstitutes {
  // For each requested glyph, the font's number for its substitute, or 0 if it
  // has none.
  std::vector<std::uint16_t> glyphs;
  std::size_t subtablesLeftOut = 0;  // Subtables that are not single substitutions.
  bool damaged = false;              // Whether the code tried to read outside the table.
};

// Returns the substitutes of `glyphs` under `feature`. `gsubBytes` can be
// empty, for a font that has no GSUB table.
FontSubstitutes ReadSubstitutes(std::span<const std::uint8_t> gsubBytes, std::uint32_t feature,
                                std::span<const std::uint16_t> glyphs);

// ReadSubstitutes() for `smcp`, and for `onum`.
FontSubstitutes ReadSmallCapitals(std::span<const std::uint8_t> gsubBytes, std::span<const std::uint16_t> glyphs);
FontSubstitutes ReadOldstyleFigures(std::span<const std::uint8_t> gsubBytes, std::span<const std::uint16_t> glyphs);

}  // namespace bn::font_tool
