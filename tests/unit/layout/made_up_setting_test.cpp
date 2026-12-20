#include "layout/made_up_setting.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

#include "epub/segment.h"
#include "epub/style_values.h"
#include "hyphen_patterns.h"
#include "layout/chapter_hyphenators.h"
#include "layout/hyphenator.h"
#include "layout/paragraph_setter.h"

namespace {

using bn::epub::BlockStyle;
using bn::epub::RunStyle;
using bn::epub::SegmentBlock;
using bn::epub::SegmentPicture;
using bn::epub::StyleLength;
using bn::layout::BlockMeasures;
using bn::layout::DeclaredPicture;
using bn::layout::DroppedMeasures;
using bn::layout::MadeUpSetting;
using bn::layout::PageGeometry;
using bn::layout::RunMeasures;

using bn::layout::kNoSpacingLimits;
using bn::layout::SpacingLimits;

// Returns a block's measurements, with its spacing limited by `limits`: by
// default by none, for tests of anything else.
BlockMeasures MeasuresOf(const BlockStyle& style, const PageGeometry& geometry = {},
                         const SpacingLimits& limits = kNoSpacingLimits) {
  MadeUpSetting setting(geometry, limits);
  SegmentBlock block;
  block.style = style;
  BlockMeasures measures;
  setting.MeasureBlock(block, measures);
  return measures;
}

TEST(MadeUpSetting, SetsABlockThatSpecifiesNothingAcrossThePageWithLinesOneAndAQuarterTimesItsSize) {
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

TEST(MadeUpSetting, SetsATablesColumnsHalfTheReadersSizeApartAndNoneNarrowerThanATenthOfThePage) {
  const BlockMeasures plain = MeasuresOf({});
  EXPECT_EQ(plain.columnGap, 32);
  EXPECT_EQ(plain.narrowestColumn, 176);
}

TEST(MadeUpSetting, ReadsALineHeightAsAMultipleOfTheSizeOrAsALength) {
  BlockStyle multiple;
  multiple.has = bn::epub::kBlockLineHeight;
  multiple.size = 1500;
  multiple.lineMultiple = 2000;
  EXPECT_EQ(MeasuresOf(multiple).lineHeight, 48);  // Twice 24 pixels.

  BlockStyle length;
  length.has = bn::epub::kBlockLineHeight;
  length.lineHeight = {.em = 0, .px = 240, .percent = 0};
  EXPECT_EQ(MeasuresOf(length).lineHeight, 30);

  // A negative length still produces a line one pixel high.
  length.lineHeight = {.em = -640, .px = 0, .percent = 0};
  EXPECT_EQ(MeasuresOf(length).lineHeight, 1);
}

TEST(MadeUpSetting, ReadsALineHeightOfZeroAsNormal) {
  // This is how the importer writes `line-height: normal`: one and a quarter
  // times the text's size, as where the block specifies nothing.
  BlockStyle normal;
  normal.has = bn::epub::kBlockLineHeight;
  EXPECT_EQ(MeasuresOf(normal).lineHeight, 20);
  normal.size = 1500;
  EXPECT_EQ(MeasuresOf(normal).lineHeight, 30);
}

// Limits for these tests alone, none of them the reader's defaults. On the page
// of 1,760 by 760, they allow margins of at most 352, indents of 88 and spaces
// of 228, and they keep lines of text of 16 pixels between 14 and 24 apart.
constexpr SpacingLimits kLimits{
    .mostMargin = 200, .mostIndent = 50, .mostSpace = 300, .leastLineHeight = 900, .mostLineHeight = 1500};

TEST(MadeUpSetting, LimitsALineHeightInProportionToTheTextsSize) {
  BlockStyle style;
  style.has = bn::epub::kBlockLineHeight;
  for (const auto& [multiple, high] :
       {std::pair<std::uint16_t, int>{600, 14}, {900, 14}, {1200, 19}, {1500, 24}, {3000, 24}, {65535, 24}}) {
    style.lineMultiple = multiple;
    EXPECT_EQ(MeasuresOf(style, {}, kLimits).lineHeight, high) << multiple;
  }
  // The setting limits a length the same way, whether it is negative or as long
  // as the page is wide. A length of zero, which means normal, is not limited.
  style.lineMultiple = 0;
  style.lineHeight = {.em = -640, .px = 0, .percent = 0};
  EXPECT_EQ(MeasuresOf(style, {}, kLimits).lineHeight, 14);
  style.lineHeight = {.em = 0, .px = 0, .percent = 6400};
  EXPECT_EQ(MeasuresOf(style, {}, kLimits).lineHeight, 24);
  style.lineHeight = {};
  EXPECT_EQ(MeasuresOf(style, {}, kLimits).lineHeight, 20);
  // For text of 24 pixels, the limits are 21 and 36; an em is still the
  // reader's 16.
  style.size = 1500;
  style.lineHeight = {.em = 64, .px = 0, .percent = 0};
  EXPECT_EQ(MeasuresOf(style, {}, kLimits).lineHeight, 21);
  style.lineHeight = {.em = 64 * 4, .px = 0, .percent = 0};
  EXPECT_EQ(MeasuresOf(style, {}, kLimits).lineHeight, 36);
  style.lineHeight = {.em = 128, .px = 0, .percent = 0};
  EXPECT_EQ(MeasuresOf(style, {}, kLimits).lineHeight, 32);
}

TEST(MadeUpSetting, LimitsEachMarginToAFractionOfThePagesWidth) {
  // A fifth of 1,760 is 352, on either side and however the margin is
  // specified.
  BlockStyle style;
  style.marginLeft = {.em = 0, .px = 0, .percent = 30 * 64};
  style.marginRight = {.em = 64 * 10, .px = 0, .percent = 0};
  BlockMeasures measures = MeasuresOf(style, {}, kLimits);
  EXPECT_EQ(measures.restWidth, 1760 - 352 - 352);
  EXPECT_EQ(measures.firstWidth, 1760 - 352 - 352);
  EXPECT_EQ(measures.left, 352);
  // A margin that totals 352 is unchanged, and so is a smaller one.
  style.marginLeft = {.em = 0, .px = 2 * 352, .percent = 0};
  style.marginRight = {.em = 0, .px = 2 * 100, .percent = 0};
  measures = MeasuresOf(style, {}, kLimits);
  EXPECT_EQ(measures.restWidth, 1760 - 352 - 100);
  EXPECT_EQ(measures.left, 352);
  // A negative margin counts as zero: it takes no width from the other margin.
  style.marginLeft = {.em = -640, .px = 0, .percent = 0};
  measures = MeasuresOf(style, {}, kLimits);
  EXPECT_EQ(measures.restWidth, 1760 - 100);
  EXPECT_EQ(measures.left, 0);
  // On another page, the limit is a fifth of that page's width: a fifth of
  // 1,000 is 200.
  style.marginLeft = {.em = 0, .px = 0, .percent = 30 * 64};
  EXPECT_EQ(MeasuresOf(style, {.width = 1000, .height = 760}, kLimits).left, 200);
}

TEST(MadeUpSetting, LimitsTheCombinedMarginsOfNestedBlocks) {
  // A quotation 40 pixels in from each side, as a browser indents one, is 160
  // quarters in. Two, one inside the other, are 320 in. Three would be 480 in,
  // and the setting limits them to 352.
  BlockStyle style;
  for (const auto& [deep, in] : {std::pair{1, 160}, std::pair{2, 320}, std::pair{3, 352}}) {
    style.marginLeft = {.em = 0, .px = static_cast<std::int16_t>(deep * 320), .percent = 0};
    style.marginRight = style.marginLeft;
    const BlockMeasures measures = MeasuresOf(style, {}, kLimits);
    EXPECT_EQ(measures.restWidth, 1760 - (2 * in)) << deep;
    EXPECT_EQ(measures.left, in) << deep;
  }
}

TEST(MadeUpSetting, SetsACenteredBlockAtItsWidthInTheMiddleOfThePage) {
  // A block centered at 75% of the page's 1,760 quarters is 1,320 wide,
  // with 220 on each side.
  BlockStyle style;
  style.has = bn::epub::kBlockWidth;
  style.breaking = bn::epub::kBreakCentred;
  style.width = {.em = 0, .px = 0, .percent = 75 * 64};
  BlockMeasures measures = MeasuresOf(style);
  EXPECT_EQ(measures.left, 220);
  EXPECT_EQ(measures.restWidth, 1320);
  EXPECT_EQ(measures.firstWidth, 1320);
  // At 50%, it would be 440 in from each side. The limit of a fifth of the page
  // caps each margin at 352.
  style.width = {.em = 0, .px = 0, .percent = 50 * 64};
  EXPECT_EQ(MeasuresOf(style).restWidth, 880);
  measures = MeasuresOf(style, {}, kLimits);
  EXPECT_EQ(measures.left, 352);
  EXPECT_EQ(measures.restWidth, 1760 - 352 - 352);
}

TEST(MadeUpSetting, LimitsTheFirstLinesIndentByItselfAndAddsItToTheMargin) {
  // An indent of at most 88 is unchanged, and a larger one becomes 88.
  BlockStyle style;
  style.marginLeft = {.em = 0, .px = 320, .percent = 0};
  style.indent = {.em = 64, .px = 0, .percent = 0};
  BlockMeasures measures = MeasuresOf(style, {}, kLimits);
  EXPECT_EQ(measures.restWidth, 1760 - 160);
  EXPECT_EQ(measures.firstWidth, 1760 - 160 - 64);
  style.indent = {.em = 64 * 3, .px = 0, .percent = 0};
  EXPECT_EQ(MeasuresOf(style, {}, kLimits).firstWidth, 1760 - 160 - 88);
  // In a block whose margin is limited, the indent still applies on top of the
  // margin.
  style.marginLeft = {.em = 0, .px = 0, .percent = 30 * 64};
  style.indent = {.em = 64, .px = 0, .percent = 0};
  measures = MeasuresOf(style, {}, kLimits);
  EXPECT_EQ(measures.restWidth, 1760 - 352);
  EXPECT_EQ(measures.firstWidth, 1760 - 352 - 64);
  // An indent with no margin is limited the same way.
  style.marginLeft = {};
  style.indent = {.em = 0, .px = 0, .percent = 50 * 64};
  EXPECT_EQ(MeasuresOf(style, {}, kLimits).firstWidth, 1760 - 88);
}

TEST(MadeUpSetting, LimitsAHangingIndentByItselfAndToTheEdgeOfThePage) {
  // A hanging first line begins as far back as its indent specifies, 88 at
  // most, and no further back than the page's edge.
  BlockStyle style;
  style.marginLeft = {.em = 128, .px = 0, .percent = 0};
  style.indent = {.em = -64, .px = 0, .percent = 0};
  BlockMeasures measures = MeasuresOf(style, {}, kLimits);
  EXPECT_EQ(measures.restWidth, 1760 - 128);
  EXPECT_EQ(measures.firstWidth, 1760 - 64);
  style.indent = {.em = -640, .px = 0, .percent = 0};
  EXPECT_EQ(MeasuresOf(style, {}, kLimits).firstWidth, 1760 - 128 + 88);
  style.marginLeft = {.em = 64, .px = 0, .percent = 0};
  EXPECT_EQ(MeasuresOf(style, {}, kLimits).firstWidth, 1760);
  // From a limited margin, the first line hangs back from the limited margin.
  style.marginLeft = {.em = 0, .px = 0, .percent = 30 * 64};
  style.indent = {.em = -64, .px = 0, .percent = 0};
  measures = MeasuresOf(style, {}, kLimits);
  EXPECT_EQ(measures.restWidth, 1760 - 352);
  EXPECT_EQ(measures.firstWidth, 1760 - 352 + 64);
}

TEST(MadeUpSetting, PlacesTheIndentAtTheRightInABlockReadFromRightToLeft) {
  BlockStyle style;
  style.direction = 1;
  style.marginLeft = {.em = 0, .px = 320, .percent = 0};
  style.indent = {.em = 64, .px = 0, .percent = 0};
  BlockMeasures measures = MeasuresOf(style, {}, kLimits);
  EXPECT_EQ(measures.firstWidth, 1760 - 160 - 64);
  EXPECT_EQ(measures.left, 160);
  // On top of the right margin as limited.
  style.marginRight = {.em = 0, .px = 0, .percent = 30 * 64};
  measures = MeasuresOf(style, {}, kLimits);
  EXPECT_EQ(measures.restWidth, 1760 - 160 - 352);
  EXPECT_EQ(measures.firstWidth, 1760 - 160 - 352 - 64);
}

TEST(MadeUpSetting, LimitsTheSpaceAboveAndBelowABlockToAFractionOfThePagesHeight) {
  // The limit is 228 of 760. Ten of the reader's ems, 160 pixels, are
  // unchanged, and so is 30% of the page's width, 132. Twenty ems, and the
  // page's width, become 228.
  BlockStyle style;
  style.spaceBefore = {.em = 64 * 10, .px = 0, .percent = 0};
  style.spaceAfter = {.em = 0, .px = 0, .percent = 30 * 64};
  BlockMeasures measures = MeasuresOf(style, {}, kLimits);
  EXPECT_EQ(measures.spaceBefore, 160);
  EXPECT_EQ(measures.spaceAfter, 132);
  style.spaceBefore = {.em = 64 * 20, .px = 0, .percent = 0};
  style.spaceAfter = {.em = 0, .px = 0, .percent = 6400};
  measures = MeasuresOf(style, {}, kLimits);
  EXPECT_EQ(measures.spaceBefore, 228);
  EXPECT_EQ(measures.spaceAfter, 228);
  // On a page 400 high, the limit is 120.
  measures = MeasuresOf(style, {.width = 1760, .height = 400}, kLimits);
  EXPECT_EQ(measures.spaceBefore, 120);
  EXPECT_EQ(measures.spaceAfter, 120);
}

TEST(MadeUpSetting, KeepsABooksSpacingAsWrittenWithNoLimits) {
  BlockStyle style;
  style.has = bn::epub::kBlockLineHeight;
  style.lineMultiple = 3000;
  style.marginLeft = {.em = 0, .px = 0, .percent = 40 * 64};
  style.marginRight = {.em = 0, .px = 0, .percent = 30 * 64};
  style.indent = {.em = 0, .px = 0, .percent = 10 * 64};
  style.spaceBefore = {.em = 64 * 20, .px = 0, .percent = 0};
  const BlockMeasures measures = MeasuresOf(style, {}, kNoSpacingLimits);
  EXPECT_EQ(measures.left, 704);
  EXPECT_EQ(measures.restWidth, 1760 - 704 - 528);
  EXPECT_EQ(measures.firstWidth, 1760 - 704 - 528 - 176);
  EXPECT_EQ(measures.spaceBefore, 320);
  EXPECT_EQ(measures.lineHeight, 48);
}

TEST(MadeUpSetting, LimitsABooksSpacingByTheDefaultLimitsUnlessGivenOthers) {
  BlockStyle style;
  style.has = bn::epub::kBlockLineHeight;
  style.lineMultiple = 9000;
  style.marginLeft = {.em = 0, .px = 0, .percent = 60 * 64};
  style.indent = {.em = 0, .px = 0, .percent = 30 * 64};
  style.spaceBefore = {.em = 64 * 40, .px = 0, .percent = 0};
  SegmentBlock block;
  block.style = style;
  BlockMeasures given;
  MadeUpSetting({}).MeasureBlock(block, given);
  const BlockMeasures limited = MeasuresOf(style, {}, SpacingLimits{});
  EXPECT_EQ(given.left, limited.left);
  EXPECT_EQ(given.restWidth, limited.restWidth);
  EXPECT_EQ(given.firstWidth, limited.firstWidth);
  EXPECT_EQ(given.spaceBefore, limited.spaceBefore);
  EXPECT_EQ(given.lineHeight, limited.lineHeight);
}

TEST(MadeUpSetting, LimitsAnyBlockStyleToWhatAPageCanShow) {
  constexpr std::int16_t kMost = std::numeric_limits<std::int16_t>::max();
  constexpr std::int16_t kLeast = std::numeric_limits<std::int16_t>::min();
  for (const SpacingLimits& limits : {kLimits, kNoSpacingLimits, SpacingLimits{}}) {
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
        const BlockMeasures measures = MeasuresOf(style, {.width = width, .height = 760}, limits);
        EXPECT_GE(measures.restWidth, width / 10);
        EXPECT_LE(measures.restWidth, width);
        EXPECT_GE(measures.firstWidth, width / 10);
        EXPECT_LE(measures.firstWidth, width);
        EXPECT_GE(measures.lineHeight, 1);
        if (limits == kLimits) {
          EXPECT_GE(measures.restWidth, width - (2 * ((width * 200) / 1000)));
          EXPECT_LE(measures.spaceBefore, 228);
          EXPECT_LE(measures.spaceAfter, 228);
        }
        if (amount < 0) {
          EXPECT_EQ(measures.spaceBefore, 0);
          EXPECT_EQ(measures.spaceAfter, 0);
        }
      }
    }
  }
}

