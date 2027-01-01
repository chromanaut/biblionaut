#pragma once

#include <cstdint>

#include "epub/segment.h"
#include "layout/block_setting.h"
#include "layout/chapter_hyphenators.h"

namespace bn::layout {

// The size of a page's text.
struct PageGeometry {
  std::uint16_t width = 1760;  // In quarters of a pixel.
  std::uint16_t height = 760;  // In pixels.
};

// Measures the blocks of a chapter for the pager without a fonts image, by
// simple rules, in the made-up face (layout/made_up_face.h). docs/pages.md
// lists the rules (Measuring without fonts).
//
// Widths are in quarters of a pixel, heights are in pixels, and the reader's
// text size is always 16 pixels. `bn-pages` and the pages check both use this
// setting, so a device's pages can be compared with the desktop's. For text in
// real faces, use FaceSetting (layout/face_setting.h).
class MadeUpSetting final : public BlockSetting {
 public:
  // `limits` applies to the book's spacing.
  explicit MadeUpSetting(const PageGeometry& geometry, const SpacingLimits& limits = {}) noexcept
      : geometry_(geometry), limits_(limits) {}

  void MeasureBlock(const epub::SegmentBlock& block, BlockMeasures& measures) noexcept override;
  void MeasureRun(const epub::SegmentBlock& block, const epub::RunStyle& run, RunMeasures& measures) noexcept override;
  void MeasureDropped(const epub::SegmentBlock& block, const Capital& capital,
                      DroppedMeasures& measures) noexcept override;
  PictureMeasures MeasurePicture(const epub::SegmentBlock& block, const DeclaredPicture& picture) noexcept override;
  InlinePicture MeasureInline(const epub::SegmentBlock& block, const DeclaredPicture& picture,
                              std::uint16_t style) noexcept override;

  // Sets the hyphenator for each language of the chapter. Without this call,
  // the setter breaks no words. If a pager uses this setting, call
  // ChapterPager::Forget() after the change.
  void HyphenateIn(const ChapterHyphenators& hyphenators) noexcept { hyphenators_ = hyphenators; }

 private:
  PageGeometry geometry_;
  SpacingLimits limits_;
  ChapterHyphenators hyphenators_;
};

}  // namespace bn::layout
