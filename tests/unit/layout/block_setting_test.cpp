#include "layout/block_setting.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <utility>

#include "epub/segment.h"
#include "epub/style_values.h"
#include "layout/paragraph_setter.h"
#include "layout/picture_shape.h"
#include "layout/spacing_limits.h"

namespace {

using bn::epub::SegmentPicture;
using bn::epub::StyleLength;

TEST(DroppedLines, AreNoneBelowOnePointEightTimesTheTextSizeThenTwoUpToFourTimesThenThree) {
  EXPECT_EQ(bn::layout::DroppedLines(1000), 0);
  EXPECT_EQ(bn::layout::DroppedLines(1799), 0);
  EXPECT_EQ(bn::layout::DroppedLines(1800), 2);
  EXPECT_EQ(bn::layout::DroppedLines(4000), 2);
  EXPECT_EQ(bn::layout::DroppedLines(4001), 3);
  EXPECT_EQ(bn::layout::DroppedLines(65535), 3);
}

// Returns the BookPictureSize() of a picture of 100 by 200 pixels with the
// declared size `width` by `height`.
std::pair<std::uint32_t, std::uint32_t> ShownAs(const StyleLength& width, const StyleLength& height) {
  const SegmentPicture picture{.number = 0, .width = 100, .height = 200, .sized = true};
  const bn::layout::BookPicture shown =
      bn::layout::BookPictureSize({.width = width, .height = height, .file = &picture});
  return {shown.width, shown.height};
}

TEST(BookPictureSize, IsThePicturesOwnUnlessItsDocumentDeclaresOneAndKeepsItsShape) {
  using Size = std::pair<std::uint32_t, std::uint32_t>;
  const StyleLength none;
  EXPECT_EQ(ShownAs(none, none), Size(100, 200));
  // `px` is in eighths of a pixel, and `em` in 64ths of an em of 16 pixels.
  EXPECT_EQ(ShownAs({.em = 0, .px = 400, .percent = 0}, none), Size(50, 100));
  EXPECT_EQ(ShownAs(none, {.em = 192, .px = 0, .percent = 0}), Size(24, 48));
  EXPECT_EQ(ShownAs(none, {.em = 64, .px = 80, .percent = 0}), Size(13, 26));
  // The document declares both sides, and the picture fits within both.
  EXPECT_EQ(ShownAs({.em = 0, .px = 400, .percent = 0}, {.em = 0, .px = 480, .percent = 0}), Size(30, 60));
  EXPECT_EQ(ShownAs({.em = 0, .px = 160, .percent = 0}, {.em = 0, .px = 480, .percent = 0}), Size(20, 40));
  // The function ignores a percentage, a negative length, and a length that
  // rounds to 0 pixels.
  EXPECT_EQ(ShownAs({.em = 0, .px = 0, .percent = 3200}, none), Size(100, 200));
  EXPECT_EQ(ShownAs(none, {.em = -64, .px = 0, .percent = 0}), Size(100, 200));
  EXPECT_EQ(ShownAs(none, {.em = 0, .px = 3, .percent = 0}), Size(100, 200));
  EXPECT_EQ(ShownAs(none, {.em = 0, .px = 4, .percent = 0}), Size(1, 1));
}

TEST(BookPictureSize, IsNothingForAPictureWhoseSizeTheChapterDoesNotRecord) {
  const StyleLength none;
  const StyleLength declared{.em = 0, .px = 400, .percent = 0};
  const std::array<SegmentPicture, 3> pictures = {{{.number = 0, .width = 100, .height = 200, .sized = false},
                                                   {.number = 0, .width = 0, .height = 200, .sized = true},
                                                   {.number = 0, .width = 100, .height = 0, .sized = true}}};
  for (const SegmentPicture& picture : pictures) {
    const bn::layout::BookPicture shown =
        bn::layout::BookPictureSize({.width = declared, .height = none, .file = &picture});
    EXPECT_EQ(shown.width, 0U);
    EXPECT_EQ(shown.height, 0U);
  }
  EXPECT_EQ(bn::layout::BookPictureSize({.width = declared, .height = declared, .file = nullptr}).height, 0U);
}

TEST(DroppedPictureLines, AreALettersForThePicturesHeightAndNoneForAPictureWiderThanTenTimesTheText) {
  using bn::layout::DroppedPictureLines;
  // 28 pixels are 1.75 times a book's 16, and 29 are 1.81 times.
  EXPECT_EQ(DroppedPictureLines({.width = 10, .height = 28}), 0);
  EXPECT_EQ(DroppedPictureLines({.width = 10, .height = 29}), 2);
  EXPECT_EQ(DroppedPictureLines({.width = 10, .height = 64}), 2);
  EXPECT_EQ(DroppedPictureLines({.width = 10, .height = 65}), 3);
  EXPECT_EQ(DroppedPictureLines({.width = 10, .height = 4000000}), 3);
  EXPECT_EQ(DroppedPictureLines({.width = 160, .height = 75}), 3);
  EXPECT_EQ(DroppedPictureLines({.width = 161, .height = 75}), 0);
  EXPECT_EQ(DroppedPictureLines({.width = 0, .height = 0}), 0);
}

TEST(PictureStandsAlone, ForAPictureAsHighAsATwoLineDropCapOrWiderThanTenTimesTheText) {
  using bn::layout::PictureStandsAlone;
  // 28 pixels are 1.75 times a book's 16, and 29 are 1.81 times.
  EXPECT_FALSE(PictureStandsAlone({.width = 14, .height = 14}));
  EXPECT_FALSE(PictureStandsAlone({.width = 28, .height = 28}));
  EXPECT_TRUE(PictureStandsAlone({.width = 10, .height = 29}));
  EXPECT_TRUE(PictureStandsAlone({.width = 75, .height = 75}));
  EXPECT_TRUE(PictureStandsAlone({.width = 10, .height = 4000000}));
  EXPECT_FALSE(PictureStandsAlone({.width = 160, .height = 10}));
  EXPECT_TRUE(PictureStandsAlone({.width = 161, .height = 10}));
  // A picture with no size stays in its line of text.
  EXPECT_FALSE(PictureStandsAlone({.width = 0, .height = 0}));
  EXPECT_FALSE(PictureStandsAlone({.width = 0, .height = 300}));
}

TEST(FitInline, StandsAPictureOnTheBaselineOrReachesDownFromTheLinesTopKeepingItsShape) {
  using bn::layout::FitInline;
  // The line is 40 pixels high and 500 wide, its baseline is 30 below its top,
  // and the measure has 4 units to a pixel.
  const bn::layout::PictureShape shape{.across = 200, .down = 100};
  bn::layout::InlinePicture fitted = FitInline(shape, 20, 40, 30, 500, 4);
  EXPECT_TRUE(fitted.drawn);
  EXPECT_EQ(fitted.width, 40);
  EXPECT_EQ(fitted.height, 20);
  EXPECT_EQ(fitted.below, 0);
  EXPECT_EQ(fitted.style, bn::layout::PictureStyle(4 * 40));
  // A picture of 30 pixels just fits above the baseline. A higher one reaches
  // down from the line's top.
  fitted = FitInline(shape, 30, 40, 30, 500, 4);
  EXPECT_EQ(fitted.height, 30);
  EXPECT_EQ(fitted.below, 0);
  fitted = FitInline(shape, 36, 40, 30, 500, 4);
  EXPECT_EQ(fitted.width, 72);
  EXPECT_EQ(fitted.height, 36);
  EXPECT_EQ(fitted.below, 6);
  // FitInline() scales down a picture that is higher than the line.
  fitted = FitInline(shape, 50, 40, 30, 500, 4);
  EXPECT_EQ(fitted.width, 80);
  EXPECT_EQ(fitted.height, 40);
  EXPECT_EQ(fitted.below, 10);
}

TEST(FitInline, ScalesDownAPictureWiderThanItsRoomOrThanAStyleCanState) {
  using bn::layout::FitInline;
  const bn::layout::PictureShape shape{.across = 200, .down = 100};
  bn::layout::InlinePicture fitted = FitInline(shape, 30, 40, 30, 50, 4);
  EXPECT_EQ(fitted.width, 50);
  EXPECT_EQ(fitted.height, 25);
  EXPECT_EQ(fitted.style, bn::layout::PictureStyle(4 * 50));
  // A style states at most 32767 units, which are 8191 pixels of 4 units.
  fitted = FitInline({.across = 100000, .down = 1}, 1, 40, 30, 100000, 4);
  EXPECT_EQ(fitted.width, 8191);
  EXPECT_EQ(fitted.height, 1);
  EXPECT_EQ(bn::layout::PictureWidth(fitted.style), 4 * 8191);
  // Each side is at least a pixel, even in a line with no height or width.
  fitted = FitInline(shape, 0, 0, 0, 0, 4);
  EXPECT_TRUE(fitted.drawn);
  EXPECT_EQ(fitted.width, 1);
  EXPECT_EQ(fitted.height, 1);
  // The picture's shape is not known.
  EXPECT_FALSE(FitInline({}, 20, 40, 30, 500, 4).drawn);
}

// None of these limits is a default, so a test fails if the code uses the
// defaults instead.
constexpr bn::layout::SpacingLimits kLimits{
    .mostMargin = 200, .mostIndent = 50, .mostSpace = 300, .leastLineHeight = 900, .mostLineHeight = 1500};

TEST(BlockSpacing, LimitsEachMarginToItsShareOfThePageAndToNoLessThanZero) {
  // A fifth of 400 is 80, and a fifth of 433 is 86.6, which rounds down to a
  // whole unit.
  bn::layout::BlockSides held = bn::layout::HeldSides(100, -20, 0, false, 400, kLimits);
  EXPECT_EQ(held.left, 80);
  EXPECT_EQ(held.right, 0);
  EXPECT_EQ(held.firstLeft, 80);
  EXPECT_EQ(held.firstRight, 0);
  EXPECT_EQ(bn::layout::HeldSides(100, 100, 0, false, 433, kLimits).right, 86);
  EXPECT_EQ(bn::layout::HeldSides(70, 30, 0, false, 400, kLimits).left, 70);
  held = bn::layout::HeldSides(100, 100, 0, false, 0, kLimits);
  EXPECT_EQ(held.left, 0);
  EXPECT_EQ(held.right, 0);
}

TEST(BlockSpacing, TreatsABlockAsCenteredOnlyWithAWidthAndAutoMargins) {
  bn::epub::BlockStyle said;
  EXPECT_FALSE(bn::layout::IsCentered(said));
  said.breaking = bn::epub::kBreakCentred;
  EXPECT_FALSE(bn::layout::IsCentered(said));
  said.has = bn::epub::kBlockWidth;
  EXPECT_TRUE(bn::layout::IsCentered(said));
  said.breaking = 0;
  EXPECT_FALSE(bn::layout::IsCentered(said));
}

TEST(BlockSpacing, SplitsTheRoomACenteredBlockLeavesBetweenItsMargins) {
  // Margins of 20 and 60 leave 320 of 400. A block 240 wide leaves 80 of that,
  // so each margin grows by 40.
  bn::layout::SideMargins margins = bn::layout::CenteredMargins(20, 60, 240, 400);
  EXPECT_EQ(margins.left, 60);
  EXPECT_EQ(margins.right, 100);
  // The odd unit goes to the right.
  margins = bn::layout::CenteredMargins(0, 0, 397, 400);
  EXPECT_EQ(margins.left, 1);
  EXPECT_EQ(margins.right, 2);
  // A block as wide as the room, or wider, keeps its margins.
  margins = bn::layout::CenteredMargins(20, 60, 320, 400);
  EXPECT_EQ(margins.left, 20);
  EXPECT_EQ(margins.right, 60);
  margins = bn::layout::CenteredMargins(20, 60, 500, 400);
  EXPECT_EQ(margins.left, 20);
  EXPECT_EQ(margins.right, 60);
  // HeldSides() then caps the margins at their limit, here a fifth of the page,
  // so the block is never narrower than three fifths of the page.
  margins = bn::layout::CenteredMargins(0, 0, 100, 400);
  const bn::layout::BlockSides held = bn::layout::HeldSides(margins.left, margins.right, 0, false, 400, kLimits);
  EXPECT_EQ(held.left, 80);
  EXPECT_EQ(held.right, 80);
}

TEST(BlockSpacing, LimitsTheIndentSeparatelyAndMeasuresItFromTheLimitedMargin) {
  // Left to right: the limit on an indent is a twentieth of the page, 20. A
  // hanging indent reaches back at most to the edge of the page.
  EXPECT_EQ(bn::layout::HeldSides(20, 10, 15, false, 400, kLimits).firstLeft, 35);
  EXPECT_EQ(bn::layout::HeldSides(20, 10, 50, false, 400, kLimits).firstLeft, 40);
  EXPECT_EQ(bn::layout::HeldSides(500, 10, 50, false, 400, kLimits).firstLeft, 100);
  EXPECT_EQ(bn::layout::HeldSides(100, 10, -15, false, 400, kLimits).firstLeft, 65);
  EXPECT_EQ(bn::layout::HeldSides(100, 10, -50, false, 400, kLimits).firstLeft, 60);
  EXPECT_EQ(bn::layout::HeldSides(10, 10, -50, false, 400, kLimits).firstLeft, 0);
  // Right to left: the indent is at the right.
  const bn::layout::BlockSides held = bn::layout::HeldSides(20, 10, 15, true, 400, kLimits);
  EXPECT_EQ(held.firstLeft, 20);
  EXPECT_EQ(held.firstRight, 25);
  EXPECT_EQ(held.left, 20);
  EXPECT_EQ(held.right, 10);
  EXPECT_EQ(bn::layout::HeldSides(20, 10, -30, true, 400, kLimits).firstRight, 0);
}

TEST(BlockSpacing, KeepsALineAtLeastATenthOfThePageWideWithNoLimits) {
  using bn::layout::kNoSpacingLimits;
  // Margins and indents as the book sets them, within the page.
  bn::layout::BlockSides held = bn::layout::HeldSides(150, 100, 80, false, 400, kNoSpacingLimits);
  EXPECT_EQ(held.left, 150);
  EXPECT_EQ(held.right, 100);
  EXPECT_EQ(held.firstLeft, 230);
  EXPECT_EQ(held.firstRight, 100);
  // These margins would leave less than a tenth of the page, 40.
  held = bn::layout::HeldSides(300, 300, 0, false, 400, kNoSpacingLimits);
  EXPECT_EQ(held.left, 300);
  EXPECT_EQ(held.right, 60);
  held = bn::layout::HeldSides(500, 300, 0, false, 400, kNoSpacingLimits);
  EXPECT_EQ(held.left, 360);
  EXPECT_EQ(held.right, 0);
  held = bn::layout::HeldSides(100, 100, 400, false, 400, kNoSpacingLimits);
  EXPECT_EQ(held.firstLeft, 260);
  held = bn::layout::HeldSides(100, 100, 400, true, 400, kNoSpacingLimits);
  EXPECT_EQ(held.firstRight, 260);
  // A negative margin is 0, even without limits.
  EXPECT_EQ(bn::layout::HeldSides(-50, 0, 0, false, 400, kNoSpacingLimits).left, 0);
}

TEST(BlockSpacing, LimitsSpaceToItsShareOfThePagesHeightOrOnlyToItsRange) {
  EXPECT_EQ(bn::layout::HeldSpace(100, 752, kLimits), 100);
  EXPECT_EQ(bn::layout::HeldSpace(300, 752, kLimits), 225);
  EXPECT_EQ(bn::layout::HeldSpace(-5, 752, kLimits), 0);
  EXPECT_EQ(bn::layout::HeldSpace(300, 0, kLimits), 0);
  EXPECT_EQ(bn::layout::HeldSpace(5000, 752, bn::layout::kNoSpacingLimits), 5000);
  EXPECT_EQ(bn::layout::HeldSpace(70000, 752, bn::layout::kNoSpacingLimits), 65535);
  EXPECT_EQ(bn::layout::HeldSpace(-5, 752, bn::layout::kNoSpacingLimits), 0);
}

TEST(BlockSpacing, LimitsALineHeightToSharesOfTheTextSize) {
  // For a text size of 30, the limits are 27 and 45.
  const auto ofThirty = [](std::int64_t thousandths) { return ((30 * thousandths) + 500) / 1000; };
  EXPECT_EQ(bn::layout::HeldLineHeight(36, kLimits, ofThirty), 36);
  EXPECT_EQ(bn::layout::HeldLineHeight(20, kLimits, ofThirty), 27);
  EXPECT_EQ(bn::layout::HeldLineHeight(90, kLimits, ofThirty), 45);
  EXPECT_EQ(bn::layout::HeldLineHeight(-5, kLimits, ofThirty), 27);
  // The lower limit applies if it is greater than the upper limit.
  bn::layout::SpacingLimits crossed = kLimits;
  crossed.leastLineHeight = 2000;
  EXPECT_EQ(bn::layout::HeldLineHeight(36, crossed, ofThirty), 60);
  // Without limits, the book's line height applies.
  EXPECT_EQ(bn::layout::HeldLineHeight(1, bn::layout::kNoSpacingLimits, ofThirty), 1);
  EXPECT_EQ(bn::layout::HeldLineHeight(9000, bn::layout::kNoSpacingLimits, ofThirty), 9000);
}

TEST(BlockSpacing, TreatsALineHeightOfZeroInARecordAsNormal) {
  bn::epub::BlockStyle style;
  EXPECT_FALSE(bn::layout::SaysLineHeight(style));
  style.has = bn::epub::kBlockLineHeight;
  EXPECT_FALSE(bn::layout::SaysLineHeight(style));
  style.lineMultiple = 1200;
  EXPECT_TRUE(bn::layout::SaysLineHeight(style));
  style.lineMultiple = 0;
  style.lineHeight.px = 1;
  EXPECT_TRUE(bn::layout::SaysLineHeight(style));
  style.has = 0;
  EXPECT_FALSE(bn::layout::SaysLineHeight(style));
}

}  // namespace