// A hyphenator whose table names `language`.
struct OneLanguage {
  explicit OneLanguage(std::string_view language) : table(bn::test::PlainHyphenTable({"1a"}, 1, 1, {}, language)) {
    EXPECT_EQ(hyphenator.Open(table), bn::layout::HyphenStatus::kOk);
  }
  std::vector<std::uint8_t> table;
  bn::layout::Hyphenator hyphenator;
};

TEST(MadeUpSetting, NumbersARunsStyleByItsWeightAndSlant) {
  MadeUpSetting setting({});
  const SegmentBlock block;
  RunMeasures measures;
  setting.MeasureRun(block, RunStyle{}, measures);
  EXPECT_EQ(measures.style, 0);
  EXPECT_EQ(measures.hyphenator, nullptr) << "none until the setting receives a chapter's hyphenators";
  setting.MeasureRun(block, RunStyle{.bits = bn::epub::kTextBold}, measures);
  EXPECT_EQ(measures.style, 1);
  setting.MeasureRun(block, RunStyle{.bits = bn::epub::kTextItalic, .language = 3}, measures);
  EXPECT_EQ(measures.style, 2);
  setting.MeasureRun(block, RunStyle{.bits = static_cast<std::uint16_t>(bn::epub::kTextBold | bn::epub::kTextItalic)},
                     measures);
  EXPECT_EQ(measures.style, 3);
}

