#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// A font's kerning, read from the font's own tables and converted to the
// form that a fonts image stores it in (draw/font.h).
//
// The fonts that the presets name store their kerning in the GPOS table, as
// the pair adjustments of the `kern` feature: for two consecutive glyphs,
// how much more or less than its advance width the first moves the pen.
// FreeType, which rasterizes the glyphs, reads only part of that table, so
// this code reads it. It reads:
//
//   - The lookups of `kern` for the default language of every script that
//     the font names, merged, in the font's order. The presets' fonts assign
//     every script the same lookups, or assign a script separate lookups for
//     its own letters. So a pair is kerned as its script kerns it, and two
//     letters of different scripts as the font's tables kern them.
//   - Of those lookups, the ones that are pair adjustments (type 2, or type
//     9 holding one). The code tries a lookup's subtables in order. A list
//     of pairs (format 1) has no value for a pair that it does not list,
//     and the code tries the next subtable. A table of classes (format 2)
//     has a value for every pair whose first glyph it covers, and ends the
//     lookup for those pairs. The code adds up the values that several
//     lookups assign to one pair.
//   - A lookup that skips marks, base glyphs or ligatures (which GDEF's
//     glyph classes distinguish) kerns no pair that contains one of them. In
//     running text such a lookup would kern two letters across a mark
//     between them, and a table of pairs, which is looked up by adjacent
//     glyphs, cannot express that.
//
// The code leaves out, and counts, lookups of `kern` that are not pair
// adjustments, which look at more than two glyphs, and any adjustment of a
// pair other than to the first glyph's advance width.
//
// The tables come from a font, and the code does not trust them to be
// whole: it reads a number from outside a table as 0, and reports that.

namespace bn::font_tool {

// When the second glyph follows the first, it is placed `units` of the
// font's units further along; a negative value places them closer together.
struct KernedPair {
  std::uint16_t first = 0;  // The font's own numbers for its glyphs.
  std::uint16_t second = 0;
  std::int32_t units = 0;

  bool operator==(const KernedPair&) const = default;
};

struct FontKerning {
  // Every kerned pair of the requested glyphs, sorted by the first glyph and
  // then the second.
  std::vector<KernedPair> pairs;
  // Lookups of `kern` left out because they are not pair adjustments.
  std::size_t lookupsLeftOut = 0;
  // Pairs that adjust something besides the first glyph's advance width;
  // the code left out those adjustments.
  std::size_t otherAdjustments = 0;
  // Whether the code tried to read from outside a table.
  bool damaged = false;
};

// Reads the kerning of `glyphs`, which are sorted and contain no duplicates,
// from a font's GPOS and GDEF tables. Either may be empty: a font with no
// GPOS has no kerning here, and one with no GDEF has no marks to skip.
FontKerning ReadKerning(std::span<const std::uint8_t> gpos, std::span<const std::uint8_t> gdef,
                        std::span<const std::uint16_t> glyphs);

// One pair of a face's glyphs, by their numbers in the face, and how much
// further along the second is placed, in quarters of a pixel.
struct FacePair {
  std::uint32_t first = 0;
  std::uint32_t second = 0;
  std::int32_t quarters = 0;
};

// Converts a font's kerning to one face's. `drawnFrom` holds, for each glyph
// of the face, the font's number for the glyph it is rasterized from. The
// face is at `size` pixels per em, and the font has `unitsToTheEm` units per
// em. Each of the font's pairs is rounded to the nearest quarter of a pixel,
// with halves rounded away from zero, and a pair that rounds to zero is left
// out. A remaining pair kerns every two glyphs of the face that are
// rasterized from the font's two, since a font may draw several characters
// with one glyph. Glyph 0 of a face, which is drawn for a character the face
// lacks, is in no pair. With no units per em, there are no pairs at all.
std::vector<FacePair> FacePairsOf(const FontKerning& kerning, std::span<const std::uint32_t> drawnFrom,
                                  std::uint16_t size, std::uint32_t unitsToTheEm);

// A face's kerning as an image stores it: a class for each glyph as the
// first glyph of a pair and one as the second, 0 for a glyph that does not
// kern, and a table of `firsts` rows of `seconds` signed bytes.
struct KerningClasses {
  // False if a byte cannot count the classes of either kind (more than 255).
  // The face then cannot be kerned, and has no classes and no table here.
  bool fits = true;
  std::size_t firsts = 0;  // How many classes, not counting the class of glyphs that do not kern.
  std::size_t seconds = 0;
  std::vector<std::uint8_t> firstOf;  // For each glyph of the face.
  std::vector<std::uint8_t> secondOf;
  std::vector<std::int8_t> table;
  std::size_t pairs = 0;    // How many pairs are kerned.
  std::size_t clipped = 0;  // Pairs kerned by more than a signed byte holds, and clamped to that.
};

// Sorts the glyphs of a face of `glyphs` glyphs into classes. Two glyphs
// share a class as first glyphs if they kern alike with every glyph after
// them, and share one as second glyphs if they kern alike after every glyph
// before them, so no pair is kerned differently from what `pairs` specifies.
// Classes are numbered from 1 in the order of each class's first glyph. A
// pair listed twice is kerned as its last entry specifies, and a pair kerned
// by zero is not a pair.
KerningClasses MakeKerningClasses(std::size_t glyphs, std::span<const FacePair> pairs);

// A sparse table of kerning classes in the font's units. Equal rows and
// equal columns share one adjustment. The trial builds this one row at a
// time, without first collecting all the font's pairs.
class KerningIndex {
 public:
  KerningIndex() = default;
  explicit KerningIndex(const FontKerning& kerning);
  // The same tables and sorted, unique glyph numbers as ReadKerning.
  static KerningIndex Read(std::span<const std::uint8_t> gpos, std::span<const std::uint8_t> gdef,
                           std::span<const std::uint16_t> glyphs);

  // Rounding to a size and leaving glyphs out can merge classes but never
  // split one. Where this returns false, count again at the chosen size.
  bool FitsAtEverySize() const;
  // Equivalent to MakeKerningClasses after FacePairsOf for these glyphs.
  // A subset's caller checks the complete face's class limit separately.
  KerningClasses ClassesFor(std::span<const std::uint32_t> drawnFrom, std::uint16_t size,
                            std::uint32_t unitsToTheEm) const;
  // Serialize this index for the exact font and complete glyph selection
  // it was built from. The result can be read directly from flash.
  std::vector<std::uint8_t> Image(std::uint32_t font, std::span<const std::uint32_t> glyphs,
                                  std::uint32_t unitsToTheEm) const;
  std::size_t Bytes() const;

 private:
  struct Builder;
  struct Member {
    std::uint16_t glyph;
    std::uint16_t group;
  };
  std::vector<Member> firsts_;
  std::vector<Member> seconds_;
  // Row i occupies [starts[i], starts[i+1]). Keep column numbers apart
  // from the signed 32-bit amounts so each entry takes six bytes.
  std::vector<std::uint32_t> starts_;
  std::vector<std::uint16_t> columns_;
  std::vector<std::int32_t> units_;
  std::size_t columnCount_ = 0;
};

}  // namespace bn::font_tool
