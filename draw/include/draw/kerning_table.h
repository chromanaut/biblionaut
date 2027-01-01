#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace bn::draw {

// Reads the kerning of a built-in face, which bn-builtin-pack writes in font
// units, and prepares the pairs of a few selected glyphs at one size.
//
// The image is, with every number little-endian:
//
//   - a header: kMagic, the CRC-32 of the font file, the CRC-32 of the face's
//     glyph numbers, 16-bit counts of first glyphs, second glyphs, rows, and
//     columns, the units per em, and at kSizesAt a bit for each size at which
//     the kerning fits;
//   - the first glyphs, then the second glyphs: a 16-bit index in the face
//     and a 16-bit class for each;
//   - the 32-bit start of each row, and the end of the last;
//   - the pairs: a 16-bit column and a signed 32-bit adjustment;
//   - a CRC-32 of everything before it.
//
// The table borrows the image and allocates nothing (docs/fonts.md, Fitting a
// paragraph in the workspace).
class KerningTable {
 public:
  static constexpr std::uint32_t kMagic = 0x014B4E42;  // BNK, version 1
  static constexpr std::size_t kSizesAt = 24;
  static constexpr std::size_t kHeaderBytes = 36;
  static constexpr std::uint16_t kLargestSize = (kHeaderBytes - kSizesAt) * 8;
  static constexpr std::size_t kMostGlyphs = 64;

  static std::uint32_t GlyphChecksum(std::span<const std::uint32_t> glyphs) noexcept;

  // Opens an image that was made for the font with the checksum `font` and for
  // `glyphs`, the glyph number in the file for each index in the face. `bytes`
  // must stay readable and unchanged. A failure closes the table.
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

  // Returns the workspace that Prepare() needs, which also holds the result,
  // or zero for more glyphs than kMostGlyphs.
  static constexpr std::size_t WorkBytes(std::size_t glyphs) noexcept {
    return glyphs <= kMostGlyphs ? glyphs * (glyphs + 2) : 0;
  }

  // Fills `result` for the glyphs of a paragraph at `size` pixels per em.
  // `selected` holds indices in the face, and begins with zero, the missing
  // glyph. `work` must not overlap `selected` or the image. A failure empties
  // `result` and does not change `work`.
  [[nodiscard]] bool Prepare(std::span<const std::uint32_t> selected, std::uint16_t size, std::span<std::uint8_t> work,
                             Classes& result) const noexcept;

 private:
  // A plan stores the glyph numbers in the order and the form that their
  // checksum covers, so FacePlan computes that checksum itself.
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
