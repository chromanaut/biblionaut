#pragma once

#include <cstdint>

#include "draw/font.h"
#include "layout/spacing_limits.h"

namespace bn::epub {
struct BundleTotals;
}  // namespace bn::epub

namespace bn::layout {

// The choices by which layout::FaceSetting lays out a book's text
// (layout/face_setting.h, docs/face-setting.md). Code that only records a
// choice, such as the settings on the card (settings/settings_file.h), includes
// this header without the face setting.

// An inclusive range of text sizes, in whole pixels per em. It is not Valid()
// for a family that has only the sizes in the fonts image.
struct BodyRange {
  std::uint16_t first = 0;
  std::uint16_t last = 0;

  bool Valid() const noexcept { return first != 0 && first <= last; }
};

// The family class that most of a book's text is in.
enum class BodyClass : std::uint8_t {
  kUndetermined = 0,  // Too little of the book's text has been imported to tell.
  kSerif,
  kSans,
};

// "undetermined", "serif", or "sans".
const char* BodyClassName(BodyClass body) noexcept;

// The amount of text that BodyClassOf() needs until every chapter is imported,
// in the unit of epub::BundleTotals::classCharacters. The first chapters often
// hold only a title page in the typeface of the book's headings, which can
// differ from the typeface of its text.
inline constexpr std::uint64_t kBodyClassCharacters = 5000;

// Returns the body class of a book from `totals`, the sums of its imported
// chapters. The class is sans if more text is in a sans typeface than in a
// serif typeface and in no named typeface together, and otherwise serif. It is
// undetermined if a chapter has not been imported and those three kinds of text
// have fewer than `enough` characters together. The class can change until
// every chapter is imported.
BodyClass BodyClassOf(const epub::BundleTotals& totals, std::uint64_t enough = kBodyClassCharacters) noexcept;

// How to align the blocks that a book justifies or aligns to the start side:
// the left, or the right in a block read from right to left.
enum class Justification : std::uint8_t {
  kRagged = 0,  // Aligned to the start side.
  kAsTheBook,   // As in the book.
  kJustified,   // Justified, except headings that the book does not justify.
};

// "ragged", "as in the book", or "justified".
const char* JustificationName(Justification justification) noexcept;

// What the line breaker charges for lines that end with hyphens
// (layout/line_breaker.h). Each value is the gap at the end of a line that has
// the same cost, in thousandths of the size of the block's text. 0 charges
// nothing.
struct HyphenGaps {
  // For a line that ends with a hyphen, or inside a web address
  // (ParagraphSettings::hyphenPenalty).
  std::uint16_t hyphen = 0;
  // In addition, if the previous line also ends with a hyphen
  // (HyphenCosts::inARow).
  std::uint16_t inARow = 0;
  // In addition, if the next line is the paragraph's last
  // (HyphenCosts::beforeLastLine).
  std::uint16_t beforeLastLine = 0;

  bool operator==(const HyphenGaps&) const noexcept = default;
};

// The default costs in ragged and in justified lines.
inline constexpr HyphenGaps kRaggedHyphens{.hyphen = 917, .inARow = 0, .beforeLastLine = 0};
inline constexpr HyphenGaps kJustifiedHyphens{.hyphen = 917, .inARow = 0, .beforeLastLine = 0};

// A ReadingChoices::pageMargin with space for the marker of any list item, for
// a page that no panel shows.
inline constexpr std::uint16_t kAnyMargin = 65535;

// The reader's choices, the size of the page, and the book's body class.
struct ReadingChoices {
  // Serif or sans. FaceSetting::Choose() treats any other value as serif.
  draw::FaceRole kind = draw::FaceRole::kSerif;
  // The family's number in the fonts image (draw::FamilyId). Another image can
  // number its families differently, so the settings store the family's name.
  std::uint8_t family = 0;
  // The size of ordinary text, in pixels. FaceSetting::Choose() uses the
  // nearest size that the fonts have.
  std::uint16_t size = 30;
  BodyClass body = BodyClass::kUndetermined;
  // The width and height of a page's text, in pixels. FaceSetting::Choose()
  // limits the width to FaceMeasure::kMostPixels.
  std::uint16_t pageWidth = 0;
  std::uint16_t pageHeight = 0;
  // The space on each side of the page's text, in pixels, which the markers of
  // list items can use.
  std::uint16_t pageMargin = kAnyMargin;
  Justification justification = Justification::kAsTheBook;
  SpacingLimits spacing;
  // The costs of hyphens in a block that the page shows without justified
  // lines, and in a block that it shows with justified lines.
  HyphenGaps raggedHyphens = kRaggedHyphens;
  HyphenGaps justifiedHyphens = kJustifiedHyphens;
};

}  // namespace bn::layout
