#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "draw/kerning_table.h"

namespace bn::draw {

// Reads a face plan: the tables of one TrueType file that do not depend on the
// text size. They are its characters, its glyphs, its ligatures, and its
// kerning. A plan index is a glyph's position in the plan's list of glyphs. The
// missing glyph has index zero. The glyphs of the characters follow, and then
// the ligatures that have no character.
//
// A plan is, with every number little-endian:
//
//   - a header of five 32-bit words: kMagic or kHintMapMagic, the CRC-32 of
//     the font file, and the numbers of characters, glyphs, and ligatures;
//   - the code points, in ascending order, 32 bits each;
//   - the glyph number in the file for each index, 32 bits each;
//   - the ligatures, each with four 16-bit indices;
//   - the hint map, with kHintMapMagic only: a bit for each glyph number in
//     the file, up to the largest in the plan, in whole bytes;
//   - the kerning (draw/kerning_table.h);
//   - a CRC-32 of everything before it.
//
// The plan allocates nothing. It and its copies borrow the font file and the
// image. docs/fonts.md (Reading a complete face plan) has the design.
class FacePlan {
 public:
  static constexpr std::uint32_t kMagic = 0x01504E42;         // BNP, version 1
  static constexpr std::uint32_t kHintMapMagic = 0x02504E42;  // BNP, version 2
  static constexpr std::size_t kHeaderBytes = 20;
  static constexpr std::uint32_t kUnencoded = UINT32_MAX;

  struct Ligature {
    std::uint16_t first = 0;
    std::uint16_t second = 0;
    std::uint16_t third = 0;  // Zero for a ligature of two letters.
    std::uint16_t glyph = 0;
    bool operator==(const Ligature&) const = default;
  };

  // Checks the font and the image, and borrows both. They must stay readable
  // and unchanged while this plan or a copy is in use. A failure clears the
  // plan.
  [[nodiscard]] bool Bind(std::span<const std::uint8_t> font, std::span<const std::uint8_t> image) noexcept;
  // BuiltinFace::TryOpenPlan() binds only the tables, which are enough for
  // layout and for glyphs that are already cached. IsBound() returns whether
  // the plan has the file too.
  bool HasTables() const noexcept { return !glyphs_.empty(); }
  bool IsBound() const noexcept { return !font_.empty(); }
  std::span<const std::uint8_t> Font() const noexcept { return font_; }
  std::uint32_t Checksum() const noexcept { return checksum_; }
  // Identifies the whole plan: its characters, ligatures, hints, and kerning.
  std::uint32_t ImageChecksum() const noexcept { return imageChecksum_; }
  const KerningTable& Kerning() const noexcept { return kerning_; }

  bool HasHintMap() const noexcept { return !hints_.empty(); }
  // Returns whether FreeType hints the glyph that has number `glyph` in the
  // file. A plan without a hint map hints every glyph.
  bool LightHint(std::uint32_t glyph) const noexcept {
    return hints_.empty() || (glyph / 8 < hints_.size() && (hints_[glyph / 8] & (1U << (glyph % 8))) != 0);
  }

  std::size_t Glyphs() const noexcept { return glyphs_.size() / 4; }
  // Returns zero, the missing glyph, for a character that the font lacks.
  std::uint32_t Index(std::uint32_t code) const noexcept;
  // Returns kUnencoded for an index that has no character.
  std::uint32_t Character(std::uint32_t index) const noexcept;
  std::uint32_t FontGlyph(std::uint32_t index) const noexcept;
  std::size_t Ligatures() const noexcept { return ligatures_.size() / 8; }
  Ligature LigatureAt(std::size_t index) const noexcept;

 private:
  friend class BuiltinFace;
  // Binds the plan to a file whose checksum the caller has. `font` may be
  // empty.
  [[nodiscard]] bool BindChecked(std::span<const std::uint8_t> font, std::span<const std::uint8_t> image,
                                 std::uint32_t fileChecksum) noexcept;
  std::span<const std::uint8_t> font_;
  std::span<const std::uint8_t> characters_;
  std::span<const std::uint8_t> glyphs_;
  std::span<const std::uint8_t> ligatures_;
  std::span<const std::uint8_t> hints_;
  std::uint32_t checksum_ = 0;
  std::uint32_t imageChecksum_ = 0;
  std::uint32_t space_ = 0;  // The space's index, or 0 if the plan has no space.
  KerningTable kerning_;
};

}  // namespace bn::draw
