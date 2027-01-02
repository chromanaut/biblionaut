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

// The chapter pager (layout/chapter_pager.h) gets every measure of a block from
// a setting, which implements BlockSetting, below. FaceSetting measures in the
// faces of a fonts image, and MadeUpSetting in the made-up face.
//
// This header also holds the rules that the settings share: how many lines are
// beside a drop cap, how large a book shows a picture, and how to limit a
// book's spacing on a small page. docs/chapter-pager.md and
// docs/face-setting.md explain them.

// The measures of a block on a page. Widths are in the unit of the setting's
// TextMeasure, and heights and spaces are in the unit of the page's height.
struct BlockMeasures {
  // The width of the block's first line, and of each later line.
  std::uint16_t firstWidth = 0;
  std::uint16_t restWidth = 0;
  std::uint16_t lineHeight = 0;
  // The space above the block's first line, and below its last.
  std::uint16_t spaceBefore = 0;
  std::uint16_t spaceAfter = 0;
  // The costs of hyphens (ParagraphSettings).
  std::uint32_t hyphenPenalty = 0;
  HyphenCosts hyphenCosts;
  // The left edge of the block's lines after the first, from the left edge of
  // the page's text.
  std::uint16_t left = 0;
  // For the first block of a table row: the gap between two columns, and the
  // least width of a column. ShareColumns() (layout/table_columns.h) can halve
  // both if the table's words do not fit. If it fails because the columns would
  // be too narrow, the pager lays out the row's blocks one below another.
  std::uint16_t columnGap = 0;
  std::uint16_t narrowestColumn = 0;
  // The width of the page's text, which a table's columns share.
  std::uint16_t pageWidth = 0;
  // For the first block of a table row: the approximate width of a character,
  // which converts the sizes of the columns (epub::SegmentColumn) to widths. It
  // must be the same for every block in a cell, whatever the block's text size,
  // so that the columns of all rows line up. 0 makes the columns even.
  std::uint16_t characterWidth = 0;
};

// A picture in a block, as the book describes it.
struct DeclaredPicture {
  // The size that the document declares.
  epub::StyleLength width = {};
  epub::StyleLength height = {};
  // The chapter's record of the picture's file, or null if it has none.
  const epub::SegmentPicture* file = nullptr;
  // Whether the picture is on the block's first line, which has the indent.
  bool firstLine = true;
  // In a table row laid out side by side: the width of the block's lines in the
  // cell (ChapterLine::room), in the measure's unit. 0 elsewhere.
  std::uint16_t cellRoom = 0;
  // In a block with a drop cap: the width of the lines beside the drop cap, in
  // the measure's unit. An inline picture of the block is never wider. 0 in any
  // other block.
  std::uint16_t besideRoom = 0;
};

// The line of a picture that is on a line of its own.
struct PictureMeasures {
  std::uint16_t height = 0;
  // Whether the picture, at that height, is too wide for the cell
  // (DeclaredPicture::cellRoom).
  bool widerThanCell = false;
};

// An inline picture that shares its line with text
// (BlockSetting::MeasureInline()).
struct InlinePicture {
  // False if the chapter does not record the picture's size. The picture's byte
  // then stays in the style of the text around it.
  bool drawn = false;
  // The style in which the setter measures the picture's byte (PictureStyle()).
  // It carries the picture's width in the measure's unit.
  std::uint16_t style = 0;
  // The size in pixels, and how far the picture's bottom edge is below the
  // baseline.
  std::uint16_t width = 0;
  std::uint16_t height = 0;
  std::uint16_t below = 0;
};

// Fits a picture of `shape` into a line that is `lineHeight` pixels high, with
// the baseline `baseline` pixels below its top and room for `room` pixels of
// width. `height` is the height in pixels at which the setting would show the
// picture, and `units` is the number of the measure's units in a pixel.
//
// The picture keeps its shape. FitInline() scales it down if it is higher than
// the line, wider than the room, or wider than a style can state
// (kWidestPicture). Each side is at least 1 pixel. The picture's bottom edge is
// on the baseline if the picture fits above it. Otherwise the picture's top is
// at the line's top. `drawn` is false if the shape is not known.
InlinePicture FitInline(const PictureShape& shape, std::int64_t height, std::int64_t lineHeight, std::int64_t baseline,
                        std::int64_t room, std::uint16_t units) noexcept;

