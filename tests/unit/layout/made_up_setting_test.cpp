#include "layout/made_up_setting.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <string_view>

#include "epub/segment.h"
#include "epub/style_values.h"
#include "layout/hyphenator.h"

namespace {

using bn::epub::BlockStyle;
using bn::epub::RunStyle;
using bn::epub::SegmentBlock;
using bn::epub::SegmentPicture;
using bn::epub::StyleLength;
using bn::layout::BlockMeasures;
using bn::layout::DroppedMeasures;
using bn::layout::MadeUpSetting;
using bn::layout::PageGeometry;
using bn::layout::RunMeasures;

BlockMeasures MeasuresOf(const BlockStyle& style, const PageGeometry& geometry = {}) {
  MadeUpSetting setting(geometry, nullptr);
  SegmentBlock block;
  block.style = style;
  BlockMeasures measures;
  setting.MeasureBlock(block, measures);
  return measures;
}

TEST(MadeUpSetting, GivesABlockThatSaysNothingTheWholePageAndALineAndAQuarterOfItsSize) {
  const BlockMeasures plain = MeasuresOf({});
  EXPECT_EQ(plain.firstWidth, 1760);
  EXPECT_EQ(plain.restWidth, 1760);
  EXPECT_EQ(plain.lineHeight, 20);  // 16 pixels, and a quarter as much again.
  EXPECT_EQ(plain.spaceBefore, 0);
  EXPECT_EQ(plain.spaceAfter, 0);
  EXPECT_EQ(plain.hyphenPenalty, 0U);

  BlockStyle large;
  large.size = 2000;
  EXPECT_EQ(MeasuresOf(large).lineHeight, 40);
}

TEST(MadeUpSetting, AddsUpTheThreeAmountsOfALength) {
  // One em is the reader's 16 pixels, whatever the block's own size: 64
  // quarters. Ten pixels are 40. A tenth of the page's 1,760 is 176.
  BlockStyle style;
  style.size = 1500;
  style.marginLeft = {.em = 64, .px = 0, .percent = 0};
  style.marginRight = {.em = 0, .px = 80, .percent = 0};
  style.indent = {.em = 0, .px = 0, .percent = 640};
  style.spaceBefore = {.em = 32, .px = 16, .percent = 0};  // Half an em and two pixels: ten pixels.
  style.spaceAfter = {.em = 0, .px = 0, .percent = 640};   // 176 quarters: 44 pixels.
  const BlockMeasures measures = MeasuresOf(style);
  EXPECT_EQ(measures.restWidth, 1760 - 64 - 40);
  EXPECT_EQ(measures.firstWidth, 1760 - 64 - 40 - 176);
  EXPECT_EQ(measures.left, 64);
  EXPECT_EQ(measures.spaceBefore, 10);
  EXPECT_EQ(measures.spaceAfter, 44);
}

TEST(MadeUpSetting, PutsHalfTheReadersSizeBetweenATablesColumnsAndNoneNarrowerThanATenthOfThePage) {
  const BlockMeasures plain = MeasuresOf({});
  EXPECT_EQ(plain.columnGap, 32);
  EXPECT_EQ(plain.narrowestColumn, 176);
}

TEST(MadeUpSetting, TakesALineHeightAsAMultipleOfTheSizeOrAsALength) {
  BlockStyle multiple;
  multiple.has = bn::epub::kBlockLineHeight;
  multiple.size = 1500;
  multiple.lineMultiple = 2000;
  EXPECT_EQ(MeasuresOf(multiple).lineHeight, 48);  // Twice 24 pixels.

  BlockStyle length;
  length.has = bn::epub::kBlockLineHeight;
  length.lineHeight = {.em = 0, .px = 240, .percent = 0};
  EXPECT_EQ(MeasuresOf(length).lineHeight, 30);

  // A length of nothing, or less, is still a line a pixel high.
  BlockStyle none;
  none.has = bn::epub::kBlockLineHeight;
  none.lineHeight = {.em = -640, .px = 0, .percent = 0};
  EXPECT_EQ(MeasuresOf(none).lineHeight, 1);
}

TEST(MadeUpSetting, HoldsWhateverABlockSaysToWhatAPageCanShow) {
  constexpr std::int16_t kMost = std::numeric_limits<std::int16_t>::max();
  constexpr std::int16_t kLeast = std::numeric_limits<std::int16_t>::min();
  for (const std::int16_t amount : {kMost, kLeast}) {
    BlockStyle style;
    style.has = bn::epub::kBlockLineHeight;
    style.size = 65535;
    style.lineMultiple = 65535;
    const StyleLength length{.em = amount, .px = amount, .percent = amount};
    style.marginLeft = length;
    style.marginRight = length;
    style.indent = length;
    style.spaceBefore = length;
    style.spaceAfter = length;
    for (const std::uint16_t width : {std::uint16_t{40}, std::uint16_t{1760}, std::uint16_t{65535}}) {
      const BlockMeasures measures = MeasuresOf(style, {.width = width, .height = 760});
      EXPECT_GE(measures.restWidth, width / 10);
      EXPECT_LE(measures.restWidth, width);
      EXPECT_GE(measures.firstWidth, width / 10);
      EXPECT_LE(measures.firstWidth, width);
      EXPECT_GE(measures.lineHeight, 1);
      if (amount < 0) {
        EXPECT_EQ(measures.spaceBefore, 0);
        EXPECT_EQ(measures.spaceAfter, 0);
      }
    }
  }
}

TEST(MadeUpSetting, NumbersARunsStyleByItsWeightAndSlantAndGivesItTheOneTable) {
  bn::layout::Hyphenator table;
  MadeUpSetting setting({}, &table);
  const SegmentBlock block;
  RunMeasures measures;
  setting.MeasureRun(block, RunStyle{}, measures);
  EXPECT_EQ(measures.style, 0);
  EXPECT_EQ(measures.hyphenator, &table);
  setting.MeasureRun(block, RunStyle{.bits = bn::epub::kTextBold}, measures);
  EXPECT_EQ(measures.style, 1);
  setting.MeasureRun(block, RunStyle{.bits = bn::epub::kTextItalic, .language = 3}, measures);
  EXPECT_EQ(measures.style, 2);
  EXPECT_EQ(measures.hyphenator, &table);
  setting.MeasureRun(block, RunStyle{.bits = static_cast<std::uint16_t>(bn::epub::kTextBold | bn::epub::kTextItalic)},
                     measures);
  EXPECT_EQ(measures.style, 3);

  setting.UseHyphenator(nullptr);
  setting.MeasureRun(block, RunStyle{}, measures);
  EXPECT_EQ(measures.hyphenator, nullptr);
}

TEST(MadeUpSetting, GivesTheRunsOfAHeadingNoTable) {
  bn::layout::Hyphenator table;
  MadeUpSetting setting({}, &table);
  SegmentBlock heading;
  heading.kind = static_cast<std::uint8_t>(bn::epub::SegmentBlockKind::kHeading);
  heading.level = 2;
  RunMeasures measures;
  measures.hyphenator = &table;
  setting.MeasureRun(heading, RunStyle{}, measures);
  EXPECT_EQ(measures.hyphenator, nullptr);
  SegmentBlock paragraph;
  paragraph.kind = static_cast<std::uint8_t>(bn::epub::SegmentBlockKind::kParagraph);
  setting.MeasureRun(paragraph, RunStyle{}, measures);
  EXPECT_EQ(measures.hyphenator, &table);
}

DroppedMeasures DroppedOf(std::uint16_t size, std::string_view capital, const BlockStyle& style = {},
                          std::uint16_t bits = 0) {
  MadeUpSetting setting({}, nullptr);
  SegmentBlock block;
  block.style = style;
  DroppedMeasures measures{.lines = 9, .width = 9};
  setting.MeasureDropped(block, RunStyle{.bits = bits, .size = size}, capital, measures);
  return measures;
}

TEST(MadeUpSetting, ReadsACapitalsSizeAsTwoLinesOrThreeOrNone) {
  // Under 1.8 times its block's text, it is not dropped.
  EXPECT_EQ(DroppedOf(1000, "T").lines, 0);
  EXPECT_EQ(DroppedOf(1799, "T").lines, 0);
  EXPECT_EQ(DroppedOf(1799, "T").width, 0);
  // Up to four times, beside two lines; over that, beside three.
  EXPECT_EQ(DroppedOf(1800, "T").lines, 2);
  EXPECT_EQ(DroppedOf(4000, "T").lines, 2);
  EXPECT_EQ(DroppedOf(4001, "T").lines, 3);
  EXPECT_EQ(DroppedOf(65535, "T").lines, 3);
}

TEST(MadeUpSetting, MakesTheLinesBesideACapitalNarrowerByItsCharactersOnceForEachLine) {
  // A capital is 44 in the made-up face: twice that and 16, and three
  // times that and 16.
  EXPECT_EQ(DroppedOf(3000, "T").width, 44 + 44 + 16);
  EXPECT_EQ(DroppedOf(5000, "T").width, 44 + 44 + 44 + 16);
  // A wide one is 54; and each style after the first is 4 wider.
  EXPECT_EQ(DroppedOf(3000, "W").width, 54 + 54 + 16);
  EXPECT_EQ(DroppedOf(3000, "T", {}, bn::epub::kTextBold | bn::epub::kTextItalic).width, 56 + 56 + 16);
  // A quotation mark of three bytes is 40, and the letter after it 44.
  EXPECT_EQ(DroppedOf(3000, "\xE2\x80\x9CT").width, (2 * (40 + 44)) + 16);
  // A capital of nothing is the space alone.
  EXPECT_EQ(DroppedOf(3000, "").width, 16);
}

TEST(MadeUpSetting, DoesNotDropACapitalThatWouldLeaveALineNarrowerThanATenthOfThePage) {
  // A block 280 wide: a capital 104 wide leaves 176, a tenth of the page;
  // and in a block 279 wide, less than that.
  BlockStyle style;
  style.marginLeft = {.em = 0, .px = 2 * (1760 - 280), .percent = 0};
  EXPECT_EQ(DroppedOf(3000, "T", style).lines, 2);
  style.marginLeft.px = 2 * (1760 - 276);
  EXPECT_EQ(DroppedOf(3000, "T", style).lines, 0);
  EXPECT_EQ(DroppedOf(3000, "T", style).width, 0);
  // The first line's indent does not count: the first line loses it.
  style.marginLeft.px = 2 * (1760 - 400);
  EXPECT_EQ(DroppedOf(3000, "T", style).lines, 2);
  style.indent = {.em = 0, .px = 2 * 124, .percent = 0};
  EXPECT_EQ(DroppedOf(3000, "T", style).lines, 2);
}

TEST(MadeUpSetting, MakesAPictureFitThePageOrTakesItAsItIsDeclared) {
  MadeUpSetting setting({}, nullptr);  // A page 440 pixels wide and 760 high.
  const SegmentBlock block;
  const StyleLength none;
  // Narrower than the page: as high as it is.
  const SegmentPicture small{.number = 1, .width = 300, .height = 200, .sized = true};
  EXPECT_EQ(setting.PictureHeight(block, none, none, &small), 200);
  // Wider: made to fit, and its height with it.
  const SegmentPicture wide{.number = 1, .width = 880, .height = 440, .sized = true};
  EXPECT_EQ(setting.PictureHeight(block, none, none, &wide), 220);
  // Never higher than the page.
  const SegmentPicture tall{.number = 1, .width = 100, .height = 5000, .sized = true};
  EXPECT_EQ(setting.PictureHeight(block, none, none, &tall), 760);
  // Of a size that could not be read, or of which the chapter says
  // nothing: as it is declared, or 100 pixels.
  const SegmentPicture unsized{.number = 1, .width = 0, .height = 0, .sized = false};
  const StyleLength declared{.em = 0, .px = 2400, .percent = 0};
  EXPECT_EQ(setting.PictureHeight(block, none, declared, &unsized), 300);
  EXPECT_EQ(setting.PictureHeight(block, none, declared, nullptr), 300);
  EXPECT_EQ(setting.PictureHeight(block, none, none, nullptr), 100);
  const StyleLength less{.em = -64, .px = 0, .percent = 0};
  EXPECT_EQ(setting.PictureHeight(block, none, less, nullptr), 100);
}

}  // namespace