TEST(MadeUpSetting, AssignsTheRunsOfAHeadingNoHyphenator) {
  OneLanguage english("en");
  MadeUpSetting setting({});
  setting.HyphenateIn(bn::layout::ChapterHyphenators({&english.hyphenator, 1}, "en", "en", {}));
  SegmentBlock heading;
  heading.kind = std::to_underlying(bn::epub::SegmentBlockKind::kHeading);
  heading.level = 2;
  RunMeasures measures;
  measures.hyphenator = &english.hyphenator;
  setting.MeasureRun(heading, RunStyle{}, measures);
  EXPECT_EQ(measures.hyphenator, nullptr);
  SegmentBlock paragraph;
  paragraph.kind = std::to_underlying(bn::epub::SegmentBlockKind::kParagraph);
  setting.MeasureRun(paragraph, RunStyle{}, measures);
  EXPECT_EQ(measures.hyphenator, &english.hyphenator);
}

TEST(MadeUpSetting, AssignsEachRunTheHyphenatorOfItsLanguage) {
  OneLanguage english("EN-us");
  MadeUpSetting setting({});
  SegmentBlock heading;
  heading.kind = std::to_underlying(bn::epub::SegmentBlockKind::kHeading);
  heading.level = 1;
  const SegmentBlock paragraph;
  const auto given = [&setting](const SegmentBlock& block, std::uint8_t language) {
    RunMeasures measures;
    setting.MeasureRun(block, RunStyle{.language = language}, measures);
    return measures.hyphenator;
  };
  // A German book with a passage in English, and one in French.
  const std::array<std::string_view, 2> tags = {"EN", "fr"};
  setting.HyphenateIn(bn::layout::ChapterHyphenators({&english.hyphenator, 1}, "en", "de", tags));
  EXPECT_EQ(given(paragraph, 0), nullptr);
  EXPECT_EQ(given(paragraph, 1), &english.hyphenator);
  EXPECT_EQ(given(paragraph, 2), nullptr);
  EXPECT_EQ(given(paragraph, 3), nullptr);
  EXPECT_EQ(given(heading, 1), nullptr);
  // A book that names no language, read with English as the default and
  // then with German.
  setting.HyphenateIn(bn::layout::ChapterHyphenators({&english.hyphenator, 1}, "en", "", tags));
  EXPECT_EQ(given(paragraph, 0), &english.hyphenator);
  EXPECT_EQ(given(paragraph, 2), nullptr);
  setting.HyphenateIn(bn::layout::ChapterHyphenators({&english.hyphenator, 1}, "de", "", tags));
  EXPECT_EQ(given(paragraph, 0), nullptr);
  // With no hyphenators, nothing is broken.
  setting.HyphenateIn(bn::layout::ChapterHyphenators({}, "en", "en", tags));
  EXPECT_EQ(given(paragraph, 0), nullptr);
}