// The drop cap of a block: its first characters, or a picture that comes before
// them (a decorated initial).
struct Capital {
  // The characters, and the style item that applies to them, or an empty style.
  std::string_view letters = "";
  epub::RunStyle run = {};
  // The picture, or none. If this is set, `letters` is empty.
  std::optional<DeclaredPicture> picture = std::nullopt;
};

// The space that a block's drop cap needs on a page.
struct DroppedMeasures {
  // How many of the block's first lines are beside the drop cap. The pager uses
  // at most ChapterPager::kMostBeside. If this is 0, the pager lays out the
  // drop cap as ordinary text, or as any other picture.
  std::uint8_t lines = 0;
  // How much narrower those lines are, in the measure's unit: the width of the
  // drop cap and of the gap after it.
  std::uint16_t width = 0;
};

// Returns how many lines are beside a drop cap of `size` (RunStyle::size): 0
// below 1.8 times the block's text size, 2 up to 4 times, and 3 above that. The
// book chose the size for its own face and line spacing, which the reader's
// settings replace, so this function uses the size only to choose a number of
// lines.
std::uint8_t DroppedLines(std::uint16_t size) noexcept;

// The default text size of a book, in CSS pixels. Books size their pictures to
// match text of this size.
inline constexpr std::uint32_t kBookTextPixels = 16;

