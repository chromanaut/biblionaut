#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "draw/kerning_table.h"

namespace bn::draw {

// The size-independent tables for one built-in face. Indices name entries
// of the complete plan, even when a paragraph uses only a few of them.
// Copies borrow the same immutable font and image. No allocation.
class FacePlan {
 public:
  static constexpr std::uint32_t kMagic = 0x01504E42;         // BNP, version 1
  static constexpr std::uint32_t kHintMapMagic = 0x02504E42;  // BNP, version 2
  static constexpr std::size_t kHeaderBytes = 20;
  static constexpr std::uint32_t kUnencoded = UINT32_MAX;

  struct Ligature {
    std::uint16_t first = 0;
    std::uint16_t second = 0;
    std::uint16_t third = 0;  // Zero for a two-letter substitution.
    std::uint16_t glyph = 0;
    bool operator==(const Ligature&) const = default;
  };

  // Verify the font and image once before opening faces. Both spans must
  // remain readable and unchanged for every user. Failure clears the plan.
  [[nodiscard]] bool Bind(std::span<const std::uint8_t> font, std::span<const std::uint8_t> image) noexcept;
  // A pinned built-in plan can serve layout and cache hits without the
  // TrueType bytes. IsBound still requires both the tables and the file.
  bool HasTables() const noexcept { return !glyphs_.empty(); }
  bool IsBound() const noexcept { return !font_.empty(); }
  std::span<const std::uint8_t> Font() const noexcept { return font_; }
  std::uint32_t Checksum() const noexcept { return checksum_; }
  // Identifies the plan including its coverage, substitutions and kerning.
  std::uint32_t ImageChecksum() const noexcept { return imageChecksum_; }
  const KerningTable& Kerning() const noexcept { return kerning_; }

  // The optional bitmap uses file glyph numbers, including ligature
  // outputs. Plain plans use light hinting for every glyph.
  bool HasHintMap() const noexcept { return !hints_.empty(); }
  bool LightHint(std::uint32_t glyph) const noexcept {
    return hints_.empty() || (glyph / 8 < hints_.size() && (hints_[glyph / 8] & (1U << (glyph % 8))) != 0);
  }

  std::size_t Glyphs() const noexcept { return glyphs_.size() / 4; }
  // Missing characters map to index zero. The missing glyph and ligature
  // outputs without a character have no code point.
  std::uint32_t Index(std::uint32_t code) const noexcept;
  std::uint32_t Character(std::uint32_t index) const noexcept;
  std::uint32_t FontGlyph(std::uint32_t index) const noexcept;
  std::size_t Ligatures() const noexcept { return ligatures_.size() / 8; }
  Ligature LigatureAt(std::size_t index) const noexcept;

 private:
  friend class BuiltinFace;
  // For an immutable file with a computed or independently pinned checksum.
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
