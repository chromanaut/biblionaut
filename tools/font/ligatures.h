#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// The ligatures that a font applies by default, read from the font's own
// table, for the font builder to store in a fonts image (draw/font.h).
//
// A font lists in its GSUB table which glyphs it substitutes for which, and
// under the `liga` feature the ligatures it forms in ordinary text, such as
// one glyph for an f followed by an i. FreeType, which rasterizes the
// glyphs, reads none of that, so this code reads it. It reads:
//
//   - The lookups of `liga` for the default language of every script that
//     the font names, merged, in the font's order.
//   - Of those, the subtables that are ligature substitutions (type 4, or
//     type 7 holding one). For each glyph that a ligature may begin with,
//     such a subtable lists the ligatures that begin with it, each as the
//     glyphs that follow and the glyph that replaces them all.
//   - The code keeps the ligatures in the font's own order, which is the
//     order in which they are tried: for an f, its ligature with an f and
//     an i comes before its ligature with an f alone.
//
// Which letters form ligatures differs from font to font, and a font that
// has a glyph for a ligature need not apply it. So nothing here assumes any
// particular letters.
//
// A font applies one lookup to the whole line, and then applies the next lookup
// to the result. A list is tried once at each position in turn, as a single
// lookup is. So where a font has several ligature lookups, the code leaves out
// a later lookup's ligature that a list cannot express as the font forms it.
// The font forms a ligature in two steps if it contains a glyph that an earlier
// lookup produces. It never forms a ligature that contains an earlier lookup's
// ligature, because it has joined those glyphs by the time it applies the later
// lookup. One difference remains. Where an earlier lookup's ligature begins
// inside a later lookup's ligature and extends past its end, the font forms the
// earlier lookup's ligature, and a list forms whichever begins first in the
// line. A font that joins two f's and an i in one lookup, and two f's in the
// next, turns three f's and an i into an f and its ligature of three; a list
// joins the first two f's.
//
// The code leaves out, and counts, subtables of `liga` that are not
// ligature substitutions, and those ligatures of later lookups. It treats a
// lookup that skips marks as one that does not, so letters with a mark
// between them do not form a ligature.
//
// The table comes from a font, and the code does not trust it to be whole:
// it reads a number from outside the table as 0, and reports that.

namespace bn::font_tool {

// One ligature: the consecutive glyphs it is made of, two or more, and the
// glyph that replaces them, by the font's own numbers.
struct FontLigature {
  std::vector<std::uint16_t> letters;
  std::uint16_t glyph = 0;

  bool operator==(const FontLigature&) const = default;
};

struct FontLigatures {
  // Every ligature made of the requested glyphs, in the order the font
  // tries them. A ligature made of the same glyphs as an earlier one is left
  // out, because the font would never reach it.
  std::vector<FontLigature> ligatures;
  // Subtables of `liga` that are not ligature substitutions.
  std::size_t subtablesLeftOut = 0;
  // Ligatures of a lookup after the first that a list cannot express as the
  // font forms them.
  std::size_t ligaturesLeftOut = 0;
  // Whether the code tried to read from outside the table.
  bool damaged = false;
};

// Reads, from a font's GSUB table, the ligatures that the font forms of
// `glyphs`, which are sorted and contain no duplicates. The code reads a
// ligature if every glyph it is made of is among them; the glyph that
// replaces them may be any glyph. A font with no GSUB has none.
FontLigatures ReadLigatures(std::span<const std::uint8_t> gsub, std::span<const std::uint16_t> glyphs);

// The glyphs that stand for the ligatures of `font` that an image can hold,
// which are those of two or three glyphs: each once, in the order in which
// they first appear. The builder rasterizes those that no character maps to.
std::vector<std::uint16_t> LigatureGlyphs(const FontLigatures& font);

// One ligature of a face, by the face's own numbers for its glyphs: the two
// or three glyphs it is made of, with `third` 0 for a ligature of two, and
// the glyph that replaces them.
struct FaceLigature {
  std::uint16_t first = 0;
  std::uint16_t second = 0;
  std::uint16_t third = 0;
  std::uint16_t glyph = 0;

  bool operator==(const FaceLigature&) const = default;
};

struct FaceLigatures {
  // In the order in which they are tried, which is the font's.
  std::vector<FaceLigature> ligatures;
  // Ligatures of the font that the face lacks: those of more than three
  // glyphs, those with a glyph the face has not rasterized or with numbers
  // above 65,535, and those beyond the 255 that a face holds. The count also
  // includes what the code left out when it read the font, its subtables
  // and its ligatures.
  std::size_t leftOut = 0;
};

// Converts a font's ligatures to one face's. `drawnFrom` holds, for each
// glyph of the face, the font's number for the glyph it is rasterized from.
// A font's ligature becomes a ligature of every two or three glyphs of the
// face that are rasterized from the font's glyphs, since a font may draw
// several characters with one glyph. The glyph that replaces them is the
// first of the face's glyphs that is rasterized from the font's ligature
// glyph. Glyph 0 of a face, which is drawn for a character the face lacks,
// is in no ligature.
FaceLigatures FaceLigaturesOf(const FontLigatures& font, std::span<const std::uint32_t> drawnFrom);

}  // namespace bn::font_tool