DroppedMeasures DroppedOf(std::uint16_t size, std::string_view capital, const BlockStyle& style = {},
                          std::uint16_t bits = 0) {
  MadeUpSetting setting({}, kNoSpacingLimits);
  SegmentBlock block;
  block.style = style;
  DroppedMeasures measures{.lines = 9, .width = 9};
  setting.MeasureDropped(block, {.letters = capital, .run = {.bits = bits, .size = size}}, measures);
  return measures;
}

TEST(MadeUpSetting, ReadsACapitalsSizeAsTwoLinesOrThreeOrNone) {
  // Under 1.8 times the size of its block's text, a capital is not a drop cap.
  EXPECT_EQ(DroppedOf(1000, "T").lines, 0);
  EXPECT_EQ(DroppedOf(1799, "T").lines, 0);
  EXPECT_EQ(DroppedOf(1799, "T").width, 0);
  // Up to four times, it stands beside two lines; over that, beside three.
  EXPECT_EQ(DroppedOf(1800, "T").lines, 2);
  EXPECT_EQ(DroppedOf(4000, "T").lines, 2);
  EXPECT_EQ(DroppedOf(4001, "T").lines, 3);
  EXPECT_EQ(DroppedOf(65535, "T").lines, 3);
}

TEST(MadeUpSetting, MakesTheLinesBesideACapitalNarrowerByItsCharactersOnceForEachLine) {
  // A capital is 44 wide in the made-up face. The lines are narrower by twice
  // that plus 16, or by three times that plus 16.
  EXPECT_EQ(DroppedOf(3000, "T").width, 44 + 44 + 16);
  EXPECT_EQ(DroppedOf(5000, "T").width, 44 + 44 + 44 + 16);
  // A wide capital is 54, and each style after the first is 4 wider.
  EXPECT_EQ(DroppedOf(3000, "W").width, 54 + 54 + 16);
  EXPECT_EQ(DroppedOf(3000, "T", {}, bn::epub::kTextBold | bn::epub::kTextItalic).width, 56 + 56 + 16);
  // A quotation mark of three bytes is 40, and the letter after it 44.
  EXPECT_EQ(DroppedOf(3000, "\xE2\x80\x9CT").width, (2 * (40 + 44)) + 16);
  // An empty capital leaves only the space.
  EXPECT_EQ(DroppedOf(3000, "").width, 16);
}

