#pragma once

#include <cstdint>

#include "epub/segment.h"
#include "layout/block_setting.h"
#include "layout/chapter_hyphenators.h"

// The measurements of a block's record on a page, by rules made up for the
// purpose: the answers that a ChapterPager requests (BlockSetting) where there
// is no fonts image to lay out text in (layout/face_setting.h has the answers
// for one). They go with the made-up face (layout/made_up_face.h), which
// measures text in quarters of a pixel.
// `bn-pages` lays out a chapter by them, and so does the device check for
// pages, so that a device's pages can be compared with the desktop's.
//
//   - Widths are in quarters of a pixel, as in the made-up face, and heights in
//     pixels. The reader's text size is 16 pixels.
//   - A length is the sum of its three amounts: a proportion of the reader's
//     text size, a number of pixels, and a proportion of the page's text width.
//   - The setting holds a book's spacing to the limits that it is given
//     (layout/spacing_limits.h, SpacingLimits), with the same arithmetic as the
//     setting for an image's faces.
//   - A block's lines are as wide as the page's text minus the block's left and
//     right margins, and its first line is also narrower by its indent, each
//     held to its limit (HeldSides()). A block that the book centers first
//     receives half of the room that its width leaves on each side
//     (CenteredMargins()).
//   - A line is as high as the block's line height specifies, as a multiple of
//     its text size or as a length, held to its limits (HeldLineHeight()); and
//     one and a quarter times the size where the block specifies nothing, or
//     specifies `line-height: normal` (SaysLineHeight()). In a block that is a
//     picture, where the picture comes before any text, a line is as high as
//     the picture, scaled to fit the page's width and no higher than the page;
//     as high as its declared height where its size is not known; and 100
//     pixels where neither is known.
//   - The space above a block and the space after it are the lengths that the
//     block records, never negative, and held to their limit (HeldSpace()).
//   - A run's style number for the made-up face is 1 if the run is bold, 2 if
//     it is italic and 3 if both. The hyphenator of its language breaks its
//     words (layout/chapter_hyphenators.h, HyphenateIn()), except in a heading,
//     whose words are not broken.
//   - Ending a line inside a word costs nothing.
//   - A row of a table has a gap of 32 quarters of a pixel (half the reader's
//     text size) between its columns, and no column may be narrower than a
//     tenth of the page's text. A character of a block in a cell counts as wide
//     as the average width of the letters `etaoinshrdlu` in the made-up face,
//     which the pager uses to work out a table's columns.
//   - A drop cap, which a block's record marks as dropped, is read by its size,
//     which its style item states as a proportion of the block's size: under
//     1.8 times, it is not dropped; up to four times, it stands beside two of
//     the block's lines; and above that, beside three. Those lines are narrower
//     than the block's lines after its first by the width of its characters in
//     the made-up face in its style, once for each line it stands beside, plus
//     16 for the gap between it and them; the first line's indent is not kept.
//     It is not dropped where that would leave a line narrower than a tenth of
//     the page's text.
//   - A drop cap that is a picture stands beside as many lines as the size at
//     which the book shows it calls for (DroppedPictureLines()). It is as high
//     as those lines, and those lines are narrower by the width that this
//     height gives it, in proportion to its own size, plus the same gap of 16.
//     It is not dropped where that size calls for no line, or where dropping it
//     would leave a line narrower than a tenth of the page's text.
//   - A picture among the words that does not stand on a line of its own is
//     as high as the book shows it (BookPictureSize()), since the reader's
//     text is a book's usual 16 pixels, and as wide as that height makes it in
//     proportion to its own size. It is no higher than the block's lines, and
//     no wider than the narrower of the block's first line and its other
//     lines; in a row of a table laid out side by side, no wider than its
//     cell's room less the first line's indent. Where it would be, it is
//     scaled down to fit (FitInline()). A picture whose size the chapter does
//     not record stays a character of the text around it. A drop cap replaces
//     the first line's indent, so the room beside it limits the width of
//     every picture among the block's words.

namespace bn::layout {

// The size of a page.
struct PageGeometry {
  std::uint16_t width = 1760;  // Of its text, in quarters of a pixel.
  std::uint16_t height = 760;  // In pixels.
};

class MadeUpSetting final : public BlockSetting {
 public:
  // Holds a book's spacing to `limits` on a page of `geometry`.
  explicit MadeUpSetting(const PageGeometry& geometry, const SpacingLimits& limits = {}) noexcept
      : geometry_(geometry), limits_(limits) {}

  void MeasureBlock(const epub::SegmentBlock& block, BlockMeasures& measures) noexcept override;
  void MeasureRun(const epub::SegmentBlock& block, const epub::RunStyle& run, RunMeasures& measures) noexcept override;
  void MeasureDropped(const epub::SegmentBlock& block, const Capital& capital,
                      DroppedMeasures& measures) noexcept override;
  PictureMeasures MeasurePicture(const epub::SegmentBlock& block, const DeclaredPicture& picture) noexcept override;
  InlinePicture MeasureInline(const epub::SegmentBlock& block, const DeclaredPicture& picture,
                              std::uint16_t style) noexcept override;

  // Sets which hyphenator breaks the words of each language of the current
  // chapter; until this is called, no language has one. The code that owns a
  // pager over this setting reports the change to the pager
  // (ChapterPager::Forget()).
  void HyphenateIn(const ChapterHyphenators& hyphenators) noexcept { hyphenators_ = hyphenators; }

 private:
  PageGeometry geometry_;
  SpacingLimits limits_;
  ChapterHyphenators hyphenators_;
};

}  // namespace bn::layout
