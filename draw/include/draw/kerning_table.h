#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace bn::draw {

// A read-only kerning index for a built-in face. The host writes the font's
// adjustments once in font units. A paragraph needs only the selected glyphs
// and the caller's workspace. Opening and preparing allocate no memory.
class KerningTable {
 public:
  static constexpr std::uint32_t kMagic = 0x014B4E42;  // BNK, version 1
  static constexpr std::size_t kSizesAt = 24;
  static constexpr std::size_t kHeaderBytes = 36;
  static constexpr std::uint16_t kLargestSize = (kHeaderBytes - kSizesAt) * 8;
  static constexpr std::size_t kMostGlyphs = 64;

  static std::uint32_t GlyphChecksum(std::span<const std::uint32_t> glyphs) noexcept;

  // The bytes must remain readable and unchanged. Check both the font file
  // checksum and the complete list of font glyph numbers in face order.
  // On failure the table is closed.
  [[nodiscard]] bool Open(std::span<const std::uint8_t> bytes, std::uint32_t font,
                          std::span<const std::uint32_t> glyphs) noexcept;
  bool IsOpen() const noexcept { return !sizes_.empty(); }

  // Glyphs with the same adjustments share a class. Prepare() numbers classes
  // from 1, in the order in which the selection first uses them. Class 0 has no
  // adjustments. The table holds signed quarter pixels as bytes, in row order,
  // and has no row or column for class 0. All three spans point into the
  // workspace.
  struct Classes {
    std::span<const std::uint8_t> firstOf;
    std::span<const std::uint8_t> secondOf;
    std::span<const std::uint8_t> table;
    std::uint8_t firsts = 0;
    std::uint8_t seconds = 0;
  };

  // Includes the result. Zero for a request outside the trial's bounds.
  static constexpr std::size_t WorkBytes(std::size_t glyphs) noexcept {
    return glyphs <= kMostGlyphs ? glyphs * (glyphs + 2) : 0;
  }

  // The selection begins with missing glyph 0. Sizes are 1 through 96
  // pixels per em. Work must be separate from
  // both inputs. On failure the result is empty and work is unchanged.
  [[nodiscard]] bool Prepare(std::span<const std::uint32_t> selected, std::uint16_t size, std::span<std::uint8_t> work,
                             Classes& result) const noexcept;

 private:
  // A face plan already holds the glyph numbers as little-endian words.
  friend class FacePlan;
  bool OpenWithChecksum(std::span<const std::uint8_t> bytes, std::uint32_t font, std::uint32_t glyphChecksum) noexcept;

  std::span<const std::uint8_t> sizes_;
  std::span<const std::uint8_t> firsts_;
  std::span<const std::uint8_t> seconds_;
  std::span<const std::uint8_t> starts_;
  std::span<const std::uint8_t> pairs_;
  std::uint32_t units_ = 0;
};

}  // namespace bn::draw