TEST(MadeUpSetting, DoesNotDropACapitalThatWouldLeaveALineNarrowerThanATenthOfThePage) {
  // In a block 280 wide, a capital 104 wide leaves 176, a tenth of the page. In
  // a block 279 wide, it leaves less than that.
  BlockStyle style;
  style.marginLeft = {.em = 0, .px = 2 * (1760 - 280), .percent = 0};
  EXPECT_EQ(DroppedOf(3000, "T", style).lines, 2);
  style.marginLeft.px = 2 * (1760 - 276);
  EXPECT_EQ(DroppedOf(3000, "T", style).lines, 0);
  EXPECT_EQ(DroppedOf(3000, "T", style).width, 0);
  // The first line's indent does not count, because the first line loses it.
  style.marginLeft.px = 2 * (1760 - 400);
  EXPECT_EQ(DroppedOf(3000, "T", style).lines, 2);
  style.indent = {.em = 0, .px = 2 * 124, .percent = 0};
  EXPECT_EQ(DroppedOf(3000, "T", style).lines, 2);
}

// The measures of a drop cap that is a picture of the given size, declared as
// high as `height`, in a block of `style`.
DroppedMeasures DroppedPictureOf(std::uint16_t width, std::uint16_t height, const StyleLength& declared = {},
                                 const BlockStyle& style = {}, bool sized = true) {
  MadeUpSetting setting({}, kNoSpacingLimits);
  SegmentBlock block;
  block.style = style;
  const SegmentPicture picture{.number = 1, .width = width, .height = height, .sized = sized};
  DroppedMeasures measures{.lines = 9, .width = 9};
  setting.MeasureDropped(block, {.picture = DeclaredPicture{.height = declared, .file = &picture}}, measures);
  return measures;
}

