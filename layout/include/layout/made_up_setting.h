#pragma once

#include <cstdint>
#include <string_view>

#include "epub/segment.h"
#include "epub/style_values.h"
#include "layout/chapter_hyphenators.h"
#include "layout/chapter_pager.h"

// What a block's record comes to on a page, by rules made up for the
// purpose: the answers a ChapterPager asks for (BlockSetting) where there
// is no fonts image to set text in (layout/face_setting.h has the answers
// for one). They go with the made-up face (layout/made_up_face.h), which
// measures text in quarters of a pixel.
// `bn-pages` sets a chapter by them, and so does the device check for
// pages, so that a device's pages can be set beside the desktop's.
//
//   - Widths are in quarters of a pixel, as the made-up face has them, and
//     heights in pixels. The reader's text size is 16 pixels.
//   - A length is its three amounts added: so much of the reader's text
//     size, so many pixels, and so much of the page's text width.
//   - A book's spacing is held to the limits the setting is given
//     (layout/chapter_pager.h, SpacingLimits), by the same arithmetic as in
//     an image's faces.
//   - A block's lines are as wide as the page's text less its margins to
//     left and right, and its first line less its indent as well, each
//     held to its limit (HeldSides()). A block that the book centers first
//     gets half of the room its width leaves on each side
//     (CenteredMargins()).
//   - A line is as high as the block's line height says, a multiple of its
//     text size or a length, held to its limits (HeldLineHeight()); and one
//     and a quarter times the size where the block says nothing, or says
//     `line-height: normal` (SaysLineHeight()). In a block that is a picture,
//     where the picture comes before any text, a line is as high as the
//     picture, made to fit the page's width and at the most its height; as
//     high as it is declared where its size is not known; and 100 pixels
//     where neither is said.
//   - The space above a block and the space after it are the lengths the
//     block gives, never less than nothing and held to their limit
//     (HeldSpace()).
//   - A run's style, to the made-up face, is 1 if it is bold, 2 if it is
//     italic and 3 if both; and its words are broken by the hyphenator of
//     its language (layout/chapter_hyphenators.h, HyphenateIn()), but a
//     heading's, which are not.
//   - Ending a line inside a word costs nothing.
//   - A row of a table has 32 quarters (half the reader's text size)
//     between its columns, none of which may be narrower than a tenth of
//     the page's text; and a character of a block in a cell is as wide as
//     the letters `etaoinshrdlu` are in the made-up face, on the average,
//     which is what the pager makes a table's columns of.
//   - A capital that a block's record says is dropped is read by its size,
//     which its style item gives as so much of the block's: under 1.8
//     times, it is not dropped; up to four times, it stands beside two of
//     the block's lines; and over that, beside three. Those lines are
//     narrower by its characters as the made-up face has them in its
//     style, once for each line it stands beside, and by 16 more, which is
//     the space between it and them, from the width of the block's lines
//     after its first: the first line's indent is not kept. It is not
//     dropped where that would leave a line narrower than a tenth of the
//     page's text.

namespace bn::layout {

// What a page is set to.
struct PageGeometry {
  std::uint16_t width = 1760;  // Of its text, in quarters of a pixel.
  std::uint16_t height = 760;  // In pixels.
};

class MadeUpSetting final : public BlockSetting {
 public:
  // A book's spacing is held to `limits` on a page of `geometry`.
  explicit MadeUpSetting(const PageGeometry& geometry, const SpacingLimits& limits = {}) noexcept
      : geometry_(geometry), limits_(limits) {}

  void MeasureBlock(const epub::SegmentBlock& block, BlockMeasures& measures) noexcept override;
  void MeasureRun(const epub::SegmentBlock& block, const epub::RunStyle& run, RunMeasures& measures) noexcept override;
  void MeasureDropped(const epub::SegmentBlock& block, const epub::RunStyle& run, std::string_view capital,
                      DroppedMeasures& measures) noexcept override;
  std::uint16_t PictureHeight(const epub::SegmentBlock& block, const epub::StyleLength& width,
                              const epub::StyleLength& height, const epub::SegmentPicture* picture) noexcept override;

  // Which hyphenator breaks the words of each of the languages of the
  // chapter in hand: none for any, until this is told. Whoever has a pager
  // over this tells it that the setting has changed (ChapterPager::Forget()).
  void HyphenateIn(const ChapterHyphenators& hyphenators) noexcept { hyphenators_ = hyphenators; }

 private:
  PageGeometry geometry_;
  SpacingLimits limits_;
  ChapterHyphenators hyphenators_;
};

}  // namespace bn::layout
