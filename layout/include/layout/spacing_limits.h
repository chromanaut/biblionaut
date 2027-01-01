#pragma once

#include <cstdint>

namespace bn::layout {

// The value of a limit that is switched off.
inline constexpr std::uint16_t kNoSpacingLimit = 65535;

// The limits on the spacing that a book requests, which often suits only a
// larger page (docs/face-setting.md, A book's spacing on a small page). The
// functions in layout/block_setting.h apply them for every BlockSetting, except
// the two limits on letter spacing, which only FaceSetting uses.
//
// kNoSpacingLimit switches off any of them except leastLineHeight, which 0
// switches off. No code may rely on a default.
struct SpacingLimits {
  // The widest margin on each side of a block, which includes the margins of
  // the blocks around it, in thousandths of the width of the page's text.
  std::uint16_t mostMargin = 150;
  // The largest indent of a first line, positive or negative, in the same unit.
  std::uint16_t mostIndent = 100;
  // The most space above a block, and the most below it, in thousandths of the
  // height of the page's text.
  std::uint16_t mostSpace = 250;
  // The least and the greatest line height that a book can specify, in
  // thousandths of the size of the block's text. Lines would overlap if their
  // height were less than that size.
  std::uint16_t leastLineHeight = 1000;
  std::uint16_t mostLineHeight = 2000;
  // The most space that `letter-spacing` can add after each character, and the
  // most that it can remove, in thousandths of the size of the run's text.
  // Letters would touch if it removed much more than the default.
  std::uint16_t mostLetterSpacing = 500;
  std::uint16_t mostLetterTightening = 50;

  bool operator==(const SpacingLimits&) const noexcept = default;
};

// Every limit switched off. HeldSides() (layout/block_setting.h) still keeps a
// tenth of the page's width for every line.
inline constexpr SpacingLimits kNoSpacingLimits{.mostMargin = kNoSpacingLimit,
                                                .mostIndent = kNoSpacingLimit,
                                                .mostSpace = kNoSpacingLimit,
                                                .leastLineHeight = 0,
                                                .mostLineHeight = kNoSpacingLimit,
                                                .mostLetterSpacing = kNoSpacingLimit,
                                                .mostLetterTightening = kNoSpacingLimit};

}  // namespace bn::layout
