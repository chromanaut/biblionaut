#include "layout/made_up_setting.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>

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
  EXPECT_EQ(measures.spaceBefore, 10);
  EXPECT_EQ(measures.spaceAfter, 44);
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
