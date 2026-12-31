#pragma once

#include <cstdint>

#include "draw/font.h"
#include "layout/spacing_limits.h"

namespace bn::epub {
struct BundleTotals;
}  // namespace bn::epub

namespace bn::layout {

// What the reader chooses about how a book's text is laid out: the face and
// its size, how lines are aligned, what a hyphen costs, and the limits on a
// book's spacing. layout::FaceSetting lays text out by them
// (layout/face_setting.h), and the reader's settings keep some of them on the
// card (settings/settings_file.h). This header does not include
// layout/face_setting.h, so code that only records a choice does not include
// the setting.

// An inclusive range of whole pixels per em. Empty for families that
// offer only the sizes in the installed image.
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

// "undetermined", "serif" or "sans".
const char* BodyClassName(BodyClass body) noexcept;

// How much text settles a book's body class while some of its chapters have not
// been imported: this many characters, counted as a bundle counts text by
// family class (epub::BundleTotals::classCharacters), in a serif face, a sans
// face and no named face together. Less than this can be a title page set in
// the face of the book's headings, which says nothing about the book's text.
inline constexpr std::uint64_t kBodyClassCharacters = 5000;

// The body class of a book whose imported chapters add up to `totals`: sans
// where more of their text is in a sans face than in a serif face and in no
// named face together, and otherwise serif, as for a book with no text.
// Undetermined while a chapter has not been imported and the imported chapters
// have fewer than `enough` characters of such text. So the class of a book
// that is still being imported can change as more of its chapters are
// imported; the class of a book with every chapter imported cannot.
BodyClass BodyClassOf(const epub::BundleTotals& totals, std::uint64_t enough = kBodyClassCharacters) noexcept;

// How the reader wants lines aligned where a book aligns them to the start side
// or justifies them.
enum class Justification : std::uint8_t {
  kRagged = 0,  // Aligned to the start side, including a block the book justifies.
  kAsTheBook,   // As in the book.
  kJustified,   // Justified, including a block the book aligns to the start side or sets no alignment.
};

// "ragged", "as in the book" or "justified".
const char* JustificationName(Justification justification) noexcept;

// What a setting charges the line breaker for ending lines with hyphens. The
// breaker charges each line the square of the gap at its end
// (layout/line_breaker.h), so each charge here is the gap that costs as much,
// in thousandths of the size at which the block's text is laid out. A charge
// stated so weighs the same against the gaps it saves at every size of text.
// 0 charges nothing.
struct HyphenGaps {
  // Ending a line with a hyphen, or inside an address
  // (ParagraphSettings::hyphenPenalty).
  std::uint16_t hyphen = 0;
  // Ending a line with a hyphen where the line before it ends with one too,
  // in addition (HyphenCosts::inARow).
  std::uint16_t inARow = 0;
  // Ending with a hyphen the line before a paragraph's last line, in addition
  // (HyphenCosts::beforeLastLine).
  std::uint16_t beforeLastLine = 0;

  bool operator==(const HyphenGaps&) const noexcept = default;
};

// The reader's costs of hyphens. A hyphen costs as much as a gap of about
// 0.92 em in ragged and justified lines alike: 27.5 pixels at the initial
// size of 30 pixels. Nothing more is charged for a hyphen in a row or for one
// before a paragraph's last line.
inline constexpr HyphenGaps kRaggedHyphens{.hyphen = 917, .inARow = 0, .beforeLastLine = 0};
inline constexpr HyphenGaps kJustifiedHyphens{.hyphen = 917, .inARow = 0, .beforeLastLine = 0};

// Room beside a page's text for any list's marker, for a page that is not shown
// on a panel (ReadingChoices::pageMargin).
inline constexpr std::uint16_t kAnyMargin = 65535;

// What the reader chose, the page, and what the book's text is mostly set in.
struct ReadingChoices {
  // Serif or sans. FaceSetting::Choose() treats anything else as serif.
  draw::FaceRole kind = draw::FaceRole::kSerif;
  // Local to this image. Settings store the family name, never this number.
  std::uint8_t family = 0;
  // The size that text is read at, in pixels. FaceSetting::Choose() uses the
  // nearest step.
  std::uint16_t size = 30;
  BodyClass body = BodyClass::kUndetermined;
  // The width and height of a page's text, in pixels. FaceSetting::Choose()
  // limits the width to FaceMeasure::kMostPixels.
  std::uint16_t pageWidth = 0;
  std::uint16_t pageHeight = 0;
  // How much room the panel has beside the page's text, on its left and on its
  // right, in pixels. A list's marker reaches no further than this past the
  // page's text, and the setting moves in the lines of an item whose marker
  // would reach further.
  std::uint16_t pageMargin = kAnyMargin;
  // How to align lines that the book aligns to the start side or justifies.
  Justification justification = Justification::kAsTheBook;
  // The limits on a book's spacing on the page.
  SpacingLimits spacing;
  // What ending lines with hyphens costs in a block whose lines are not
  // justified, and in one whose lines are (FaceSetting::PlaceOf()).
  HyphenGaps raggedHyphens = kRaggedHyphens;
  HyphenGaps justifiedHyphens = kJustifiedHyphens;
};

}  // namespace bn::layout
