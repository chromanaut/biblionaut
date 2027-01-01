#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// Reads a font's kerning from its GPOS table, and converts it to the classes
// and the table that a fonts image stores (draw/font.h). FreeType reads only
// part of GPOS.
//
// The code reads the lookups of the `kern` feature for the default language of
// every script in the font, merged, in the font's order.
// - It uses a lookup if all of its subtables are pair adjustments (type 2, or
//   type 9 that holds one), and counts the other lookups.
// - Within a lookup, it tries the subtables in order. If a list of pairs
//   (format 1) lacks a pair, the code tries the next subtable. A table of
//   classes (format 2) decides every pair whose first glyph it covers.
// - If several lookups adjust the same pair, it adds their values.
// - If a lookup skips marks, base glyphs, or ligatures (GDEF's classes), the
//   code leaves out every pair of that lookup that contains such a glyph. An
//   image's table holds only adjacent glyphs, so a face cannot kern two letters
//   across a mark between them.
//
// Merging the scripts does not change how a pair is kerned within its script.
// The presets' fonts give every script the same lookups, or give a script
// separate lookups for its own letters.
//
// The code does not trust the font's tables. It reads any number outside a
// table as 0, and sets `damaged`.

namespace bn::font_tool {

// Kerning between two consecutive glyphs: how far to move the second, in the
// font's units. A negative value moves it closer to the first.
struct KernedPair {
  std::uint16_t first = 0;  // The font's glyph number.
  std::uint16_t second = 0;
  std::int32_t units = 0;

  bool operator==(const KernedPair&) const = default;
};

struct FontKerning {
  // Every kerned pair of the requested glyphs, sorted by the first glyph, and
  // then by the second.
  std::vector<KernedPair> pairs;
  // Lookups of `kern` that are not pair adjustments.
  std::size_t lookupsLeftOut = 0;
  // Pairs that also adjust the horizontal position of a glyph, or the advance
  // width of the second. The code ignores those adjustments.
  std::size_t otherAdjustments = 0;
  // Whether the code tried to read outside a table.
  bool damaged = false;
};

// Reads the kerning of `glyphs`, which must be sorted and unique, from a font's
// GPOS and GDEF tables. Either table can be empty.
FontKerning ReadKerning(std::span<const std::uint8_t> gpos, std::span<const std::uint8_t> gdef,
                        std::span<const std::uint16_t> glyphs);

// Kerning between two glyphs of a face, by their numbers in the face, in
// quarters of a pixel.
struct FacePair {
  std::uint32_t first = 0;
  std::uint32_t second = 0;
  std::int32_t quarters = 0;
};

// Converts a font's kerning to a face's at `size` pixels per em. `drawnFrom`
// holds the font's number for each glyph of the face.
//
// Each value is rounded to the nearest quarter of a pixel, halves away from
// zero, and a pair that rounds to zero is left out. If the face draws several
// characters with one glyph of the font, each of them gets that glyph's pairs.
// Glyph 0 of the face, the missing glyph, has no kerning. Returns nothing if
// `unitsToTheEm` is 0.
std::vector<FacePair> FacePairsOf(const FontKerning& kerning, std::span<const std::uint32_t> drawnFrom,
                                  std::uint16_t size, std::uint32_t unitsToTheEm);

// A face's kerning in an image's format. Each glyph has a class as the first
// glyph of a pair, and a class as the second. Class 0 means no kerning. The
// table has a row for each of the other first classes, and in it a signed byte
// for each of the other second classes.
struct KerningClasses {
  // Whether there are at most 255 classes of each kind, so that a byte can hold
  // their numbers. If not, the face cannot be kerned, and the three vectors are
  // empty.
  bool fits = true;
  std::size_t firsts = 0;  // The number of classes, without class 0.
  std::size_t seconds = 0;
  std::vector<std::uint8_t> firstOf;  // The class of each glyph of the face.
  std::vector<std::uint8_t> secondOf;
  std::vector<std::int8_t> table;
  std::size_t pairs = 0;    // The number of kerned pairs.
  std::size_t clipped = 0;  // Pairs whose kerning does not fit in a signed byte. Their values are clamped.
};

// Groups the glyphs of a face into classes. Two glyphs share a first class if
// they kern alike before every glyph, and a second class if they kern alike
// after every glyph. The classes therefore keep the exact kerning of every
// pair. Each kind is numbered from 1, in the order of the classes' lowest
// glyphs. If `pairs` lists a pair twice, the last entry counts.
KerningClasses MakeKerningClasses(std::size_t glyphs, std::span<const FacePair> pairs);

// A font's kerning in the font's units, in less memory than a list of pairs.
// Glyphs that kern alike before every glyph share a row, and glyphs that kern
// alike after every glyph share a column. Each row stores only its nonzero
// adjustments.
class KerningIndex {
 public:
  KerningIndex() = default;
  explicit KerningIndex(const FontKerning& kerning);
  // Builds the index one row at a time, without a list of all pairs. The
  // parameters are those of ReadKerning().
  static KerningIndex Read(std::span<const std::uint8_t> gpos, std::span<const std::uint8_t> gdef,
                           std::span<const std::uint16_t> glyphs);

  // Returns whether an image can hold the classes of this font at every size.
  // Rounding to a size, or leaving glyphs out, can merge classes but never
  // splits one. If this returns false, call ClassesFor() and check `fits` for
  // each size.
  bool FitsAtEverySize() const;
  // Returns what MakeKerningClasses() returns for FacePairsOf() with the same
  // glyphs. If `drawnFrom` is only part of the face, check separately that the
  // classes of the complete face fit an image.
  KerningClasses ClassesFor(std::span<const std::uint32_t> drawnFrom, std::uint16_t size,
                            std::uint32_t unitsToTheEm) const;
  // Encodes the index for draw::KerningTable, which reads it in place from
  // flash. `font` is the font file's CRC-32, and `glyphs` must be the glyphs
  // from which the index was built, in the face's order. Returns nothing if the
  // index is too large or `unitsToTheEm` is 0.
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
  // Row i is [starts_[i], starts_[i + 1]) in `columns_` and `units_`. Two
  // vectors need six bytes for each entry, and a vector of pairs would need
  // eight.
  std::vector<std::uint32_t> starts_;
  std::vector<std::uint16_t> columns_;
  std::vector<std::int32_t> units_;
  std::size_t columnCount_ = 0;
};

}  // namespace bn::font_tool
