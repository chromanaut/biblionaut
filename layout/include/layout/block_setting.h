#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "epub/segment.h"
#include "epub/style_values.h"
#include "layout/line_breaker.h"
#include "layout/picture_shape.h"
#include "layout/spacing_limits.h"

namespace bn::layout {

class Hyphenator;

// What the pager asks of the code that knows how a book should look
// (BlockSetting, below), the measures in which that code answers, and the rules
// that every setting shares, so that each setting reads a block's record the
// same way: how many lines a drop cap stands beside, how large a book shows a
// picture, and how a book's spacing is held to a small page. The pager
// (layout/chapter_pager.h) queries a setting, and layout::FaceSetting and
// layout::MadeUpSetting are the settings.

// What a block's record means on a page. Widths are in the measure's unit,
// and heights and spaces are in the unit of the page's height.
struct BlockMeasures {
  // How wide the block's first line may be, and every line after it.
  std::uint16_t firstWidth = 0;
  std::uint16_t restWidth = 0;
  std::uint16_t lineHeight = 0;
  // The space above the block's first line, and below its last.
  std::uint16_t spaceBefore = 0;
  std::uint16_t spaceAfter = 0;
  // What ending a line inside a word costs, and what lines that end with
  // hyphens cost besides (ParagraphSettings).
  std::uint32_t hyphenPenalty = 0;
  HyphenCosts hyphenCosts;
  // Where the block's lines after its first begin, measured from the side
  // of the page that lines are measured from, in the measure's unit; and,
  // for the first block of a row of a table, the gap between the row's
  // columns and how narrow the columns may be, if they were even, before the
  // pager lays out the row in order.
  std::uint16_t left = 0;
  std::uint16_t columnGap = 0;
  std::uint16_t narrowestColumn = 0;
  // The width of the page's text, which is the width of the lines of a
  // block with no margins. A table's columns share this width.
  std::uint16_t pageWidth = 0;
  // For the first block of a row of a table: the approximate width of a
  // character of the reader's text, in the measure's unit. The table's columns
  // are measured in characters (epub::SegmentColumn). It is the same for every
  // block in a cell, whatever the block's size: with another width, a row would
  // have other columns than the rows around it. 0 shares the columns evenly.
  std::uint16_t characterWidth = 0;
};

// A picture in a block, as the book describes it.
struct DeclaredPicture {
  // Its size as the document declares it.
  epub::StyleLength width = {};
  epub::StyleLength height = {};
  // What the chapter records about its file, or null if it records nothing.
  const epub::SegmentPicture* file = nullptr;
  // Whether the line holding the picture takes the block's first-line indent.
  bool firstLine = true;
  // In a row of a table laid out side by side, how wide its cell lets the
  // block's lines be (ChapterLine::room, in the measure's unit); 0 elsewhere.
  std::uint16_t cellRoom = 0;
  // In a block whose drop cap is dropped, how wide the lines beside the
  // capital are, in the measure's unit; 0 in any other block. A picture
  // among the block's words is no wider than that.
  std::uint16_t besideRoom = 0;
};

// A picture's line on the page and whether drawing it at that height
// would take more room than the cell allows.
struct PictureMeasures {
  std::uint16_t height = 0;
  bool widerThanCell = false;
};

// A picture among the words that does not stand on a line of its own, as it is
// drawn in its line (BlockSetting::MeasureInline()).
struct InlinePicture {
  // Whether it is drawn. It is not where the chapter records no size for it,
  // and its byte then stays in the style of the text around it.
  bool drawn = false;
  // The style that the setter measures its byte in (PictureStyle()), which
  // carries its width in the measure's unit.
  std::uint16_t style = 0;
  // Its width and height, and how far below the line's baseline its foot is,
  // in pixels.
  std::uint16_t width = 0;
  std::uint16_t height = 0;
  std::uint16_t below = 0;
};

// How a picture of `shape` fits a line, for a setting with `units` of its
// measure to a pixel, where the setting shows it `height` pixels high, and
// the line is `lineHeight` pixels high, with its baseline `baseline` pixels
// below its top and `room` pixels wide. The picture keeps its shape, and is no
// higher than the line and no wider than the room, nor than the widest picture
// that a style can stand for: where it would be, it is scaled down to fit. It
// stands on the baseline where it is no higher than the line is above the
// baseline, and reaches down from the line's top where it is higher. Its width
// and height are whole pixels, and at least 1. It is not drawn where its
// shape is not known.
InlinePicture FitInline(const PictureShape& shape, std::int64_t height, std::int64_t lineHeight, std::int64_t baseline,
                        std::int64_t room, std::uint16_t units) noexcept;

// The drop cap that a block begins with: the block's first characters, or a
// picture that comes before them (a decorated initial).
struct Capital {
  // Its characters, and the style item they stand under, or an empty one.
  std::string_view letters = "";
  epub::RunStyle run = {};
  // The picture, for a drop cap that is one. It then has no characters.
  std::optional<DeclaredPicture> picture = std::nullopt;
};

// What a block's drop cap needs on a page.
struct DroppedMeasures {
  // How many of the block's first lines stand beside it. With none, the
  // pager does not drop it, and the setter lays it out in the line. The
  // pager uses no more than ChapterPager::kMostBeside
  // (layout/chapter_pager.h).
  std::uint8_t lines = 0;
  // How much narrower the capital makes those lines: the capital and the
  // space between it and them, in the measure's unit.
  std::uint16_t width = 0;
};

// How many lines a drop cap stands beside, by its size, which a run's style
// states in thousandths of its block's size: none under 1.8 times, which is a
// first letter set larger and not dropped; two up to four times; and three
// above that. A book chose the size for its own face and its own line
// spacing, which the reader's face and spacing replace, so this function
// reads the size as a count of lines and not as a size.
std::uint8_t DroppedLines(std::uint16_t size) noexcept;

// The size of a book's text in CSS pixels where the book declares none, which
// is the text that a book's pictures are made to stand beside.
inline constexpr std::uint32_t kBookTextPixels = 16;

// How large a book shows a picture, in CSS pixels.
struct BookPicture {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

// The size at which a book shows a picture. It is as large as the document
// declares it, with the side that the document does not declare in proportion
// to the picture's own size. Where the document declares both, the picture
// keeps its shape and fits within both, and where it declares neither, the
// picture is as large as its own pixels. An em counts as kBookTextPixels, and
// a percentage counts for nothing. Both sides are 0 for a picture whose own
// size the chapter does not record.
BookPicture BookPictureSize(const DeclaredPicture& picture) noexcept;

// The widest picture that is a drop cap, in CSS pixels: ten times a book's
// text size. A wider picture at the start of a paragraph is an illustration
// that the book lays text out beside.
inline constexpr std::uint32_t kWidestDroppedPicture = 10 * kBookTextPixels;

// How many lines a drop cap that is a picture stands beside, by the size at
// which the book shows it (BookPictureSize()). It is as many as DroppedLines()
// returns for a letter as large as the picture is high, in a text of
// kBookTextPixels: none under 1.8 times, which is a small picture in its line;
// two up to four times; and three above that. It is none for a picture wider
// than kWidestDroppedPicture, or of no size.
std::uint8_t DroppedPictureLines(const BookPicture& shown) noexcept;

// Whether a picture among the words stands on a line of its own, by the size
// at which the book shows it (BookPictureSize()): where it is at least 1.8
// times as high as the book's text, as a drop cap of two lines is
// (DroppedPictureLines()), or wider than kWidestDroppedPicture. A smaller
// picture stays among the words, and so does a picture of no size.
bool PictureStandsAlone(const BookPicture& shown) noexcept;

// How many lines a drop cap stands beside, whichever kind it is, by the two
// rules above.
std::uint8_t DroppedLines(const Capital& capital) noexcept;

// A book's spacing is written for screens wider and higher than a reader's
// page. A setting limits it to what such a page can accommodate, by the
// limits that it receives (layout/spacing_limits.h). Every setting applies the
// arithmetic below to a book's spacing, each in whatever unit it uses for
// widths and heights.

// How far in from each side of the page's text a block's lines stand.
struct BlockSides {
  // Every line after the first, at the left and at the right.
  std::int64_t left = 0;
  std::int64_t right = 0;
  // The first line.
  std::int64_t firstLeft = 0;
  std::int64_t firstRight = 0;
};

// Whether the book centers a block: its element has a width and `auto` for
// both side margins, which the importer records as kBreakCentred and the
// width.
bool IsCentered(const epub::BlockStyle& said) noexcept;

// A block's margins to the left and to the right.
struct SideMargins {
  std::int64_t left = 0;
  std::int64_t right = 0;
};

// The margins of a block that the book centers, given the margins of the
// blocks it is inside (`left` and `right`) and its own `width`, on a page
// whose text is `pageWidth` wide, all in one unit. Each side receives half
// of the room that the margins and the width leave, and the right side also
// receives the odd unit. A block at least as wide as that room keeps its
// margins. HeldSides() then limits these margins as it limits any others,
// so the spacing limits also decide how narrow a centered block can get.
SideMargins CenteredMargins(std::int64_t left, std::int64_t right, std::int64_t width, std::int64_t pageWidth) noexcept;

// Where a block's lines stand, given its left and right margins and its
// first line's indent as the book sets them, on a page whose text is
// `pageWidth` wide, all in one unit. Each margin is limited to between zero
// and the limit's share of the page, whatever the margins of the blocks it
// is inside add up to, since a record's margins are the sum of theirs. The
// indent is limited separately to its limit's share in either direction,
// and measured from the limited margin on the side that lines start from:
// the left, or the right with `fromRight`. A hanging indent reaches back at
// most to the edge of the page's text. Whatever the limits, no line is
// narrower than a tenth of the page's text: the function keeps the left
// margin, and the first line's margin on the side that lines start from, as
// far as that allows.
BlockSides HeldSides(std::int64_t left, std::int64_t right, std::int64_t indent, bool fromRight, std::int64_t pageWidth,
                     const SpacingLimits& limits) noexcept;

// The space above or below a block, where the book specifies `space`, on a
// page whose text is `pageHeight` high: between zero and the limit's share
// of the page, and 65535 at the most.
std::int64_t HeldSpace(std::int64_t space, std::int64_t pageHeight, const SpacingLimits& limits) noexcept;

// Whether a block's record specifies how far apart its lines are. A zero
// multiple and a zero length in a record mean `line-height: normal`, which
// is how the importer writes it: lines as far apart as the face spaces
// them. That is not a height that the book specifies.
bool SaysLineHeight(const epub::BlockStyle& said) noexcept;

// How far apart a block's lines are, where the book specifies `said`,
// within the limits. `ofSize(thousandths)` returns that many thousandths of
// the size at which the block's text is laid out, in the unit of `said`,
// computed as the setting computes a book's multiple of the size. Where the
// least is further apart than the most, the result is the least.
template <typename OfSize>
constexpr std::int64_t HeldLineHeight(std::int64_t said, const SpacingLimits& limits, OfSize ofSize) noexcept {
  std::int64_t held = said;
  if (limits.mostLineHeight != kNoSpacingLimit) {
    const std::int64_t most = ofSize(limits.mostLineHeight);
    held = held < most ? held : most;
  }
  const std::int64_t least = ofSize(limits.leastLineHeight);
  return held > least ? held : least;
}

// What a run's style means: the measure's number for it, and the
// hyphenator that breaks its words, or null.
struct RunMeasures {
  std::uint16_t style = 0;
  Hyphenator* hyphenator = nullptr;
};

// What the pager requests from the code that knows how a book should look.
//
// The pager requests the measures of a block's record before those of any of
// the block's runs, and requests no other block's record until it has laid
// out the block. It may first request the record of the block before, for
// the space after that block, and then requests none of that block's runs.
// It may also first request the record of the first block of a cell of a
// table, for how wide the table's columns are. For a block whose record
// states that it begins with a drop cap, the pager requests the capital's
// measures once it knows the capital's characters, or that the capital is a
// picture: after the run with an empty style and any style item before the
// capital, and before any run after it.
class BlockSetting {
 public:
  // The measures of the block whose head this is.
  virtual void MeasureBlock(const epub::SegmentBlock& block, BlockMeasures& measures) noexcept = 0;
  // The measures of a run of the block's text. The pager requests them where
  // a block's text begins, with an empty style, and at every style item.
  virtual void MeasureRun(const epub::SegmentBlock& block, const epub::RunStyle& run,
                          RunMeasures& measures) noexcept = 0;
  // A setting can choose a different face for a complete plain paragraph.
  // Both layout and drawing ask before consuming any of its text.
  virtual bool WantsParagraph(const epub::SegmentBlock&) const noexcept { return false; }
  virtual bool MeasureParagraph(const epub::SegmentBlock&, std::string_view, std::uint16_t&, BlockMeasures&) noexcept {
    return false;
  }
  // The measures of a block's drop cap, of letters or a picture.
  virtual void MeasureDropped(const epub::SegmentBlock& block, const Capital& capital,
                              DroppedMeasures& measures) noexcept = 0;
  // The picture's height on the page and its fit in the proposed cell.
  virtual PictureMeasures MeasurePicture(const epub::SegmentBlock& block, const DeclaredPicture& picture) noexcept = 0;
  // A picture among the words that does not stand on a line of its own: the
  // style that the setter measures its byte in, and how it is drawn in its
  // line. `style` is the measure's number for the text around it, which
  // MeasureRun() gave. The code that draws the page makes the same requests
  // of the block before this one, and so receives the same answer.
  virtual InlinePicture MeasureInline(const epub::SegmentBlock& block, const DeclaredPicture& picture,
                                      std::uint16_t style) noexcept = 0;
  std::uint16_t PictureHeight(const epub::SegmentBlock& block, const DeclaredPicture& picture) noexcept {
    return MeasurePicture(block, picture).height;
  }

 protected:
  ~BlockSetting() = default;  // Never destroyed through the interface.
};

}  // namespace bn::layout