TEST(MadeUpSetting, DropsAPictureAsHighAsTheLinesItsSizeCallsForAndAsWideAsThatMakesIt) {
  // A picture of 40 by 40 pixels is two and a half times a book's 16: two
  // lines of 20, so 40 high and 40 wide, which is 160 quarters, and 16 more.
  EXPECT_EQ(DroppedPictureOf(40, 40).lines, 2);
  EXPECT_EQ(DroppedPictureOf(40, 40).width, 160 + 16);
  // One of 71 by 75 stands beside three lines: 60 high, and 56.8 wide.
  EXPECT_EQ(DroppedPictureOf(71, 75).lines, 3);
  EXPECT_EQ(DroppedPictureOf(71, 75).width, 227 + 16);
  // Declared 2 em high, it stands beside two: 40 high, and 37.87 wide.
  const StyleLength twoEm{.em = 128, .px = 0, .percent = 0};
  EXPECT_EQ(DroppedPictureOf(71, 75, twoEm).lines, 2);
  EXPECT_EQ(DroppedPictureOf(71, 75, twoEm).width, 151 + 16);
  // In a block whose text is twice as large, the lines are 40 apart.
  BlockStyle large;
  large.has = bn::epub::kBlockSize;
  large.size = 2000;
  EXPECT_EQ(DroppedPictureOf(40, 40, {}, large).lines, 2);
  EXPECT_EQ(DroppedPictureOf(40, 40, {}, large).width, 320 + 16);
}