// The size at which a book shows a picture, in CSS pixels.
struct BookPicture {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

// Returns the size that the document declares, or the size of the picture's own
// pixels if the document declares none. The picture keeps its shape, and fits
// within both lengths if the document declares both. An em counts as
// kBookTextPixels, and the function ignores a percentage. Both sides are 0 if
// the chapter does not record the picture's own size.
BookPicture BookPictureSize(const DeclaredPicture& picture) noexcept;

// The widest picture that can be a drop cap, in CSS pixels. A wider picture at
// the start of a paragraph is an illustration with text beside it.
inline constexpr std::uint32_t kWidestDroppedPicture = 10 * kBookTextPixels;

// Returns how many lines are beside a drop cap that is a picture, from its
// BookPictureSize(). The number is the same as for a letter of the picture's
// height in text of kBookTextPixels (DroppedLines()). Returns 0 if the picture
// has no size or is wider than kWidestDroppedPicture.
std::uint8_t DroppedPictureLines(const BookPicture& shown) noexcept;

// Returns whether an inline picture gets a line of its own, from its
// BookPictureSize(): if it is high enough for a drop cap of two lines, or wider
// than kWidestDroppedPicture. A picture with no size stays in its line of text.
bool PictureStandsAlone(const BookPicture& shown) noexcept;

// Returns how many lines are beside a drop cap of either kind.
std::uint8_t DroppedLines(const Capital& capital) noexcept;

// The functions below limit a book's spacing, which its author wrote for a
// larger screen, to what a small page can accommodate
// (layout/spacing_limits.h). All lengths in a call must be in the same unit.

// The distance of a block's lines from each side of the page's text.
struct BlockSides {
  // For every line after the first.
  std::int64_t left = 0;
  std::int64_t right = 0;
  // For the first line.
  std::int64_t firstLeft = 0;
  std::int64_t firstRight = 0;
};

// Returns whether the book centers the block: its element has a width, and
// `auto` for both side margins (kBreakCentred).
bool IsCentered(const epub::BlockStyle& said) noexcept;

// The left and right margins of a block.
struct SideMargins {
  std::int64_t left = 0;
  std::int64_t right = 0;
};

// Returns the margins of a centered block that is `width` wide, on a page whose
// text is `pageWidth` wide. `left` and `right` are the margins of the blocks
// around it. Each margin grows by half of the space that the block leaves
// between them, and an odd unit goes to the right margin. Pass the result to
// HeldSides(), whose limits on the margins also keep a centered block from
// becoming too narrow.
SideMargins CenteredMargins(std::int64_t left, std::int64_t right, std::int64_t width, std::int64_t pageWidth) noexcept;

// Applies `limits` to a block's margins and to its first line's indent, and
// returns where the block's lines are. `left` and `right` are each the sum of
// the margins of all the blocks around the text. A negative sum counts as 0.
//
// The indent moves the first line from the limited margin at the side where
// lines start, which is the right if `fromRight`. A negative (hanging) indent
// moves it at most to the edge of the page's text.
//
// Every line is at least a tenth of the page's text wide, even without limits.
// If the margins and the indent leave less, the right margin shrinks before the
// left one, and the first line loses part of its indent.
BlockSides HeldSides(std::int64_t left, std::int64_t right, std::int64_t indent, bool fromRight, std::int64_t pageWidth,
                     const SpacingLimits& limits) noexcept;

// Applies `limits` to `space`, the space that the book specifies above or below
// a block, on a page whose text is `pageHeight` high. Returns a space from 0 to
// 65535.
std::int64_t HeldSpace(std::int64_t space, std::int64_t pageHeight, const SpacingLimits& limits) noexcept;

// Returns whether a block's record specifies a line height. The importer writes
// `line-height: normal` as a zero multiple and a zero length. This function
// returns false for it, and the setting then chooses the height.
bool SaysLineHeight(const epub::BlockStyle& said) noexcept;

// Applies `limits` to the line height `said`, and returns the result. If the
// least height is more than the most, the least applies. `ofSize(thousandths)`
// must return that many thousandths of the block's text size, in the unit of
// `said`.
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

// The measures of a run: its style number in the TextMeasure, and the
// hyphenator for its words, or null.
struct RunMeasures {
  std::uint16_t style = 0;
  Hyphenator* hyphenator = nullptr;
};

// Measures the blocks of a chapter for the pager.
//
// A setting may keep state for the block that the pager is laying out, because
// the pager makes its requests in this order:
//
//   1. MeasureBlock() for the previous block, if the pager does not remember
//      the space after that block. It requests nothing else of that block.
//   2. MeasureBlock() for the block.
//   3. MeasureRun() with an empty style, and then at each style item.
//   4. MeasureDropped(), if the block's record states that it begins with a
//      drop cap. This comes after any style item before the drop cap, and
//      before the style items after it.
//
// The pager measures no other block until it finishes or abandons this one.
class BlockSetting {
 public:
  virtual void MeasureBlock(const epub::SegmentBlock& block, BlockMeasures& measures) noexcept = 0;
  virtual void MeasureRun(const epub::SegmentBlock& block, const epub::RunStyle& run,
                          RunMeasures& measures) noexcept = 0;
  // Returns whether the setting may choose another face for the block once it
  // has the block's whole text. The pager and the code that draws the page both
  // check this before they use any of the text, and then call
  // MeasureParagraph().
  virtual bool WantsParagraph(const epub::SegmentBlock&) const noexcept { return false; }
  // Chooses a face for the block's whole text, if all of it is in one style.
  // Writes the style number and the measures that depend on the face, and
  // returns true. Returns false, and leaves both unchanged, if the style from
  // MeasureRun() applies.
  virtual bool MeasureParagraph(const epub::SegmentBlock&, std::string_view, std::uint16_t&, BlockMeasures&) noexcept {
    return false;
  }
  virtual void MeasureDropped(const epub::SegmentBlock& block, const Capital& capital,
                              DroppedMeasures& measures) noexcept = 0;
  // Measures a picture that is on a line of its own.
  virtual PictureMeasures MeasurePicture(const epub::SegmentBlock& block, const DeclaredPicture& picture) noexcept = 0;
  // Measures an inline picture that shares its line with text. `style` is the
  // style number of the text around it, from MeasureRun(). The code that draws
  // the page must make the same requests for the block first, so that it gets
  // the same result as the pager.
  virtual InlinePicture MeasureInline(const epub::SegmentBlock& block, const DeclaredPicture& picture,
                                      std::uint16_t style) noexcept = 0;
  // Returns the number of calls that ended the current block, such as calls of
  // MeasureBlock(). The pager uses this number to detect that other code has used
  // the setting between two pages. A setting that only one pager uses can return
  // 0.
  virtual std::uint32_t Uses() const noexcept { return 0; }
  std::uint16_t PictureHeight(const epub::SegmentBlock& block, const DeclaredPicture& picture) noexcept {
    return MeasurePicture(block, picture).height;
  }

 protected:
  ~BlockSetting() = default;  // Never destroyed through the interface.
};

}  // namespace bn::layout
