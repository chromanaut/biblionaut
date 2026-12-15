#pragma once

#include <cstdint>

namespace bn::layout {

// The limits that hold a book's spacing to what a small page can accommodate.
// The reader's choices carry them (layout/reading_choices.h), a setting
// receives them, and every setting applies them with the same arithmetic
// (HeldSides(), HeldSpace() and HeldLineHeight() in layout/block_setting.h).
// Only the face setting applies the two on letter spacing: the made-up rules
// ignore letter spacing.

// A limit that limits nothing.
inline constexpr std::uint16_t kNoSpacingLimit = 65535;

// The limits on a book's spacing on a page. Each default is a choice that
// the reader can change, and not a rule of the code: no code assumes it.
struct SpacingLimits {
  // The furthest in that a block's margin on either side may reach, however
  // many blocks the block is inside, in thousandths of the page's text
  // width; kNoSpacingLimit for no limit. By default 15%.
  std::uint16_t mostMargin = 150;
  // The furthest that the first line's indent may move it in from the
  // margin, or out from it, in thousandths of the page's text width;
  // kNoSpacingLimit for no limit. By default 10%.
  std::uint16_t mostIndent = 100;
  // The most space above a block, and the most below it, in thousandths of
  // the page's text height; kNoSpacingLimit for no limit. By default a
  // quarter.
  std::uint16_t mostSpace = 250;
  // The closest and the furthest apart a block's lines may be, where the
  // book specifies how far, in thousandths of the size at which the block's
  // text is laid out; 0 and kNoSpacingLimit for no limit. By default the size
  // itself, so that lines do not overlap, and twice the size.
  std::uint16_t leastLineHeight = 1000;
  std::uint16_t mostLineHeight = 2000;
  // The most space that `letter-spacing` may add after each character, and
  // the most that it may take away, in thousandths of the size at which the
  // text is laid out; kNoSpacingLimit for no limit. By default half the size,
  // and a twentieth of it, beyond which letters run into one another.
  std::uint16_t mostLetterSpacing = 500;
  std::uint16_t mostLetterTightening = 50;

  bool operator==(const SpacingLimits&) const noexcept = default;
};

// Limits that limit nothing: they keep a book's spacing as it is written,
// except for what no page can show (HeldSides() in layout/block_setting.h).
inline constexpr SpacingLimits kNoSpacingLimits{.mostMargin = kNoSpacingLimit,
                                                .mostIndent = kNoSpacingLimit,
                                                .mostSpace = kNoSpacingLimit,
                                                .leastLineHeight = 0,
                                                .mostLineHeight = kNoSpacingLimit,
                                                .mostLetterSpacing = kNoSpacingLimit,
                                                .mostLetterTightening = kNoSpacingLimit};

}  // namespace bn::layout