TEST(MadeUpSetting, DropsNoPictureThatCallsForNoLineOrWouldLeaveALineNarrowerThanATenthOfThePage) {
  // Too small, too wide, and of a size that the chapter does not record.
  EXPECT_EQ(DroppedPictureOf(20, 28).lines, 0);
  EXPECT_EQ(DroppedPictureOf(20, 28).width, 0);
  EXPECT_EQ(DroppedPictureOf(161, 75).lines, 0);
  EXPECT_EQ(DroppedPictureOf(40, 40, {}, {}, false).lines, 0);
  MadeUpSetting setting({}, kNoSpacingLimits);
  DroppedMeasures measures{.lines = 9, .width = 9};
  setting.MeasureDropped(SegmentBlock{}, {.picture = DeclaredPicture{}}, measures);
  EXPECT_EQ(measures.lines, 0);
  EXPECT_EQ(measures.width, 0);
  // In a block 352 wide, a picture that takes 176 leaves 176, a tenth of the
  // page. In a block 348 wide, it leaves less than that.
  BlockStyle style;
  style.marginLeft = {.em = 0, .px = 2 * (1760 - 352), .percent = 0};
  EXPECT_EQ(DroppedPictureOf(40, 40, {}, style).lines, 2);
  style.marginLeft.px = 2 * (1760 - 348);
  EXPECT_EQ(DroppedPictureOf(40, 40, {}, style).lines, 0);
  EXPECT_EQ(DroppedPictureOf(40, 40, {}, style).width, 0);
}

