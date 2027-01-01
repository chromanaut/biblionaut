#pragma once

#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <vector>

// Reads the parts of OpenType tables that GPOS (font/kerning.h) and GSUB
// (font/ligatures.h, font/small_capitals.h) have in common: their lists of
// scripts, features, and lookups, and their two ways to group glyphs (coverage
// tables and class definitions).

namespace bn::font_tool {

// The number of glyphs that 16-bit glyph numbers allow.
inline constexpr std::size_t kGlyphNumbers = 65536;

// One table of a font, with big-endian numbers. A font can be damaged, so
// reading outside the table returns 0 and sets `damaged`, which every copy of
// this object shares.
class Table {
 public:
  Table(std::span<const std::uint8_t> bytes, bool& damaged) : bytes_(bytes), damaged_(&damaged) {}

  std::uint16_t U16(std::size_t at) const {
    if (at > bytes_.size() || bytes_.size() - at < 2) {
      *damaged_ = true;
      return 0;
    }
    return static_cast<std::uint16_t>((std::uint32_t{bytes_[at]} << 8U) | bytes_[at + 1]);
  }
  std::int16_t S16(std::size_t at) const { return static_cast<std::int16_t>(U16(at)); }
  std::uint32_t U32(std::size_t at) const { return (std::uint32_t{U16(at)} << 16U) | U16(at + 2); }
  bool Damaged() const { return *damaged_; }
  bool Empty() const { return bytes_.empty(); }

 private:
  std::span<const std::uint8_t> bytes_;
  bool* damaged_;
};

// Reads the coverage table at `at`. Returns the coverage index of each glyph
// number, or -1 for a glyph that the table does not cover.
std::vector<std::int32_t> Coverage(const Table& table, std::size_t at);

// Reads the class definition table at `at`. Returns the class of each glyph
// number, which is 0 for a glyph that the table does not list.
std::vector<std::uint16_t> Classes(const Table& table, std::size_t at);

// Returns the numbers of the lookups that the feature `tag` uses in the default
// language of every script in a GPOS or GSUB table, merged and sorted. `tag`
// has the feature's first letter in its highest byte.
std::set<std::uint16_t> FeatureLookups(const Table& table, std::uint32_t tag);

}  // namespace bn::font_tool