TEST(MadeUpSetting, FitsAPictureToThePageOrUsesItsDeclaredHeight) {
  MadeUpSetting setting({});  // A page 440 pixels wide and 760 high.
  const SegmentBlock block;
  // A picture narrower than the page keeps its height.
  const SegmentPicture small{.number = 1, .width = 300, .height = 200, .sized = true};
  EXPECT_EQ(setting.PictureHeight(block, {.file = &small}), 200);
  // A wider one is scaled to fit, and its height with it.
  const SegmentPicture wide{.number = 1, .width = 880, .height = 440, .sized = true};
  EXPECT_EQ(setting.PictureHeight(block, {.file = &wide}), 220);
  // Never higher than the page.
  const SegmentPicture tall{.number = 1, .width = 100, .height = 5000, .sized = true};
  EXPECT_EQ(setting.PictureHeight(block, {.file = &tall}), 760);
  // A picture whose size could not be read, or whose size the chapter does not
  // record: its declared height, or 100 pixels.
  const SegmentPicture unsized{.number = 1, .width = 0, .height = 0, .sized = false};
  const StyleLength declared{.em = 0, .px = 2400, .percent = 0};
  EXPECT_EQ(setting.PictureHeight(block, {.height = declared, .file = &unsized}), 300);
  EXPECT_EQ(setting.PictureHeight(block, {.height = declared}), 300);
  EXPECT_EQ(setting.PictureHeight(block, {}), 100);
  const StyleLength less{.em = -64, .px = 0, .percent = 0};
  EXPECT_EQ(setting.PictureHeight(block, {.height = less}), 100);
}

TEST(MadeUpSetting, SizesAPictureAmongTheWordsAsTheBookShowsItWithinItsLineAndItsRoom) {
  MadeUpSetting setting({}, kNoSpacingLimits);  // A page 440 pixels wide, and lines 20 high.
  SegmentBlock block;
  // As high as the book shows it, whatever the run's style, and as wide as
  // that makes it, in quarters of a pixel.
  const SegmentPicture cross{.number = 1, .width = 14, .height = 14, .sized = true};
  bn::layout::InlinePicture fitted = setting.MeasureInline(block, {.file = &cross}, 3);
  EXPECT_TRUE(fitted.drawn);
  EXPECT_EQ(fitted.style, bn::layout::PictureStyle(4 * 14));
  EXPECT_EQ(fitted.height, 14);
  // No higher than its line.
  const SegmentPicture tall{.number = 1, .width = 10, .height = 28, .sized = true};
  fitted = setting.MeasureInline(block, {.file = &tall}, 0);
  EXPECT_EQ(fitted.height, 20);
  EXPECT_EQ(fitted.width, 7);
  // No wider than the narrower of the block's first line and its other
  // lines: here a first line of 1760 - 1360 quarters, 100 pixels.
  const SegmentPicture band{.number = 1, .width = 160, .height = 10, .sized = true};
  EXPECT_EQ(setting.MeasureInline(block, {.file = &band}, 0).width, 160);
  block.style.indent = {.em = 0, .px = 2 * 1360, .percent = 0};
  fitted = setting.MeasureInline(block, {.file = &band}, 0);
  EXPECT_EQ(fitted.width, 100);
  EXPECT_EQ(fitted.height, 6);
  // A drop cap replaces the indent and leaves 120 pixels beside it.
  EXPECT_EQ(setting.MeasureInline(block, {.file = &band, .besideRoom = 480}, 0).width, 120);
  // In a cell, no wider than its room less the indent.
  block.style.indent = {.em = 0, .px = 2 * 40, .percent = 0};
  EXPECT_EQ(setting.MeasureInline(block, {.file = &band, .cellRoom = 400}, 0).width, 90);
  // A picture whose size is not known is not drawn.
  EXPECT_FALSE(setting.MeasureInline(block, {.height = {.em = 0, .px = 80, .percent = 0}}, 0).drawn);
}

}  // namespace
