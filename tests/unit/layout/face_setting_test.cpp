#include "layout/face_setting.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "byte_map_fakes.h"
#include "draw/font.h"
#include "draw/letter.h"
#include "epub/css.h"
#include "epub/segment.h"
#include "epub/style_values.h"
#include "font_image.h"
#include "hyphen_patterns.h"
#include "layout/block_setting.h"
#include "layout/chapter_hyphenators.h"
#include "layout/face_measure.h"
#include "layout/hyphenator.h"
#include "layout/table_columns.h"
#include "outline_image.h"

namespace {

using bn::draw::FaceRole;
using bn::draw::FontImage;
using bn::draw::FontStatus;
using bn::draw::LetterMeasures;
using bn::draw::LetterPainter;
using bn::draw::LetterStatus;
using bn::epub::CssFamilyClass;
using bn::epub::RunStyle;
using bn::epub::SegmentBlock;
using bn::epub::SegmentPicture;
using bn::epub::StyleLength;
using bn::epub::StyleMarker;
using bn::layout::BlockMeasures;
using bn::layout::BodyClass;
using bn::layout::ChapterHyphenators;
using bn::layout::DeclaredPicture;
using bn::layout::DroppedCapital;
using bn::layout::FaceMeasure;
using bn::layout::FaceSetting;
using bn::layout::Hyphenator;
using bn::layout::HyphenCosts;
using bn::layout::ListMarker;
using bn::layout::ReadingChoices;
using bn::layout::RunMeasures;
using bn::test::ImageFace;

constexpr std::uint8_t kSerif = 0;
constexpr std::uint8_t kSans = 1;
constexpr std::uint8_t kMono = 2;
constexpr std::uint8_t kFallback = 3;
constexpr std::uint8_t kRegular = 0;
constexpr std::uint8_t kBold = bn::draw::kBold;
constexpr std::uint8_t kItalic = bn::draw::kItalic;
constexpr std::uint8_t kBoldItalic = kBold | kItalic;
// Every bit that a run's style may have except the two for bold and italic.
constexpr std::uint16_t kNeitherBoldNorItalic = 0x7CU;

// The width in pixels of an a in a face of the test image. No two faces have
// the same width, so a width identifies the face that text was measured in.
constexpr std::uint32_t WidthIn(std::uint8_t role, std::uint8_t style, std::uint16_t size) {
  return size + (40U * role) + (100U * style);
}

// A character that only a fallback face has, and the face's width for it.
constexpr std::string_view kAlpha = "\xCE\xB1";
constexpr std::uint32_t FallbackWidth(std::uint16_t size) { return 500U + size; }

// The distance between baselines that a face of the test image specifies.
constexpr std::uint16_t LineOf(std::uint8_t role, std::uint16_t size) {
  return static_cast<std::uint16_t>(size + 10 + role);
}

ImageFace MadeFace(std::uint8_t role, std::uint8_t style, std::uint16_t size) {
  ImageFace face = bn::test::EmptyFace(role, style, size);
  face.lineHeight = LineOf(role, size);
  if (role == kFallback) {
    face.glyphs[0x3B1] = bn::test::Block(static_cast<std::uint16_t>(FallbackWidth(size) * 4), 4, 4);
  } else {
    face.glyphs['a'] = bn::test::Block(static_cast<std::uint16_t>(WidthIn(role, style, size) * 4), 4, 4);
  }
  return face;
}

// An image with a serif in four styles at 20, 24 and 30 pixels; a sans in
// regular and bold at 20 and 30; a monospace face at 20 and 30; and a
// fallback face at 20 and 30.
std::vector<std::uint8_t> TestImage() {
  std::vector<ImageFace> faces;
  faces.reserve(20);
  for (const std::uint16_t size : {std::uint16_t{30}, std::uint16_t{20}, std::uint16_t{24}}) {
    for (const std::uint8_t style : {kRegular, kItalic, kBold, kBoldItalic}) {
      faces.push_back(MadeFace(kSerif, style, size));
    }
  }
  for (const std::uint16_t size : {std::uint16_t{20}, std::uint16_t{30}}) {
    faces.push_back(MadeFace(kSans, kRegular, size));
    faces.push_back(MadeFace(kSans, kBold, size));
    faces.push_back(MadeFace(kMono, kRegular, size));
    faces.push_back(MadeFace(kFallback, kRegular, size));
  }
  return bn::test::FontImageBytes(faces);
}

SegmentBlock BlockOfSize(std::uint16_t size) {
  SegmentBlock block;
  block.style.has = bn::epub::kBlockSize;
  block.style.size = size;
  return block;
}

RunStyle RunOf(CssFamilyClass familyClass, std::uint16_t bits = 0, std::uint16_t size = 1000) {
  RunStyle run;
  run.familyClass = std::to_underlying(familyClass);
  run.bits = bits;
  run.size = size;
  return run;
}

StyleLength Em(std::int16_t sixtyFourths) { return {.em = sixtyFourths, .px = 0, .percent = 0}; }
StyleLength Px(std::int16_t eighths) { return {.em = 0, .px = eighths, .percent = 0}; }
StyleLength Percent(std::int16_t hundredths) {
  return {.em = 0, .px = 0, .percent = static_cast<std::int16_t>(hundredths * 64)};
}

class FaceSettingTest : public testing::Test {
 protected:
  void SetUp() override { ASSERT_EQ(fonts_.Open(image_), FontStatus::kOk); }

  // A page of 400 by 600, with no limits on a book's spacing: the tests of the
  // limits pass their own (Limited()).
  ReadingChoices Choices(FaceRole kind, std::uint16_t size, BodyClass body = BodyClass::kSerif) {
    return {.kind = kind,
            .size = size,
            .body = body,
            .pageWidth = 400,
            .pageHeight = 600,
            .spacing = bn::layout::kNoSpacingLimits,
            .raggedHyphens = bn::layout::kRaggedHyphens,
            .justifiedHyphens = bn::layout::kJustifiedHyphens};
  }

  // Limits for these tests only, none of them the reader's defaults. On the
  // page of 400 by 600, margins are at most 80, indents 20 and spaces 180.
  // Lines of text laid out at 20 are between 18 and 30 apart, and at 30 between
  // 27 and 45. Letter spacing is between -2 and 6 at 20, and between -3 and 9
  // at 30.
  static constexpr bn::layout::SpacingLimits kLimits{.mostMargin = 200,
                                                     .mostIndent = 50,
                                                     .mostSpace = 300,
                                                     .leastLineHeight = 900,
                                                     .mostLineHeight = 1500,
                                                     .mostLetterSpacing = 300,
                                                     .mostLetterTightening = 100};

  ReadingChoices Limited(FaceRole kind, std::uint16_t size, BodyClass body = BodyClass::kSerif) {
    ReadingChoices choices = Choices(kind, size, body);
    choices.spacing = kLimits;
    return choices;
  }

  // The width that the measure returns for `text` in a style number, in pixels.
  std::uint32_t Measured(std::uint16_t style, std::string_view text = "a") {
    const std::array<std::uint8_t, 1> ends{static_cast<std::uint8_t>(text.size())};
    std::array<std::uint16_t, 1> widths{};
    std::array<std::uint16_t, 1> hyphens{};
    measure_.Measure(text, style, ends, widths, hyphens);
    return widths[0] / FaceMeasure::kUnitsToAPixel;
  }

  // The style number that the setting assigns a run of a block.
  std::uint16_t NumberFor(const SegmentBlock& block, const RunStyle& run) {
    RunMeasures measures;
    setting_.MeasureRun(block, run, measures);
    return measures.style;
  }

  // The measured width of an a in a run, with the setting queried as the pager
  // queries it: for the block first, and then for the run.
  std::uint32_t RunWidth(const RunStyle& run, std::uint16_t blockSize = 1000) {
    const SegmentBlock block = BlockOfSize(blockSize);
    BlockMeasures measures;
    setting_.MeasureBlock(block, measures);
    return Measured(NumberFor(block, run));
  }

  BlockMeasures BlockOf(const SegmentBlock& block) {
    BlockMeasures measures;
    setting_.MeasureBlock(block, measures);
    return measures;
  }

  std::vector<std::uint8_t> image_ = TestImage();
  FontImage fonts_;
  FaceMeasure measure_;
  FaceSetting setting_{fonts_, measure_};
};

// ---- Sizes ----

TEST_F(FaceSettingTest, UsesTheSizesOfTheRegularFacesInTheReadersRoleAsItsSteps) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 24)));
  EXPECT_EQ(std::vector<std::uint16_t>(setting_.Steps().begin(), setting_.Steps().end()),
            (std::vector<std::uint16_t>{20, 24, 30}));
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSans, 24)));
  EXPECT_EQ(std::vector<std::uint16_t>(setting_.Steps().begin(), setting_.Steps().end()),
            (std::vector<std::uint16_t>{20, 30}));
}

TEST_F(FaceSettingTest, TreatsARoleThatIsNeitherSerifNorSansAsSerif) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kMono, 24)));
  EXPECT_EQ(setting_.Steps().size(), 3U);
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset)), WidthIn(kSerif, kRegular, 24));
}

TEST_F(FaceSettingTest, SetsTheReadersSizeToTheNearestStepOrTheSmallerOfTwoAsNear) {
  const std::vector<std::pair<std::uint16_t, std::uint16_t>> cases = {
      {0, 20},  {1, 20},  {20, 20}, {21, 20}, {22, 20}, {23, 24},   {24, 24},
      {26, 24}, {27, 24}, {28, 30}, {30, 30}, {31, 30}, {1000, 30}, {65535, 30}};
  for (const auto& [asked, step] : cases) {
    ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, asked)));
    EXPECT_EQ(setting_.Size(), step) << "asked for " << asked;
  }
}

TEST_F(FaceSettingTest, SeparatesTheBodyRangeFromInstalledRunsAndScreenText) {
  struct Scalable final : bn::layout::ParagraphFace {
    bn::layout::BodyRange BodySizes(bn::draw::FamilyId family) const noexcept override {
      return family.kind == FaceRole::kSerif ? bn::layout::BodyRange{22, 38} : bn::layout::BodyRange{};
    }
    bn::draw::Face For(std::string_view, std::uint16_t) const noexcept override { return {}; }
  } scalable;
  setting_.UseParagraphFace(scalable);
  for (std::uint16_t requested = 21; requested <= 39; ++requested) {
    ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, requested)));
    const auto expected = std::clamp<std::uint16_t>(requested, 22, 38);
    EXPECT_EQ(setting_.Size(), expected);
    EXPECT_EQ(setting_.Choices().size, expected);
    EXPECT_EQ(setting_.Steps().size(), 3U);
    const auto screen = setting_.LineIn({FaceRole::kSans}, kRegular, 20);
    EXPECT_EQ(measure_.FaceOf(screen.style).Size(), 20);
    const auto block = BlockOfSize(1000);
    BlockOf(block);
    const auto regular = NumberFor(block, {});
    const auto larger = expected <= 27 ? 24 : 30;
    EXPECT_EQ(measure_.FaceOf(regular).Size(), expected == 22 ? 20 : larger);
  }
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSans, 29)));
  EXPECT_FALSE(setting_.BodySizes().Valid());
  EXPECT_EQ(setting_.Size(), 30);
}

TEST_F(FaceSettingTest, KeepsNoMoreThanTheMostStepsAndKeepsTheSmallest) {
  std::vector<ImageFace> faces;
  faces.reserve(40);
  for (std::uint16_t size = 60; size >= 21; --size) {
    faces.push_back(MadeFace(kSerif, kRegular, size));
  }
  const std::vector<std::uint8_t> image = bn::test::FontImageBytes(faces);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  FaceMeasure measure;
  FaceSetting setting(fonts, measure);
  ASSERT_TRUE(setting.Choose(Choices(FaceRole::kSerif, 60)));
  ASSERT_EQ(setting.Steps().size(), FaceSetting::kMostSteps);
  for (std::size_t i = 0; i < FaceSetting::kMostSteps; ++i) {
    EXPECT_EQ(setting.Steps()[i], 21 + i);
  }
  EXPECT_EQ(setting.Size(), 36);
}

TEST_F(FaceSettingTest, SetsNothingInAnImageWithNoRegularFaceInTheReadersRole) {
  const std::vector<std::uint8_t> image =
      bn::test::FontImageBytes({MadeFace(kSerif, kBold, 20), MadeFace(kSans, kRegular, 20)});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  FaceMeasure measure;
  FaceSetting setting(fonts, measure);
  EXPECT_FALSE(setting.Choose(Choices(FaceRole::kSerif, 20)));
  EXPECT_TRUE(setting.Steps().empty());
  EXPECT_EQ(setting.Size(), 0);

  const SegmentBlock block = BlockOfSize(1000);
  BlockMeasures measures;
  setting.MeasureBlock(block, measures);
  EXPECT_EQ(measures.lineHeight, 1);
  RunMeasures run;
  run.style = 5;
  setting.MeasureRun(block, RunOf(CssFamilyClass::kSans), run);
  EXPECT_EQ(run.style, 0);
  EXPECT_FALSE(measure.FaceOf(0).Valid());
  EXPECT_EQ(setting.FacesSet(), 0U);
  EXPECT_EQ(setting.FaceFor(block, RunStyle{}).size, 0);

  // Choosing the other kind of the same image succeeds.
  EXPECT_TRUE(setting.Choose(Choices(FaceRole::kSans, 20)));
}

TEST_F(FaceSettingTest, SetsARunAtTheStepNearestTheReadersSizeScaledByItsBlocksSizeAndItsOwn) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 24)));
  struct Case {
    std::uint16_t block;
    std::uint16_t run;
    std::uint16_t step;
  };
  // 24 pixels, multiplied by the block's thousandths and by the run's.
  const std::vector<Case> cases = {{1000, 1000, 24},
                                   {1250, 1000, 30},
                                   {1000, 1250, 30},
                                   {2000, 2000, 30},
                                   {65535, 65535, 30},
                                   {1000, 800, 20},
                                   {500, 1000, 20},
                                   {0, 1000, 20},
                                   {1000, 0, 20},
                                   {1250, 800, 24},
                                   // 22 pixels is as near 20 as 24, and is laid out at 20; a little more is 24.
                                   {1000, 917, 24},
                                   {1000, 916, 20},
                                   {916, 1000, 20},
                                   // 27 pixels is as near 24 as 30.
                                   {1125, 1000, 24},
                                   {1126, 1000, 30},
                                   {1000, 1124, 24}};
  for (const Case& one : cases) {
    EXPECT_EQ(setting_.StepFor(one.block, one.run), one.step) << one.block << " by " << one.run;
    EXPECT_EQ(setting_.FaceFor(BlockOfSize(one.block), RunOf(CssFamilyClass::kUnset, 0, one.run)).size, one.step)
        << one.block << " by " << one.run;
  }
}

// ---- Faces ----

TEST_F(FaceSettingTest, SetsTheBooksBodyInTheReadersRoleAndTheOtherClassInTheOtherRole) {
  struct Case {
    BodyClass body;
    FaceRole reader;
    std::uint8_t unnamed;  // The face of text that names no face or a serif,
    std::uint8_t sans;     // and the face of text in a sans.
  };
  const std::vector<Case> cases = {{BodyClass::kSerif, FaceRole::kSerif, kSerif, kSans},
                                   {BodyClass::kSerif, FaceRole::kSans, kSans, kSerif},
                                   {BodyClass::kSans, FaceRole::kSans, kSerif, kSans},
                                   {BodyClass::kSans, FaceRole::kSerif, kSans, kSerif}};
  for (const Case& one : cases) {
    ASSERT_TRUE(setting_.Choose(Choices(one.reader, 20, one.body)));
    EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset)), WidthIn(one.unnamed, kRegular, 20));
    EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kSerif)), WidthIn(one.unnamed, kRegular, 20));
    EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kSans)), WidthIn(one.sans, kRegular, 20));
  }
}

TEST_F(FaceSettingTest, SetsAllProportionalTextInTheReadersRoleWhileTheBodyClassIsUndetermined) {
  for (const FaceRole reader : {FaceRole::kSerif, FaceRole::kSans}) {
    ASSERT_TRUE(setting_.Choose(Choices(reader, 20, BodyClass::kUndetermined)));
    const auto kind = std::to_underlying(reader);
    EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset)), WidthIn(kind, kRegular, 20));
    EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kSerif)), WidthIn(kind, kRegular, 20));
    EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kSans)), WidthIn(kind, kRegular, 20));
    EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kMono)), WidthIn(kMono, kRegular, 20));
  }
}

TEST_F(FaceSettingTest, SetsMonospaceTextInTheMonospaceFaceWhicheverRoleTheReaderChose) {
  for (const FaceRole reader : {FaceRole::kSerif, FaceRole::kSans}) {
    for (const BodyClass body : {BodyClass::kSerif, BodyClass::kSans}) {
      ASSERT_TRUE(setting_.Choose(Choices(reader, 30, body)));
      EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kMono)), WidthIn(kMono, kRegular, 30));
      // The image has no bold or italic monospace face: the regular is the
      // nearest.
      EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kMono, bn::epub::kTextBold | bn::epub::kTextItalic)),
                WidthIn(kMono, kRegular, 30));
    }
  }
}

TEST_F(FaceSettingTest, SetsScriptTextInTheReadersRoleWithItalicAndUprightSwapped) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20, BodyClass::kSans)));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kScript)), WidthIn(kSerif, kItalic, 20));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kScript, bn::epub::kTextItalic)), WidthIn(kSerif, kRegular, 20));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kScript, bn::epub::kTextBold)), WidthIn(kSerif, kBoldItalic, 20));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kScript, bn::epub::kTextBold | bn::epub::kTextItalic)),
            WidthIn(kSerif, kBold, 20));
}

TEST_F(FaceSettingTest, SetsTextInAnUnknownFaceInTheReadersRole) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20, BodyClass::kSans)));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kOther)), WidthIn(kSerif, kRegular, 20));
  // A class number that does not exist is treated the same way.
  RunStyle run;
  run.familyClass = 6;
  EXPECT_EQ(RunWidth(run), WidthIn(kSerif, kRegular, 20));
  run.familyClass = 255;
  EXPECT_EQ(RunWidth(run), WidthIn(kSerif, kRegular, 20));
}

TEST_F(FaceSettingTest, SetsARunBoldOrItalicAsItsStyleSpecifiesInTheNearestStyleTheImageHas) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 24)));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset, bn::epub::kTextBold)), WidthIn(kSerif, kBold, 24));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset, bn::epub::kTextItalic)), WidthIn(kSerif, kItalic, 24));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset, bn::epub::kTextBold | bn::epub::kTextItalic)),
            WidthIn(kSerif, kBoldItalic, 24));
  // Nothing else that a style specifies changes the face.
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset, kNeitherBoldNorItalic)), WidthIn(kSerif, kRegular, 24));
  // The sans has a bold and no italic: bold italic falls back to bold, and
  // italic to regular.
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kSans, bn::epub::kTextBold | bn::epub::kTextItalic), 1250),
            WidthIn(kSans, kBold, 30));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kSans, bn::epub::kTextItalic), 1250), WidthIn(kSans, kRegular, 30));
}

TEST_F(FaceSettingTest, UsesTheReadersRoleWhereTheImageHasNoFaceOfARunsRoleAtAStep) {
  // Neither the sans nor the monospace face is in the image at 24 pixels.
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 24)));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kSans)), WidthIn(kSerif, kRegular, 24));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kMono, bn::epub::kTextBold)), WidthIn(kSerif, kBold, 24));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kSans), 1250), WidthIn(kSans, kRegular, 30));
  const FaceSetting::Which which = setting_.FaceFor(BlockOfSize(1000), RunOf(CssFamilyClass::kMono));
  EXPECT_EQ(which, (FaceSetting::Which{.face = {{FaceRole::kSerif}, kRegular}, .size = 24}));
}

// ---- A line of text of no book's ----

TEST_F(FaceSettingTest, SetsALineInTheFaceItsCallerNamesWhateverTheReaderChoseAndTheBookIsIn) {
  for (const BodyClass body : {BodyClass::kUndetermined, BodyClass::kSerif, BodyClass::kSans}) {
    for (const FaceRole kind : {FaceRole::kSerif, FaceRole::kSans}) {
      ASSERT_TRUE(setting_.Choose(Choices(kind, 30, body)));
      const FaceSetting::FaceLine plain = setting_.LineIn({FaceRole::kSans}, kRegular, 20);
      const FaceSetting::FaceLine bold = setting_.LineIn({FaceRole::kSans}, kBold, 29);
      const FaceSetting::FaceLine mono = setting_.LineIn({FaceRole::kMono}, kRegular, 20);
      // Each keeps its number while the others are asked for.
      EXPECT_EQ(Measured(plain.style), WidthIn(kSans, kRegular, 20));
      EXPECT_EQ(Measured(bold.style), WidthIn(kSans, kBold, 30));
      EXPECT_EQ(Measured(mono.style), WidthIn(kMono, kRegular, 20));
      // As high as the face's lines are apart, with its ascent of 16 and its
      // descent of 5 in the middle of that.
      EXPECT_EQ(plain.lineHeight, LineOf(kSans, 20));
      EXPECT_EQ(plain.baseline, 16 + ((LineOf(kSans, 20) - 21) / 2));
    }
  }
}

TEST_F(FaceSettingTest, ChoosesAScreenSizeWithinItsFamilyAndFallsBackOnlyWhenItIsMissing) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  EXPECT_EQ(Measured(setting_.LineIn({FaceRole::kSans}, kBold, 24).style), WidthIn(kSans, kBold, 20));
  EXPECT_EQ(Measured(setting_.LineIn({FaceRole::kSans}, kBold, 25).style), WidthIn(kSans, kBold, 20));
  EXPECT_EQ(Measured(setting_.LineIn({FaceRole::kSans, 1}, kBold, 24).style), WidthIn(kSerif, kBold, 24));
  // The monospace face has no bold.
  EXPECT_EQ(Measured(setting_.LineIn({FaceRole::kMono}, kBold, 30).style), WidthIn(kMono, kRegular, 30));
}

TEST_F(FaceSettingTest, AssignsALineNoFaceWhereTheImageHasNone) {
  // No regular face in the reader's role, so no steps.
  const std::vector<std::uint8_t> bytes = bn::test::FontImageBytes({MadeFace(kSerif, kBold, 20)});
  FontImage image;
  ASSERT_EQ(image.Open(bytes), FontStatus::kOk);
  FaceSetting setting(image, measure_);
  EXPECT_FALSE(setting.Choose(Choices(FaceRole::kSerif, 20)));
  const FaceSetting::FaceLine line = setting.LineIn({FaceRole::kSans}, kRegular, 20);
  EXPECT_EQ(line.lineHeight, 1U);
  EXPECT_EQ(line.baseline, 0);
}

TEST_F(FaceSettingTest, DistinguishesTwoSerifsAtTheSameSizeAndKeepsTheirStylesSeparate) {
  auto second = MadeFace(kSerif, kRegular, 20);
  second.glyphs['a'] = bn::test::Block(44, 4, 4);
  second.lineHeight = 38;
  const auto bytes = bn::test::FontImageBytes({MadeFace(kSerif, kRegular, 20), MadeFace(kSerif, kBold, 20),
                                               MadeFace(kSerif, kRegular, 30), second, MadeFace(kSans, kRegular, 20),
                                               MadeFace(kFallback, kRegular, 20)});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(bytes), FontStatus::kOk);
  constexpr std::array<std::uint8_t, 6> kFamilies{0, 0, 0, 1, 0, 0};
  constexpr bn::draw::FamilyId kOther{FaceRole::kSerif, 1};
  FaceSetting setting(fonts, measure_, kFamilies);
  const auto choices = Choices(FaceRole::kSerif, 30);
  ASSERT_TRUE(setting.Choose(choices, kOther));
  EXPECT_EQ(setting.Family(), kOther);
  ASSERT_EQ(setting.Steps().size(), 1U);
  EXPECT_EQ(setting.Size(), 20);
  const auto block = BlockOfSize(1000);
  BlockMeasures measures;
  setting.MeasureBlock(block, measures);
  EXPECT_EQ(measures.lineHeight, 38);
  RunMeasures body;
  setting.MeasureRun(block, RunOf(CssFamilyClass::kSerif, bn::epub::kTextBold), body);
  EXPECT_EQ(Measured(body.style), 11U);
  EXPECT_EQ(Measured(body.style, kAlpha), FallbackWidth(20));
  RunMeasures contrast;
  setting.MeasureRun(block, RunOf(CssFamilyClass::kSans), contrast);
  EXPECT_EQ(Measured(contrast.style), WidthIn(kSans, kRegular, 20));
  const auto first = setting.LineIn({FaceRole::kSerif}, kRegular, 20);
  EXPECT_NE(first.style, body.style);
  EXPECT_EQ(Measured(first.style), WidthIn(kSerif, kRegular, 20));
  EXPECT_EQ(Measured(body.style), 11U);
  EXPECT_EQ(setting.LineIn(kOther, kRegular, 20).style, body.style);

  ASSERT_TRUE(setting.Choose(choices));
  EXPECT_EQ(setting.Size(), 30);
  EXPECT_EQ(setting.Family(), (bn::draw::FamilyId{FaceRole::kSerif}));
  EXPECT_FALSE(setting.Choose(choices, {FaceRole::kSerif, 2}));
  EXPECT_TRUE(setting.Steps().empty());
}

// Deliberately returns its face even for a different requested size.
// The setting must reject a mismatch before assigning a style number.
class ExtraFace final : public bn::layout::ParagraphFace {
 public:
  bn::draw::Face For(std::string_view text, std::uint16_t) const noexcept override {
    return text == "a" ? face : bn::draw::Face{};
  }
  bn::draw::Face face;
};

TEST_F(FaceSettingTest, KeepsTheScreenFaceWhenAParagraphUsesAnotherFaceAtTheSameSize) {
  auto other = MadeFace(kSerif, kRegular, 30);
  other.glyphs['a'] = bn::test::Block(44, 4, 4);
  other.lineHeight = 48;
  const auto bytes = bn::test::FontImageBytes({other});
  FontImage image;
  ASSERT_EQ(image.Open(bytes), FontStatus::kOk);
  ExtraFace extra;
  extra.face = image.FaceAt(0);
  FaceMeasure measure;
  FaceSetting setting(fonts_, measure);
  ASSERT_TRUE(setting.Choose(Choices(FaceRole::kSerif, 30)));
  auto block = BlockOfSize(1000);
  block.kind = std::to_underlying(bn::epub::SegmentBlockKind::kParagraph);
  ASSERT_FALSE(setting.WantsParagraph(block));
  setting.UseParagraphFace(extra);
  ASSERT_TRUE(setting.WantsParagraph(block));
  const auto before = setting.LineIn({FaceRole::kSerif}, kRegular, 30);
  BlockMeasures measures;
  setting.MeasureBlock(block, measures);
  RunMeasures run;
  setting.MeasureRun(block, {}, run);
  ASSERT_EQ(run.style, before.style);
  EXPECT_FALSE(setting.MeasureParagraph(block, "ab", run.style, measures));
  EXPECT_EQ(measures.lineHeight, before.lineHeight);
  EXPECT_EQ(run.style, before.style);
  ASSERT_TRUE(setting.MeasureParagraph(block, "a", run.style, measures));
  EXPECT_NE(run.style, before.style);
  EXPECT_EQ(measures.lineHeight, 48);
  EXPECT_FALSE(measure.FallbackOf(run.style).Valid());
  const auto after = setting.LineIn({FaceRole::kSerif}, kRegular, 30);
  EXPECT_EQ(after.style, before.style);
  EXPECT_EQ(after.lineHeight, before.lineHeight);
  EXPECT_EQ(after.baseline, before.baseline);
  bn::draw::Glyph glyph;
  ASSERT_TRUE(measure.FaceOf(run.style).Find('a', glyph));
  EXPECT_EQ(glyph.advance, 44U);
  ASSERT_TRUE(measure.FaceOf(after.style).Find('a', glyph));
  EXPECT_EQ(glyph.advance, WidthIn(kSerif, kRegular, 30) * 4);
  EXPECT_TRUE(measure.FallbackOf(after.style).Valid());
  for (const auto flag : {bn::epub::kBreakCarriesOn, bn::epub::kBreakDropped}) {
    block.style.breaking = flag;
    EXPECT_FALSE(setting.WantsParagraph(block));
  }
  block.style.breaking = 0;
  block.style.size = 1250;
  EXPECT_EQ(extra.SizeFor(30, block.style.size), 38);
  EXPECT_FALSE(setting.MeasureParagraph(block, "a", run.style, measures));
  block.style.size = 0;
  EXPECT_FALSE(setting.WantsParagraph(block));
  EXPECT_EQ(extra.SizeFor(65535, 65535), 0);
}

TEST_F(FaceSettingTest, ChangingTheBodySizeLeavesTheScreenFaceAlone) {
  const auto bytes = bn::test::FontImageBytes({MadeFace(kSerif, kRegular, 24)});
  FontImage image;
  ASSERT_EQ(image.Open(bytes), FontStatus::kOk);
  ExtraFace extra;
  extra.face = image.FaceAt(0);
  setting_.UseParagraphFace(extra);
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  auto block = BlockOfSize(1200);
  block.kind = std::to_underlying(bn::epub::SegmentBlockKind::kParagraph);
  BlockMeasures measures;
  std::uint16_t style = 0;
  ASSERT_TRUE(setting_.MeasureParagraph(block, "a", style, measures));
  const auto before = setting_.LineIn({FaceRole::kSans}, kRegular, 20);
  bn::draw::Glyph original;
  ASSERT_TRUE(measure_.FaceOf(before.style).Find('a', original));
  ASSERT_FALSE(original.picture.empty());

  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 30)));
  EXPECT_FALSE(setting_.MeasureParagraph(block, "a", style, measures));
  block.style.size = 800;
  ASSERT_TRUE(setting_.MeasureParagraph(block, "a", style, measures));
  const auto after = setting_.LineIn({FaceRole::kSans}, kRegular, 20);
  EXPECT_EQ(after.lineHeight, before.lineHeight);
  EXPECT_EQ(after.baseline, before.baseline);
  bn::draw::Glyph glyph;
  ASSERT_TRUE(measure_.FaceOf(after.style).Find('a', glyph));
  EXPECT_EQ(glyph.advance, original.advance);
  EXPECT_EQ(glyph.picture.data(), original.picture.data());
  EXPECT_EQ(glyph.picture.size(), original.picture.size());
}

// ---- Numbers ----

TEST_F(FaceSettingTest, AssignsARunsNumberItsFaceAndTheFallbackFaceOfItsSize) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  const std::uint16_t small = NumberFor(block, RunOf(CssFamilyClass::kUnset));
  const std::uint16_t large = NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextItalic, 1500));
  ASSERT_NE(small, large);
  EXPECT_EQ(measure_.FaceOf(small).Size(), 20);
  EXPECT_EQ(measure_.FaceOf(large).Size(), 30);
  EXPECT_EQ(measure_.FaceOf(large).Style(), kItalic);
  EXPECT_EQ(measure_.FallbackOf(small).Size(), 20);
  EXPECT_EQ(measure_.FallbackOf(large).Size(), 30);
  EXPECT_EQ(Measured(small, kAlpha), FallbackWidth(20));
  EXPECT_EQ(Measured(large, kAlpha), FallbackWidth(30));
  EXPECT_EQ(setting_.FacesSet(), 2U);
}

TEST_F(FaceSettingTest, AssignsNoFallbackAtAStepWhereTheImageHasNone) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 24)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  const std::uint16_t number = NumberFor(block, RunOf(CssFamilyClass::kUnset));
  EXPECT_EQ(measure_.FaceOf(number).Size(), 24);
  EXPECT_FALSE(measure_.FallbackOf(number).Valid());
}

TEST_F(FaceSettingTest, AssignsRunsInOneFaceOneNumberAndKeepsItFromBlockToBlock) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  const std::uint16_t plain = NumberFor(block, RunOf(CssFamilyClass::kUnset));
  const std::uint16_t bold = NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextBold));
  EXPECT_NE(plain, bold);
  // Runs that resolve to the same face, however they specify it.
  EXPECT_EQ(NumberFor(block, RunOf(CssFamilyClass::kSerif)), plain);
  EXPECT_EQ(NumberFor(block, RunOf(CssFamilyClass::kOther, bn::epub::kTextUnderline)), plain);
  EXPECT_EQ(NumberFor(block, RunOf(CssFamilyClass::kScript, bn::epub::kTextBold | bn::epub::kTextItalic)), bold);
  EXPECT_EQ(NumberFor(block, RunOf(CssFamilyClass::kUnset, 0, 1100)), plain);
  EXPECT_EQ(setting_.FacesSet(), 2U);

  const SegmentBlock next = BlockOfSize(1000);
  BlockOf(next);
  EXPECT_EQ(NumberFor(next, RunOf(CssFamilyClass::kUnset, bn::epub::kTextBold)), bold);
  EXPECT_EQ(NumberFor(next, RunOf(CssFamilyClass::kUnset)), plain);
  EXPECT_EQ(setting_.FacesSet(), 2U);
  EXPECT_EQ(setting_.RunsGivenUp(), 0U);
  EXPECT_EQ(setting_.RunsNotHeld(), 0U);
}

// One run in each of the test image's faces that a block can use when the
// reader chose serif: 17 of them, the first in the block's own face.
std::vector<RunStyle> EveryFace() {
  std::vector<RunStyle> runs;
  runs.reserve(17);
  for (const std::uint16_t size : {std::uint16_t{1000}, std::uint16_t{1200}, std::uint16_t{1500}}) {
    for (const std::uint16_t bits : {std::uint16_t{0}, bn::epub::kTextItalic, bn::epub::kTextBold,
                                     static_cast<std::uint16_t>(bn::epub::kTextBold | bn::epub::kTextItalic)}) {
      runs.push_back(RunOf(CssFamilyClass::kUnset, bits, size));
    }
  }
  for (const std::uint16_t size : {std::uint16_t{1000}, std::uint16_t{1500}}) {
    runs.push_back(RunOf(CssFamilyClass::kSans, 0, size));
    runs.push_back(RunOf(CssFamilyClass::kSans, bn::epub::kTextBold, size));
  }
  runs.push_back(RunOf(CssFamilyClass::kMono, 0, 1500));
  return runs;
}

TEST_F(FaceSettingTest, SetsARunInABlocksNinthFaceInTheBlocksOwnFaceAndCountsIt) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const std::vector<RunStyle> runs = EveryFace();
  const SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  std::vector<std::uint16_t> numbers;
  numbers.reserve(FaceSetting::kMostFaces);
  for (std::size_t i = 0; i < FaceSetting::kMostFaces; ++i) {
    numbers.push_back(NumberFor(block, runs[i]));
    EXPECT_LT(numbers.back(), FaceSetting::kMostFaces);
    for (std::size_t before = 0; before < i; ++before) {
      EXPECT_NE(numbers[before], numbers.back()) << before << " and " << i;
    }
  }
  EXPECT_EQ(setting_.FacesSet(), FaceSetting::kMostFaces);
  EXPECT_EQ(setting_.RunsGivenUp(), 0U);

  // The ninth and the tenth runs are each laid out in the block's own face,
  // which is the first.
  EXPECT_EQ(NumberFor(block, runs[8]), numbers[0]);
  EXPECT_EQ(NumberFor(block, runs[9]), numbers[0]);
  EXPECT_EQ(setting_.RunsGivenUp(), 2U);
  EXPECT_EQ(setting_.FacesSet(), FaceSetting::kMostFaces);
  // Every face that a run of the block received keeps its number.
  for (std::size_t i = 0; i < FaceSetting::kMostFaces; ++i) {
    EXPECT_EQ(NumberFor(block, runs[i]), numbers[i]);
    const FaceSetting::Which which = setting_.FaceFor(block, runs[i]);
    EXPECT_EQ(Measured(numbers[i]), WidthIn(std::to_underlying(which.face.family.kind), which.face.style, which.size));
  }
  EXPECT_EQ(setting_.RunsNotHeld(), 0U);
}

TEST_F(FaceSettingTest, AssignsANewFaceTheLeastRecentlyUsedNumberNoRunOfTheBlockHolds) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const std::vector<RunStyle> runs = EveryFace();
  SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  std::vector<std::uint16_t> numbers;
  numbers.reserve(FaceSetting::kMostFaces);
  for (std::size_t i = 0; i < FaceSetting::kMostFaces; ++i) {
    numbers.push_back(NumberFor(block, runs[i]));
  }
  // The second and the third are used again, so that they are not the least
  // recently used.
  EXPECT_EQ(NumberFor(block, runs[1]), numbers[1]);
  EXPECT_EQ(NumberFor(block, runs[2]), numbers[2]);
  // In the next block, the runs use faces 3 and then 0 first. A new face then
  // receives the number of the least recently used of the rest, which is 4's,
  // and the next new face receives 5's.
  BlockOf(block);
  EXPECT_EQ(NumberFor(block, runs[3]), numbers[3]);
  EXPECT_EQ(NumberFor(block, runs[0]), numbers[0]);
  EXPECT_EQ(NumberFor(block, runs[8]), numbers[4]);
  EXPECT_EQ(NumberFor(block, runs[9]), numbers[5]);
  EXPECT_EQ(setting_.FacesSet(), FaceSetting::kMostFaces + 2);
  EXPECT_EQ(setting_.RunsGivenUp(), 0U);
  const FaceSetting::Which which = setting_.FaceFor(block, runs[8]);
  EXPECT_EQ(Measured(numbers[4]), WidthIn(std::to_underlying(which.face.family.kind), which.face.style, which.size));
  // The face that lost its number receives another when a run needs it again:
  // the least recently used of those left, which is 6's.
  const std::uint16_t again = NumberFor(block, runs[4]);
  EXPECT_EQ(again, numbers[6]);
  EXPECT_EQ(Measured(again), WidthIn(kSerif, kRegular, 24));
}

TEST_F(FaceSettingTest, SetsARunGivenUpInItsBlocksOwnFaceWhicheverNumberThatFaceHas) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const std::vector<RunStyle> runs = EveryFace();
  const SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  for (std::size_t i = 0; i < FaceSetting::kMostFaces; ++i) {
    NumberFor(block, runs[i]);
  }
  // The first is used again, so that the least recently used number is not
  // number 0.
  const std::uint16_t first = NumberFor(block, runs[0]);

  // A block of text one and a half times as large, whose own face is none of
  // those.
  const SegmentBlock large = BlockOfSize(1500);
  BlockOf(large);
  const std::uint16_t own = NumberFor(large, RunOf(CssFamilyClass::kUnset));
  EXPECT_NE(own, first);
  EXPECT_NE(own, 0);
  EXPECT_EQ(Measured(own), WidthIn(kSerif, kRegular, 30));
  // Seven more faces, at 30 pixels and at 24, and a ninth, at 20.
  for (const std::uint16_t size : {std::uint16_t{1000}, std::uint16_t{800}}) {
    for (const std::uint16_t bits : {std::uint16_t{0}, bn::epub::kTextItalic, bn::epub::kTextBold,
                                     static_cast<std::uint16_t>(bn::epub::kTextBold | bn::epub::kTextItalic)}) {
      NumberFor(large, RunOf(CssFamilyClass::kUnset, bits, size));
    }
  }
  EXPECT_EQ(setting_.RunsGivenUp(), 0U);
  const std::uint16_t ninth = NumberFor(large, RunOf(CssFamilyClass::kUnset, 0, 667));
  EXPECT_EQ(setting_.RunsGivenUp(), 1U);
  EXPECT_EQ(ninth, own);
  EXPECT_EQ(Measured(ninth), WidthIn(kSerif, kRegular, 30));
}

TEST_F(FaceSettingTest, AcceptsARequestForThePreviousBlocksRecordFirst) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const std::vector<RunStyle> runs = EveryFace();
  const SegmentBlock before = BlockOfSize(1500);
  const SegmentBlock block = BlockOfSize(1000);
  for (int time = 0; time < 3; ++time) {
    BlockOf(before);
    BlockOf(block);
    for (std::size_t i = 0; i < 12; ++i) {
      const std::uint16_t number = NumberFor(block, runs[i]);
      const FaceSetting::Which which = setting_.FaceFor(block, i < FaceSetting::kMostFaces ? runs[i] : runs[0]);
      EXPECT_EQ(Measured(number), WidthIn(std::to_underlying(which.face.family.kind), which.face.style, which.size))
          << i;
    }
  }
  EXPECT_EQ(setting_.RunsGivenUp(), 12U);
}

TEST_F(FaceSettingTest, SetsTextInSmallCapitalsInItsFaceWithANumberOfItsOwn) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 30)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  const std::uint16_t plain = NumberFor(block, RunOf(CssFamilyClass::kUnset));
  const std::uint16_t small = NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextSmallCaps));
  const std::uint16_t smallBold =
      NumberFor(block, RunOf(CssFamilyClass::kUnset, std::uint16_t{bn::epub::kTextSmallCaps | bn::epub::kTextBold}));
  EXPECT_NE(small, plain);
  EXPECT_NE(smallBold, small);
  EXPECT_FALSE(measure_.SmallCapitalsOf(plain));
  EXPECT_TRUE(measure_.SmallCapitalsOf(small));
  EXPECT_TRUE(measure_.SmallCapitalsOf(smallBold));
  // The same face as text that is not in small capitals: its lowercase letters
  // are drawn as the face's small capitals, and since this image has none, as
  // they are written.
  EXPECT_EQ(measure_.FaceOf(small).Style(), measure_.FaceOf(plain).Style());
  EXPECT_EQ(measure_.FaceOf(smallBold).Style(), kBold);
  EXPECT_EQ(Measured(small), Measured(plain));
  // Another run in small capitals takes the same number.
  EXPECT_EQ(NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextSmallCaps)), small);
  EXPECT_TRUE(setting_.FaceFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextSmallCaps)).smallCapitals);
  EXPECT_FALSE(setting_.FaceFor(block, RunOf(CssFamilyClass::kUnset)).smallCapitals);
}

TEST_F(FaceSettingTest, SetsTextWithOldStyleFiguresInItsFaceWithANumberOfItsOwn) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 30)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  const std::uint16_t plain = NumberFor(block, RunOf(CssFamilyClass::kUnset));
  const std::uint16_t oldstyle = NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextOldstyleFigures));
  const std::uint16_t both = NumberFor(
      block, RunOf(CssFamilyClass::kUnset, std::uint16_t{bn::epub::kTextOldstyleFigures | bn::epub::kTextSmallCaps}));
  EXPECT_NE(oldstyle, plain);
  EXPECT_NE(both, oldstyle);
  EXPECT_FALSE(measure_.OldstyleFiguresOf(plain));
  EXPECT_TRUE(measure_.OldstyleFiguresOf(oldstyle));
  EXPECT_FALSE(measure_.SmallCapitalsOf(oldstyle));
  EXPECT_TRUE(measure_.OldstyleFiguresOf(both));
  EXPECT_TRUE(measure_.SmallCapitalsOf(both));
  // The same face as text without old-style figures: its figures are drawn as
  // the face's old-style figures, and since this image has none, as they are
  // written.
  EXPECT_EQ(measure_.FaceOf(oldstyle).Style(), measure_.FaceOf(plain).Style());
  EXPECT_EQ(Measured(oldstyle), Measured(plain));
  EXPECT_EQ(NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextOldstyleFigures)), oldstyle);
  EXPECT_TRUE(setting_.FaceFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextOldstyleFigures)).oldstyleFigures);
  EXPECT_FALSE(setting_.FaceFor(block, RunOf(CssFamilyClass::kUnset)).oldstyleFigures);
}

TEST_F(FaceSettingTest, SpacesTextInWholePixelsWithANumberOfItsOwn) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 30)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  const auto spaced = [](std::int16_t thousandths) {
    RunStyle run = RunOf(CssFamilyClass::kUnset);
    run.letterSpacing = thousandths;
    return run;
  };
  const std::uint16_t plain = NumberFor(block, RunOf(CssFamilyClass::kUnset));
  // 3.6 pixels are 4.
  const std::uint16_t apart = NumberFor(block, spaced(120));
  EXPECT_NE(apart, plain);
  EXPECT_EQ(measure_.LetterSpacingOf(plain), 0);
  EXPECT_EQ(measure_.LetterSpacingOf(apart), 4);
  EXPECT_EQ(Measured(apart), Measured(plain) + 4);
  // An amount that comes to as many pixels takes the same number, and one that
  // comes to none takes that of text with no spacing.
  EXPECT_EQ(NumberFor(block, spaced(140)), apart);
  EXPECT_EQ(NumberFor(block, spaced(16)), plain);
  EXPECT_EQ(NumberFor(block, spaced(-16)), plain);
  // Half a pixel rounds up: 1.5 to 2, and -1.5 to -1.
  EXPECT_EQ(setting_.FaceFor(block, spaced(50)).letterSpacing, 2);
  EXPECT_EQ(setting_.FaceFor(block, spaced(-50)).letterSpacing, -1);
  EXPECT_EQ(setting_.FaceFor(block, spaced(-60)).letterSpacing, -2);
  // Text has no spacing in its block's own face, whose style specifies nothing.
  EXPECT_EQ(setting_.FaceFor(block, RunStyle{}).letterSpacing, 0);
}

TEST_F(FaceSettingTest, SpacesTextInProportionToTheStepItIsLaidOutAt) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const auto spacing = [&](std::uint16_t blockSize, std::uint16_t runSize, std::int16_t thousandths) {
    RunStyle run = RunOf(CssFamilyClass::kUnset, 0, runSize);
    run.letterSpacing = thousandths;
    return setting_.FaceFor(BlockOfSize(blockSize), run).letterSpacing;
  };
  // A heading of three times the reader's size with a tenth of an em is laid
  // out at the top step, 30, where a tenth of an em is 3 pixels and not 6.
  EXPECT_EQ(spacing(3000, 1000, 300), 3);
  EXPECT_EQ(spacing(1500, 2000, 300), 3);
  // Text of half the reader's size is laid out at 20, the lowest step, where
  // its tenth of an em is 2 pixels.
  EXPECT_EQ(spacing(1000, 500, 50), 2);
  // Text laid out at the size it asks for has the spacing as it is written: a
  // tenth of the reader's size is 2 pixels, and a tenth of an em of text half
  // again as large is 3.
  EXPECT_EQ(spacing(1000, 1000, 100), 2);
  EXPECT_EQ(spacing(1500, 1000, 100), 2);
  EXPECT_EQ(spacing(1500, 1000, 150), 3);
  // Text of no size does not divide by it.
  EXPECT_EQ(spacing(0, 1000, 100), INT16_MAX);
  EXPECT_EQ(spacing(1000, 0, -100), -INT16_MAX);
  EXPECT_EQ(spacing(1000, 0, 0), 0);
}

TEST_F(FaceSettingTest, LimitsLetterSpacingInProportionToItsStep) {
  for (const auto& [size, most, least] : {std::tuple<std::uint16_t, int, int>{20, 6, -2}, {30, 9, -3}}) {
    ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSerif, size)));
    for (const std::int16_t thousandths : {std::int16_t{310}, std::int16_t{4000}, std::int16_t{32767}}) {
      RunStyle run = RunOf(CssFamilyClass::kUnset);
      run.letterSpacing = thousandths;
      EXPECT_EQ(setting_.FaceFor(BlockOfSize(1000), run).letterSpacing, most) << size << " " << thousandths;
      run.letterSpacing = static_cast<std::int16_t>(-thousandths);
      EXPECT_EQ(setting_.FaceFor(BlockOfSize(1000), run).letterSpacing, least) << size << " " << thousandths;
    }
  }
}

TEST_F(FaceSettingTest, RaisesTextAThirdOfItsBlocksStepPlusAPixelAndLowersItAFifthPlusAPixel) {
  // The reader's size is 20, and the block's step 30. How far text is raised
  // or lowered is a fraction of the block's step, and the text is laid out at
  // the step nearest its own size.
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block = BlockOfSize(1500);
  BlockOf(block);
  const std::uint16_t raised = NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextRaised, 800));
  const std::uint16_t lowered = NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextLowered, 800));
  const std::uint16_t both =
      NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextRaised | bn::epub::kTextLowered, 800));
  const std::uint16_t plain = NumberFor(block, RunOf(CssFamilyClass::kUnset));
  EXPECT_EQ(measure_.RiseOf(raised), 11);
  EXPECT_EQ(measure_.RiseOf(lowered), -7);
  EXPECT_EQ(measure_.RiseOf(both), 4);
  EXPECT_EQ(measure_.RiseOf(plain), 0);
  EXPECT_EQ(measure_.FaceOf(raised).Size(), 24);
  EXPECT_EQ(measure_.FaceOf(plain).Size(), 30);
  EXPECT_EQ(setting_.RiseOf(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextRaised)), 11);
  // In a block of the reader's size, 20: 8 pixels up, and 5 down.
  EXPECT_EQ(setting_.RiseOf(BlockOfSize(1000), RunOf(CssFamilyClass::kUnset, bn::epub::kTextRaised)), 8);
  EXPECT_EQ(setting_.RiseOf(BlockOfSize(1000), RunOf(CssFamilyClass::kUnset, bn::epub::kTextLowered)), -5);
  // And at 24, where a fifth is 4.8, the nearest pixel is 5.
  EXPECT_EQ(setting_.RiseOf(BlockOfSize(1200), RunOf(CssFamilyClass::kUnset, bn::epub::kTextLowered)), -6);
}

TEST_F(FaceSettingTest, AssignsRaisedTextANumberOfItsOwnEvenInTheFaceOfTheTextBesideIt) {
  // At the smallest step, smaller raised text is laid out at that step too, in
  // the same face as the text around it.
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  const std::uint16_t plain = NumberFor(block, RunOf(CssFamilyClass::kUnset));
  const std::uint16_t raised = NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextRaised, 800));
  EXPECT_NE(raised, plain);
  EXPECT_EQ(measure_.FaceOf(raised).Size(), measure_.FaceOf(plain).Size());
  EXPECT_EQ(measure_.FaceOf(raised).Style(), measure_.FaceOf(plain).Style());
  EXPECT_EQ(measure_.FaceOf(raised).Role(), measure_.FaceOf(plain).Role());
  // Raised text of that face shares the number, and lowered text does not.
  EXPECT_EQ(NumberFor(block, RunOf(CssFamilyClass::kSerif, bn::epub::kTextRaised, 900)), raised);
  const std::uint16_t lowered = NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextLowered, 800));
  EXPECT_NE(lowered, raised);
  EXPECT_NE(lowered, plain);
  EXPECT_EQ(setting_.FacesSet(), 3U);
}

TEST_F(FaceSettingTest, LeavesNoNumberWithAFaceAfterForgetting) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  const std::uint16_t plain = NumberFor(block, RunOf(CssFamilyClass::kUnset));
  const std::uint16_t bold = NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextBold));
  EXPECT_TRUE(measure_.FaceOf(bold).Valid());
  setting_.Forget();
  for (std::uint16_t number = 0; number < FaceSetting::kMostFaces; ++number) {
    EXPECT_FALSE(measure_.FaceOf(number).Valid());
    EXPECT_FALSE(measure_.FallbackOf(number).Valid());
  }
  EXPECT_EQ(Measured(plain), 0U);
  // The setting then assigns a run its face again.
  BlockOf(block);
  EXPECT_EQ(Measured(NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextBold))), WidthIn(kSerif, kBold, 20));
  EXPECT_EQ(setting_.FacesSet(), 3U);
}

TEST_F(FaceSettingTest, ForgetsThePreviousChoicesFacesWhenChoosingAgain) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset)), WidthIn(kSerif, kRegular, 20));
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSans, 30)));
  for (std::uint16_t number = 0; number < FaceSetting::kMostFaces; ++number) {
    EXPECT_FALSE(measure_.FaceOf(number).Valid());
  }
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset)), WidthIn(kSans, kRegular, 30));
}

// A block in a cell of a table, in text of `size` thousandths of the reader's.
SegmentBlock CellOfSize(std::uint16_t size) {
  SegmentBlock block = BlockOfSize(size);
  block.style.has = static_cast<std::uint16_t>(block.style.has | bn::epub::kBlockTable);
  block.style.tableDepth = 1;
  return block;
}

TEST_F(FaceSettingTest, GivesTheRowsOfATableTheSameColumnsWhateverTheSizeOfTheirText) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  // An a of the reader's face, the only letter of the test's image that counts.
  const auto letter = static_cast<std::uint16_t>(WidthIn(kSerif, kRegular, 20) * 4);
  // A row in the reader's size, and one that begins with a cell in larger text.
  const BlockMeasures plain = BlockOf(CellOfSize(1000));
  const BlockMeasures large = BlockOf(CellOfSize(1500));
  EXPECT_EQ(plain.characterWidth, letter);
  EXPECT_EQ(large.characterWidth, letter);
  EXPECT_NE(plain.lineHeight, large.lineHeight);
  const std::array<bn::epub::SegmentColumn, 2> needs = {{{.word = 5, .line = 12}, {.word = 4, .line = 9}}};
  bn::layout::RowColumns plainRow;
  bn::layout::RowColumns largeRow;
  ASSERT_TRUE(bn::layout::ShareColumns(2, plain, needs, plainRow));
  ASSERT_TRUE(bn::layout::ShareColumns(2, large, needs, largeRow));
  EXPECT_TRUE(plainRow.shared);
  EXPECT_TRUE(plainRow == largeRow);
  // A block in no cell has no such width.
  EXPECT_EQ(BlockOf(BlockOfSize(1000)).characterWidth, 0);
  // The width is that of the reader's choices.
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSans, 30)));
  EXPECT_EQ(BlockOf(CellOfSize(1000)).characterWidth, WidthIn(kSans, kRegular, 30) * 4);
}

// ---- Faces of an image that is read a face at a time ----

// How many bytes a map uses to hold the test image's header and the faces in
// `faces`.
std::size_t RoomFor(const std::vector<std::uint8_t>& image, const std::vector<FaceSetting::Which>& faces) {
  bn::test::CopyingByteMap map(image);
  FontImage fonts;
  EXPECT_EQ(fonts.Open(map), FontStatus::kOk);
  for (const FaceSetting::Which& which : faces) {
    bn::draw::Face face = bn::draw::FontCatalog(fonts).Find(which.face, which.size);
    EXPECT_TRUE(fonts.Hold(face));
  }
  return map.MappedBytes();
}

TEST_F(FaceSettingTest, MeasuresATablesCharactersTheSameWhicheverFacesAreHeld) {
  bn::test::CopyingByteMap map(image_);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  FaceMeasure measure;
  FaceSetting setting(fonts, measure);
  ASSERT_TRUE(setting.Choose(Choices(FaceRole::kSerif, 20)));
  const std::uint32_t letter = WidthIn(kSerif, kRegular, 20) * 4;
  // Nothing is held when the chapter's first block is in a cell.
  BlockMeasures first;
  setting.MeasureBlock(CellOfSize(1000), first);
  EXPECT_EQ(first.characterWidth, letter);
  // Nor is anything held after the image's faces are released.
  fonts.ReleaseFaces();
  setting.Forget();
  BlockMeasures later;
  setting.MeasureBlock(CellOfSize(1000), later);
  EXPECT_EQ(later.characterWidth, letter);

  // An image with no room for a face: half the reader's size, for every block.
  bn::test::CopyingByteMap full(image_, RoomFor(image_, {}));
  FontImage none;
  ASSERT_EQ(none.Open(full), FontStatus::kOk);
  FaceMeasure noMeasure;
  FaceSetting without(none, noMeasure);
  ASSERT_TRUE(without.Choose(Choices(FaceRole::kSerif, 20)));
  for (const std::uint16_t size : {std::uint16_t{1000}, std::uint16_t{1500}}) {
    BlockMeasures measures;
    without.MeasureBlock(CellOfSize(size), measures);
    EXPECT_EQ(measures.characterWidth, 40) << size;
  }
}

TEST_F(FaceSettingTest, SetsARunWhoseFaceItCannotHoldInTheBlocksOwnFaceAndCountsIt) {
  // Room for the serif's regular and its fallback face, and no more.
  const std::size_t room = RoomFor(image_, {{.face = {{FaceRole::kSerif}, kRegular}, .size = 20},
                                            {.face = {{FaceRole::kFallback}, kRegular}, .size = 20}});
  bn::test::CopyingByteMap map(image_, room);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  FaceMeasure measure;
  FaceSetting setting(fonts, measure);
  ASSERT_TRUE(setting.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockMeasures measures;
  setting.MeasureBlock(block, measures);
  RunMeasures plain;
  setting.MeasureRun(block, RunOf(CssFamilyClass::kUnset), plain);
  RunMeasures bold;
  setting.MeasureRun(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextBold), bold);
  EXPECT_EQ(bold.style, plain.style);
  EXPECT_EQ(setting.RunsNotHeld(), 1U);
  EXPECT_EQ(setting.RunsGivenUp(), 0U);
  EXPECT_EQ(setting.FacesSet(), 1U);
  EXPECT_EQ(fonts.Held(), 2U);
  EXPECT_TRUE(measure.FaceOf(plain.style).Held());
  EXPECT_EQ(measure.FaceOf(plain.style).Style(), kRegular);
  // The setting tries to hold the face again each time, and holds it once there
  // is room.
  setting.MeasureRun(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextBold), bold);
  EXPECT_EQ(setting.RunsNotHeld(), 2U);
}

TEST_F(FaceSettingTest, SetsALineWhoseFaceItCannotHoldInTheBooksFaceAtThatFacesHeight) {
  // Room for the serif's regular at 30 and its fallback face, and no more.
  const std::size_t room = RoomFor(image_, {{.face = {{FaceRole::kSerif}, kRegular}, .size = 30},
                                            {.face = {{FaceRole::kFallback}, kRegular}, .size = 30}});
  bn::test::CopyingByteMap map(image_, room);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  FaceMeasure measure;
  FaceSetting setting(fonts, measure);
  ASSERT_TRUE(setting.Choose(Choices(FaceRole::kSerif, 30)));
  const FaceSetting::FaceLine held = setting.LineIn({FaceRole::kSerif}, kRegular, 30);
  EXPECT_EQ(setting.RunsNotHeld(), 0U);
  const FaceSetting::FaceLine line = setting.LineIn({FaceRole::kSans}, kBold, 20);
  EXPECT_EQ(setting.RunsNotHeld(), 1U);
  EXPECT_EQ(measure.FaceOf(line.style).Size(), 30);
  EXPECT_EQ(line.style, held.style);
  EXPECT_EQ(line.lineHeight, LineOf(kSerif, 30));
  EXPECT_EQ(line.baseline, held.baseline);
}

TEST_F(FaceSettingTest, DoesWithoutAFallbackFaceThatItCannotHold) {
  const std::size_t room = RoomFor(image_, {{.face = {{FaceRole::kSerif}, kRegular}, .size = 20}});
  bn::test::CopyingByteMap map(image_, room);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  FaceMeasure measure;
  FaceSetting setting(fonts, measure);
  ASSERT_TRUE(setting.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockMeasures measures;
  setting.MeasureBlock(block, measures);
  RunMeasures plain;
  setting.MeasureRun(block, RunOf(CssFamilyClass::kUnset), plain);
  EXPECT_TRUE(measure.FaceOf(plain.style).Held());
  EXPECT_FALSE(measure.FallbackOf(plain.style).Valid());
  EXPECT_EQ(setting.RunsNotHeld(), 0U);
  EXPECT_EQ(fonts.Held(), 1U);
}

TEST_F(FaceSettingTest, UsesTheLastFaceUsedWhereItCannotHoldTheBlocksOwnFace) {
  // Room for the serif at 30 pixels, its italic and their fallback, which the
  // first block uses. The second block's own face, at 20, cannot be held.
  const std::size_t room = RoomFor(image_, {{.face = {{FaceRole::kSerif}, kRegular}, .size = 30},
                                            {.face = {{FaceRole::kFallback}, kRegular}, .size = 30},
                                            {.face = {{FaceRole::kSerif}, kItalic}, .size = 30}});
  bn::test::CopyingByteMap map(image_, room);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  FaceMeasure measure;
  FaceSetting setting(fonts, measure);
  ASSERT_TRUE(setting.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock large = BlockOfSize(1500);
  BlockMeasures measures;
  setting.MeasureBlock(large, measures);
  RunMeasures first;
  setting.MeasureRun(large, RunOf(CssFamilyClass::kUnset), first);
  EXPECT_EQ(measure.FaceOf(first.style).Size(), 30);
  RunMeasures italic;
  setting.MeasureRun(large, RunOf(CssFamilyClass::kUnset, bn::epub::kTextItalic), italic);
  EXPECT_NE(italic.style, first.style);
  EXPECT_EQ(measure.FaceOf(italic.style).Style(), kItalic);
  EXPECT_EQ(setting.RunsNotHeld(), 0U);

  const SegmentBlock block = BlockOfSize(1000);
  setting.MeasureBlock(block, measures);
  RunMeasures second;
  setting.MeasureRun(block, RunOf(CssFamilyClass::kUnset), second);
  EXPECT_EQ(second.style, italic.style);
  EXPECT_EQ(setting.RunsNotHeld(), 1U);
}

TEST_F(FaceSettingTest, MeasuresTextAtZeroWidthWhenItCanHoldNoFace) {
  // Room for the image's header and its table of faces, and for no face.
  const std::size_t room = RoomFor(image_, {});
  bn::test::CopyingByteMap map(image_, room);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  FaceMeasure measure;
  FaceSetting setting(fonts, measure);
  ASSERT_TRUE(setting.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockMeasures measures;
  setting.MeasureBlock(block, measures);
  // The setting reads a face's metrics without holding the face.
  EXPECT_EQ(measures.lineHeight, LineOf(kSerif, 20));
  RunMeasures run;
  run.style = 7;
  setting.MeasureRun(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextBold), run);
  EXPECT_EQ(run.style, 0);
  EXPECT_FALSE(measure.FaceOf(0).Valid());
  EXPECT_EQ(setting.RunsNotHeld(), 1U);
  EXPECT_EQ(setting.FacesSet(), 0U);
  const std::array<std::uint8_t, 1> ends{1};
  std::array<std::uint16_t, 1> widths{9};
  std::array<std::uint16_t, 1> hyphens{9};
  measure.Measure("a", run.style, ends, widths, hyphens);
  EXPECT_EQ(widths[0], 0);
}

// ---- Lengths, widths and heights ----

TEST_F(FaceSettingTest, ConvertsAnEmToTheReadersSizeAndABooksPixelToASixteenthOfIt) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 24)));
  EXPECT_EQ(setting_.Pixels(Em(64)), 24);
  EXPECT_EQ(setting_.Pixels(Em(32)), 12);
  EXPECT_EQ(setting_.Pixels(Em(1)), 0);  // Three eighths of a pixel.
  EXPECT_EQ(setting_.Pixels(Em(2)), 1);  // Three quarters.
  EXPECT_EQ(setting_.Pixels(Em(-64)), -24);
  EXPECT_EQ(setting_.Pixels(Em(-2)), -1);
  EXPECT_EQ(setting_.Pixels(Px(8 * 16)), 24);
  EXPECT_EQ(setting_.Pixels(Px(8)), 2);    // One and a half: a half rounds up,
  EXPECT_EQ(setting_.Pixels(Px(-8)), -1);  // below zero as above it.
  EXPECT_EQ(setting_.Pixels(Px(-24)), -4);
  EXPECT_EQ(setting_.Pixels(Percent(100)), 400);
  EXPECT_EQ(setting_.Pixels(Percent(25)), 100);
  EXPECT_EQ(setting_.Pixels(Percent(-5)), -20);
  EXPECT_EQ(setting_.Pixels({.em = 64, .px = 16, .percent = 640}), 24 + 3 + 40);
  EXPECT_EQ(setting_.Pixels({.em = 32767, .px = 32767, .percent = 32767}), 20479);
  EXPECT_EQ(setting_.Pixels({.em = -32768, .px = -32768, .percent = -32768}), -20480);
  // At another size, and on another page.
  ReadingChoices choices = Choices(FaceRole::kSerif, 30);
  choices.pageWidth = 200;
  ASSERT_TRUE(setting_.Choose(choices));
  EXPECT_EQ(setting_.Pixels(Em(64)), 30);
  EXPECT_EQ(setting_.Pixels(Px(8 * 16)), 30);
  EXPECT_EQ(setting_.Pixels(Percent(50)), 100);
}

TEST_F(FaceSettingTest, MakesABlocksLinesThePagesWidthLessItsMarginsAndItsFirstLessItsIndent) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  SegmentBlock block;
  BlockMeasures measures = BlockOf(block);
  EXPECT_EQ(measures.restWidth, 400 * 4);
  EXPECT_EQ(measures.firstWidth, 400 * 4);

  block.style.marginLeft = Em(64);        // 20 pixels.
  block.style.marginRight = Percent(10);  // 40.
  block.style.indent = Em(96);            // 30.
  measures = BlockOf(block);
  EXPECT_EQ(measures.restWidth, 340 * 4);
  EXPECT_EQ(measures.firstWidth, 310 * 4);

  // A first line with a hanging indent is wider than the rest, and reaches no
  // further than the page's edge.
  block.style.indent = Em(-64);
  measures = BlockOf(block);
  EXPECT_EQ(measures.restWidth, 340 * 4);
  EXPECT_EQ(measures.firstWidth, 360 * 4);
  block.style.indent = Em(-640);
  EXPECT_EQ(BlockOf(block).firstWidth, 360 * 4);

  // A negative margin becomes zero: it makes no line wider than the page, and
  // takes no width from the other side's margin. And no margin makes a line
  // narrower than a tenth of the page.
  block.style.marginLeft = Em(-640);
  block.style.indent = {};
  measures = BlockOf(block);
  EXPECT_EQ(measures.restWidth, 360 * 4);
  block.style.marginLeft = Percent(60);
  block.style.marginRight = Percent(60);
  block.style.indent = Percent(50);
  measures = BlockOf(block);
  EXPECT_EQ(measures.restWidth, 40 * 4);
  EXPECT_EQ(measures.firstWidth, 40 * 4);
}

TEST_F(FaceSettingTest, LimitsAMarginToAFractionOfThePagesWidth) {
  // The limit is a fifth of the page's 400 pixels, 80, on either side.
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSerif, 20)));
  SegmentBlock block;
  block.style.marginLeft = Percent(30);
  block.style.marginRight = Em(64 * 5);  // 100 pixels.
  BlockMeasures measures = BlockOf(block);
  EXPECT_EQ(measures.restWidth, 240 * 4);
  EXPECT_EQ(measures.firstWidth, 240 * 4);
  EXPECT_EQ(measures.left, 80 * 4);
  // A margin of 80 stays as it is, and so does a smaller one.
  block.style.marginLeft = Em(256);      // 80.
  block.style.marginRight = Percent(5);  // 20.
  measures = BlockOf(block);
  EXPECT_EQ(measures.restWidth, 300 * 4);
  EXPECT_EQ(measures.left, 80 * 4);
  // On a page 200 wide, the limit is 40.
  ReadingChoices choices = Limited(FaceRole::kSerif, 20);
  choices.pageWidth = 200;
  ASSERT_TRUE(setting_.Choose(choices));
  block.style.marginLeft = Percent(30);
  block.style.marginRight = {};
  EXPECT_EQ(BlockOf(block).restWidth, 160 * 4);
}

TEST_F(FaceSettingTest, LimitsTheCombinedMarginsOfNestedBlocks) {
  // At 20 pixels, a browser indents a quotation 40 of a book's pixels, 50 here,
  // from each side. Two quotations, one inside the other, would be 100 in and
  // are limited to 80, and three are no further in than two.
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSerif, 20)));
  SegmentBlock block;
  for (const auto& [deep, left] : {std::pair{1, 50}, std::pair{2, 80}, std::pair{3, 80}}) {
    block.style.marginLeft = Px(static_cast<std::int16_t>(deep * 320));
    block.style.marginRight = block.style.marginLeft;
    const bn::layout::BlockPlace place = setting_.PlaceOf(block);
    EXPECT_EQ(place.restLeft, left) << deep;
    EXPECT_EQ(place.restWidth, 400 - (2 * left)) << deep;
    EXPECT_EQ(BlockOf(block).restWidth, place.restWidth * 4) << deep;
  }
}

// A block that the book centers at `width`: its element has the width and
// `auto` for both side margins.
SegmentBlock CenteredAt(const StyleLength& width) {
  SegmentBlock block;
  block.style.has = bn::epub::kBlockWidth;
  block.style.breaking = bn::epub::kBreakCentred;
  block.style.width = width;
  return block;
}

TEST_F(FaceSettingTest, SetsACenteredBlockAtItsWidthInTheMiddleOfTheRoom) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  // At 60% of the page's 400 pixels, the block is 240 wide with 80 on each
  // side. Its first line keeps its indent.
  SegmentBlock block = CenteredAt(Percent(60));
  block.style.indent = Em(32);  // 10.
  bn::layout::BlockPlace place = setting_.PlaceOf(block);
  EXPECT_EQ(place.restLeft, 80);
  EXPECT_EQ(place.restWidth, 240);
  EXPECT_EQ(place.firstLeft, 90);
  EXPECT_EQ(place.firstWidth, 230);
  BlockMeasures measures = BlockOf(block);
  EXPECT_EQ(measures.left, 80 * 4);
  EXPECT_EQ(measures.restWidth, 240 * 4);
  EXPECT_EQ(measures.firstWidth, 230 * 4);
  // Inside margins of 20 and 60, it is in the middle of the 320 they leave.
  block.style.indent = {};
  block.style.marginLeft = Em(64);        // 20.
  block.style.marginRight = Percent(15);  // 60.
  place = setting_.PlaceOf(block);
  EXPECT_EQ(place.restLeft, 60);
  EXPECT_EQ(place.restWidth, 240);
  // A width wider than the room leaves the block as wide as its margins
  // allow.
  block.style.width = Em(64 * 30);  // 600.
  place = setting_.PlaceOf(block);
  EXPECT_EQ(place.restLeft, 20);
  EXPECT_EQ(place.restWidth, 320);
  // A width without the bit for `auto` margins is not centered.
  block.style.width = Percent(60);
  block.style.breaking = 0;
  EXPECT_EQ(setting_.PlaceOf(block).restWidth, 320);
}

TEST_F(FaceSettingTest, LimitsHowNarrowACenteredBlockCanGet) {
  // The margin limit is a fifth of the page, 80 pixels, on each side. A
  // block centered at 40% would be 120 in from each side, so it is 240 wide
  // instead of 160. One at 70% is 280 wide, as the book specifies.
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSerif, 20)));
  bn::layout::BlockPlace place = setting_.PlaceOf(CenteredAt(Percent(40)));
  EXPECT_EQ(place.restLeft, 80);
  EXPECT_EQ(place.restWidth, 240);
  place = setting_.PlaceOf(CenteredAt(Percent(70)));
  EXPECT_EQ(place.restLeft, 60);
  EXPECT_EQ(place.restWidth, 280);
}

TEST_F(FaceSettingTest, LimitsTheFirstLinesIndentByItselfAndAddsItToTheMargin) {
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSerif, 20)));
  // An indent of up to 20 stays as it is, and a larger one becomes 20.
  SegmentBlock block;
  block.style.marginLeft = Em(64);  // 20.
  block.style.indent = Em(32);      // 10.
  bn::layout::BlockPlace place = setting_.PlaceOf(block);
  EXPECT_EQ(place.firstLeft, 30);
  EXPECT_EQ(place.firstWidth, 370);
  block.style.indent = Em(96);  // 30.
  place = setting_.PlaceOf(block);
  EXPECT_EQ(place.firstLeft, 40);
  EXPECT_EQ(place.firstWidth, 360);
  // In a block whose margin is limited, such as a paragraph in a quotation, the
  // indent stays, added to the limited margin.
  block.style.marginLeft = Percent(30);
  block.style.indent = Em(32);
  place = setting_.PlaceOf(block);
  EXPECT_EQ(place.restLeft, 80);
  EXPECT_EQ(place.firstLeft, 90);
  EXPECT_EQ(place.restWidth, 320);
  EXPECT_EQ(place.firstWidth, 310);
  EXPECT_EQ(BlockOf(block).firstWidth, 310 * 4);
}

TEST_F(FaceSettingTest, LimitsAHangingIndentByItselfAndToTheEdgeOfThePage) {
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSerif, 20)));
  // A first line with a hanging indent begins as far left as its indent
  // specifies, 20 at the most, and no further left than the page's edge.
  SegmentBlock block;
  block.style.marginLeft = Em(128);  // 40.
  block.style.indent = Em(-32);      // 10.
  bn::layout::BlockPlace place = setting_.PlaceOf(block);
  EXPECT_EQ(place.firstLeft, 30);
  EXPECT_EQ(place.firstWidth, 370);
  block.style.indent = Em(-192);
  place = setting_.PlaceOf(block);
  EXPECT_EQ(place.firstLeft, 20);
  EXPECT_EQ(place.firstWidth, 380);
  block.style.marginLeft = Em(32);
  EXPECT_EQ(setting_.PlaceOf(block).firstLeft, 0);
  // With a limited margin, the first line hangs left of the margin as limited.
  block.style.marginLeft = Percent(30);
  block.style.indent = Em(-32);
  place = setting_.PlaceOf(block);
  EXPECT_EQ(place.restLeft, 80);
  EXPECT_EQ(place.firstLeft, 70);
  EXPECT_EQ(place.firstWidth, 330);
}

TEST_F(FaceSettingTest, KeepsABooksSpacingAsWrittenWithNoLimits) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  SegmentBlock block = BlockOfSize(1000);
  block.style.has |= bn::epub::kBlockLineHeight;
  block.style.lineMultiple = 3000;
  block.style.marginLeft = Percent(40);
  block.style.marginRight = Percent(30);
  block.style.indent = Percent(10);
  block.style.spaceBefore = Em(64 * 20);
  const bn::layout::BlockPlace place = setting_.PlaceOf(block);
  EXPECT_EQ(place.restLeft, 160);
  EXPECT_EQ(place.restWidth, 120);
  EXPECT_EQ(place.firstLeft, 200);
  EXPECT_EQ(place.firstWidth, 80);
  const BlockMeasures measures = BlockOf(block);
  EXPECT_EQ(measures.spaceBefore, 400);
  EXPECT_EQ(measures.lineHeight, 60);
}

TEST_F(FaceSettingTest, AppliesTheDefaultLimitsUnlessTheReaderChoosesOthers) {
  EXPECT_EQ(ReadingChoices{}.spacing, bn::layout::SpacingLimits{});
  // Choosing again with other limits produces other measures.
  SegmentBlock block;
  block.style.marginLeft = Percent(30);
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSerif, 20)));
  EXPECT_EQ(setting_.PlaceOf(block).restLeft, 80);
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  EXPECT_EQ(setting_.PlaceOf(block).restLeft, 120);
}

TEST_F(FaceSettingTest, LimitsAPageTooWideForTheMeasureToTheWidestItCanRepresent) {
  ReadingChoices choices = Choices(FaceRole::kSerif, 20);
  choices.pageWidth = 65535;
  ASSERT_TRUE(setting_.Choose(choices));
  const BlockMeasures measures = BlockOf(SegmentBlock{});
  EXPECT_EQ(measures.restWidth, FaceMeasure::kMostPixels * FaceMeasure::kUnitsToAPixel);
  EXPECT_EQ(measures.firstWidth, measures.restWidth);
  choices.pageWidth = 40000;
  ASSERT_TRUE(setting_.Choose(choices));
  EXPECT_EQ(BlockOf(SegmentBlock{}).restWidth, FaceMeasure::kMostPixels * FaceMeasure::kUnitsToAPixel);
  // A percentage is of the page's width as limited.
  EXPECT_EQ(setting_.Pixels(Percent(100)), FaceMeasure::kMostPixels);
}

TEST_F(FaceSettingTest, SetsALinesHeightAsItsBlockSpecifiesOrByTheReadersFaceAtItsStep) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSans, 20, BodyClass::kSerif)));
  // Where the block specifies nothing: the line height of the reader's kind of
  // face, at the step of the block's text, though the block's own text is in
  // the other kind.
  EXPECT_EQ(BlockOf(BlockOfSize(1000)).lineHeight, LineOf(kSans, 20));
  EXPECT_EQ(BlockOf(BlockOfSize(1400)).lineHeight, LineOf(kSans, 30));

  // A multiple of the step, to the nearest pixel.
  SegmentBlock block = BlockOfSize(1000);
  block.style.has |= bn::epub::kBlockLineHeight;
  block.style.lineMultiple = 1200;
  EXPECT_EQ(BlockOf(block).lineHeight, 24);
  block.style.lineMultiple = 1225;  // 24.5 pixels.
  EXPECT_EQ(BlockOf(block).lineHeight, 25);
  block.style.size = 1400;  // Laid out at 30.
  block.style.lineMultiple = 1500;
  EXPECT_EQ(BlockOf(block).lineHeight, 45);
  block.style.lineMultiple = 1;
  EXPECT_EQ(BlockOf(block).lineHeight, 1);
  block.style.lineMultiple = 65535;
  EXPECT_EQ(BlockOf(block).lineHeight, 1966);

  // A length, where the multiple is zero. A negative length still produces a
  // line a pixel high.
  block.style.lineMultiple = 0;
  block.style.lineHeight = Em(96);
  EXPECT_EQ(BlockOf(block).lineHeight, 30);
  block.style.lineHeight = Em(-96);
  EXPECT_EQ(BlockOf(block).lineHeight, 1);

  // The setting does not read a height that the record holds without the bit
  // that marks it as present.
  block.style.has = bn::epub::kBlockSize;
  block.style.lineMultiple = 3000;
  EXPECT_EQ(BlockOf(block).lineHeight, LineOf(kSans, 30));
}

TEST_F(FaceSettingTest, ReadsALineHeightOfZeroAsNormalWhichIsTheReadersFacesOwn) {
  // This is how the importer writes `line-height: normal`. The setting does not
  // limit it, though the limits would keep lines at 20 no further apart than
  // 30.
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSans, 20, BodyClass::kSerif)));
  SegmentBlock block = BlockOfSize(1000);
  block.style.has |= bn::epub::kBlockLineHeight;
  EXPECT_EQ(BlockOf(block).lineHeight, LineOf(kSans, 20));
  block.style.size = 1400;
  EXPECT_EQ(BlockOf(block).lineHeight, LineOf(kSans, 30));
}

TEST_F(FaceSettingTest, LimitsALineHeightInProportionToItsStep) {
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSans, 20, BodyClass::kSerif)));
  // At 20, 18 apart at the least and 30 at the most.
  SegmentBlock block = BlockOfSize(1000);
  block.style.has |= bn::epub::kBlockLineHeight;
  for (const auto& [multiple, high] :
       {std::pair<std::uint16_t, int>{1, 18}, {600, 18}, {1200, 24}, {1500, 30}, {3000, 30}, {65535, 30}}) {
    block.style.lineMultiple = multiple;
    EXPECT_EQ(BlockOf(block).lineHeight, high) << multiple;
  }
  // At 30, 27 and 45, and a length is limited the same way.
  block.style.size = 1400;
  block.style.lineMultiple = 1;
  EXPECT_EQ(BlockOf(block).lineHeight, 27);
  block.style.lineMultiple = 0;
  block.style.lineHeight = Em(-96);
  EXPECT_EQ(BlockOf(block).lineHeight, 27);
  block.style.lineHeight = Em(128);
  EXPECT_EQ(BlockOf(block).lineHeight, 40);
  block.style.lineHeight = Percent(100);
  EXPECT_EQ(BlockOf(block).lineHeight, 45);
}

TEST_F(FaceSettingTest, SetsTheSpacesAboveAndBelowABlockToItsLengthsAndNeverBelowZero) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  SegmentBlock block;
  block.style.spaceBefore = Em(64);
  block.style.spaceAfter = Px(8 * 8);
  BlockMeasures measures = BlockOf(block);
  EXPECT_EQ(measures.spaceBefore, 20);
  EXPECT_EQ(measures.spaceAfter, 10);
  block.style.spaceBefore = Em(-64);
  block.style.spaceAfter = Percent(-50);
  measures = BlockOf(block);
  EXPECT_EQ(measures.spaceBefore, 0);
  EXPECT_EQ(measures.spaceAfter, 0);
}

TEST_F(FaceSettingTest, ChargesForHyphensTheSquaresOfGapsAtTheBlocksStep) {
  // Gaps of an em, two ems and half an em: at 20 pixels, 80, 160 and 40
  // quarters of a pixel, and at 30, 120, 240 and 60.
  ReadingChoices choices = Choices(FaceRole::kSerif, 20);
  choices.raggedHyphens = {.hyphen = 1000, .inARow = 2000, .beforeLastLine = 500};
  ASSERT_TRUE(setting_.Choose(choices));
  BlockMeasures measures = BlockOf(BlockOfSize(1000));
  EXPECT_EQ(measures.hyphenPenalty, 6400U);
  EXPECT_EQ(measures.hyphenCosts, (HyphenCosts{.inARow = 25600, .beforeLastLine = 1600}));
  measures = BlockOf(BlockOfSize(1500));  // Laid out at 30.
  EXPECT_EQ(measures.hyphenPenalty, 14400U);
  EXPECT_EQ(measures.hyphenCosts, (HyphenCosts{.inARow = 57600, .beforeLastLine = 3600}));

  // A gap of 0 costs nothing, and a cost stops at the most that 32 bits hold.
  choices.raggedHyphens = {.hyphen = 0, .inARow = 0, .beforeLastLine = 0};
  ASSERT_TRUE(setting_.Choose(choices));
  measures = BlockOf(BlockOfSize(1000));
  EXPECT_EQ(measures.hyphenPenalty, 0U);
  EXPECT_EQ(measures.hyphenCosts, HyphenCosts{});
  EXPECT_EQ(bn::layout::GapCost(65535, 1000), std::numeric_limits<std::uint32_t>::max());
}

TEST_F(FaceSettingTest, ChargesForHyphensAsTheBlocksLinesAreAligned) {
  ReadingChoices choices = Choices(FaceRole::kSerif, 20);
  choices.raggedHyphens = {.hyphen = 1000, .inARow = 0, .beforeLastLine = 0};
  choices.justifiedHyphens = {.hyphen = 500, .inARow = 0, .beforeLastLine = 0};
  SegmentBlock justified = BlockOfSize(1000);
  justified.style.has |= bn::epub::kBlockAlign;
  justified.style.align = bn::epub::AlignNumber(bn::epub::StyleAlign::kJustify);
  const SegmentBlock unaligned = BlockOfSize(1000);

  // As in the book: an em for the block without an alignment, half an em for
  // the justified one.
  ASSERT_TRUE(setting_.Choose(choices));
  EXPECT_EQ(BlockOf(unaligned).hyphenPenalty, 6400U);
  EXPECT_EQ(BlockOf(justified).hyphenPenalty, 1600U);
  // Ragged: both are ragged.
  choices.justification = bn::layout::Justification::kRagged;
  ASSERT_TRUE(setting_.Choose(choices));
  EXPECT_EQ(BlockOf(unaligned).hyphenPenalty, 6400U);
  EXPECT_EQ(BlockOf(justified).hyphenPenalty, 6400U);
  // Justified: both are justified.
  choices.justification = bn::layout::Justification::kJustified;
  ASSERT_TRUE(setting_.Choose(choices));
  EXPECT_EQ(BlockOf(unaligned).hyphenPenalty, 1600U);
  EXPECT_EQ(BlockOf(justified).hyphenPenalty, 1600U);
}

TEST_F(FaceSettingTest, LimitsTheSpacesAboveAndBelowABlockToAFractionOfThePagesHeight) {
  // The limit is 180 of the page's 600 pixels. Seven ems at 20, 140, stay as
  // they are, and so does 30% of the page's width, 120. Ten ems, and the page's
  // width, become 180.
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSerif, 20)));
  SegmentBlock block;
  block.style.spaceBefore = Em(64 * 7);
  block.style.spaceAfter = Percent(30);
  BlockMeasures measures = BlockOf(block);
  EXPECT_EQ(measures.spaceBefore, 140);
  EXPECT_EQ(measures.spaceAfter, 120);
  block.style.spaceBefore = Em(64 * 10);
  block.style.spaceAfter = Percent(100);
  measures = BlockOf(block);
  EXPECT_EQ(measures.spaceBefore, 180);
  EXPECT_EQ(measures.spaceAfter, 180);
  // On a page 300 high, the limit is 90.
  ReadingChoices choices = Limited(FaceRole::kSerif, 20);
  choices.pageHeight = 300;
  ASSERT_TRUE(setting_.Choose(choices));
  measures = BlockOf(block);
  EXPECT_EQ(measures.spaceBefore, 90);
  EXPECT_EQ(measures.spaceAfter, 90);
}

TEST_F(FaceSettingTest, FitsAPictureToThePage) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block;
  SegmentPicture picture{.number = 0, .width = 200, .height = 150, .sized = true};
  // A picture keeps its size where it fits, is scaled down to the page's width,
  // and is never higher than the page.
  EXPECT_EQ(setting_.PictureHeight(block, {.file = &picture}), 150);
  picture = {.number = 0, .width = 800, .height = 300, .sized = true};
  EXPECT_EQ(setting_.PictureHeight(block, {.file = &picture}), 150);
  picture = {.number = 0, .width = 801, .height = 3, .sized = true};
  EXPECT_EQ(setting_.PictureHeight(block, {.file = &picture}), 1);
  picture = {.number = 0, .width = 100, .height = 5000, .sized = true};
  EXPECT_EQ(setting_.PictureHeight(block, {.file = &picture}), 600);
  picture = {.number = 0, .width = 65535, .height = 65535, .sized = true};
  EXPECT_EQ(setting_.PictureHeight(block, {.file = &picture}), 400);

  // A picture whose size is not known is as high as the document declares it,
  // or as high as a picture about which nothing is known.
  picture.sized = false;
  EXPECT_EQ(setting_.PictureHeight(block, {.height = Em(128), .file = &picture}), 40);
  EXPECT_EQ(setting_.PictureHeight(block, {.height = Em(128)}), 40);
  EXPECT_EQ(setting_.PictureHeight(block, {.height = Px(800)}), 100);
  EXPECT_EQ(setting_.PictureHeight(block, {.height = Em(6400)}), 600);
  EXPECT_EQ(setting_.PictureHeight(block, {.width = Em(640)}), FaceSetting::kUnknownPicture);
  EXPECT_EQ(setting_.PictureHeight(block, {.height = Em(-64)}), FaceSetting::kUnknownPicture);
  EXPECT_EQ(setting_.PictureHeight(block, {.height = Percent(50)}), FaceSetting::kUnknownPicture);
  picture = {.number = 0, .width = 0, .height = 150, .sized = true};
  EXPECT_EQ(setting_.PictureHeight(block, {.file = &picture}), FaceSetting::kUnknownPicture);
  picture = {.number = 0, .width = 150, .height = 0, .sized = true};
  EXPECT_EQ(setting_.PictureHeight(block, {.file = &picture}), FaceSetting::kUnknownPicture);

  // On a page of no height, a picture is a pixel high.
  ReadingChoices choices = Choices(FaceRole::kSerif, 20);
  choices.pageHeight = 0;
  ASSERT_TRUE(setting_.Choose(choices));
  EXPECT_EQ(setting_.PictureHeight(block, {}), 1);
}

TEST_F(FaceSettingTest, SizesAPictureAsTheBookDeclaresItAndKeepsItsShape) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  SegmentBlock block;
  const SegmentPicture picture{.number = 0, .width = 200, .height = 150, .sized = true};
  // A picture that the book declares at its own size, in CSS pixels, is as high
  // as one that declares nothing, whatever the reader's size.
  EXPECT_EQ(setting_.PictureHeight(block, {.file = &picture}), 150);
  EXPECT_EQ(setting_.PictureHeight(block, {.width = Px(1600), .file = &picture}), 150);
  EXPECT_EQ(setting_.PictureHeight(block, {.width = Px(1600), .height = Px(1200), .file = &picture}), 150);
  // A declared width sets the height in proportion, and a declared height is
  // the height.
  EXPECT_EQ(setting_.PictureHeight(block, {.width = Px(800), .file = &picture}), 75);
  EXPECT_EQ(setting_.PictureHeight(block, {.height = Px(800), .file = &picture}), 100);
  EXPECT_EQ(setting_.PictureHeight(block, {.width = Em(320), .file = &picture}), 75);  // 5em, 100 pixels.
  EXPECT_EQ(setting_.PictureHeight(block, {.height = Em(64), .file = &picture}), 20);
  // Where the book declares both, the picture keeps its shape within them.
  EXPECT_EQ(setting_.PictureHeight(block, {.width = Px(800), .height = Px(800), .file = &picture}), 75);
  EXPECT_EQ(setting_.PictureHeight(block, {.width = Px(1600), .height = Px(400), .file = &picture}), 50);
  // A percentage of the width is of the block's lines; one of the height
  // counts for nothing.
  EXPECT_EQ(setting_.PictureHeight(block, {.width = Percent(50), .file = &picture}), 150);
  EXPECT_EQ(setting_.PictureHeight(block, {.width = Percent(100), .file = &picture}), 300);
  EXPECT_EQ(setting_.PictureHeight(block, {.height = Percent(50), .file = &picture}), 150);
  EXPECT_EQ(setting_.PictureHeight(block, {.width = Px(800), .height = Percent(100), .file = &picture}), 75);
  // A length that is not positive declares nothing.
  EXPECT_EQ(setting_.PictureHeight(block, {.width = Px(-800), .file = &picture}), 150);
  EXPECT_EQ(setting_.PictureHeight(block, {.height = Em(-64), .file = &picture}), 150);
  // A picture declared wider than its own pixels is enlarged, up to the width
  // of the block's lines, and a declared height that would make it wider than
  // them gives way to them.
  EXPECT_EQ(setting_.PictureHeight(block, {.width = Px(3200), .file = &picture}), 300);
  EXPECT_EQ(setting_.PictureHeight(block, {.width = Px(4800), .file = &picture}), 300);
  EXPECT_EQ(setting_.PictureHeight(block, {.height = Px(8000), .file = &picture}), 300);

  // In a block with margins, the picture fits within its first line, and a
  // percentage is of the width of its lines: here 340 pixels, and the first 310.
  block.style.marginLeft = Em(64);        // 20 pixels.
  block.style.marginRight = Percent(10);  // 40.
  block.style.indent = Em(96);            // 30.
  const SegmentPicture wide{.number = 0, .width = 620, .height = 100, .sized = true};
  EXPECT_EQ(setting_.PictureHeight(block, {.file = &wide}), 50);
  EXPECT_EQ(setting_.PictureHeight(block, {.width = Percent(50), .file = &wide}), 27);  // 170 wide.
  EXPECT_EQ(setting_.PictureHeight(block, {.file = &picture}), 150);

  // Nothing but the width of the block's lines and the page's height limits it.
  ReadingChoices choices = Choices(FaceRole::kSerif, 20);
  choices.pageHeight = 120;
  ASSERT_TRUE(setting_.Choose(choices));
  EXPECT_EQ(setting_.PictureHeight(SegmentBlock{}, {.height = Px(1600), .file = &picture}), 120);
}

TEST_F(FaceSettingTest, FitsAPictureInACellWithinTheCellLessTheFirstLinesIndent) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  SegmentBlock block;
  const SegmentPicture picture{.number = 0, .width = 200, .height = 150, .sized = true};
  // A cell's room is in quarters of a pixel. The line keeps its page
  // height even when the picture is too wide for the proposed cell.
  const auto narrow = setting_.MeasurePicture(block, {.file = &picture, .cellRoom = 400});
  EXPECT_EQ(narrow.height, 150);
  EXPECT_TRUE(narrow.widerThanCell);
  EXPECT_FALSE(setting_.MeasurePicture(block, {.file = &picture, .cellRoom = 800}).widerThanCell);
  // A percentage of the width is still of the block's lines: half of 400.
  EXPECT_TRUE(setting_.MeasurePicture(block, {.width = Percent(50), .file = &picture, .cellRoom = 400}).widerThanCell);
  EXPECT_FALSE(setting_.MeasurePicture(block, {.width = Percent(50), .file = &picture, .cellRoom = 800}).widerThanCell);
  // The first line's indent of 30 pixels comes off a cell 200 wide.
  block.style.indent = Em(96);
  EXPECT_TRUE(setting_.MeasurePicture(block, {.file = &picture, .cellRoom = 800}).widerThanCell);
  EXPECT_FALSE(setting_.MeasurePicture(block, {.file = &picture, .firstLine = false, .cellRoom = 800}).widerThanCell);
  EXPECT_FALSE(setting_.MeasurePicture(block, {.cellRoom = 3}).widerThanCell);
}

TEST_F(FaceSettingTest, SizesAPictureAmongTheWordsByTheTextAroundItAndHoldsItToItsLine) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  SegmentBlock block;
  BlockOf(block);
  // Lines of the serif at 20 are 30 apart, with the baseline 20 below the top:
  // its ascent of 16 and half of what is left over beside its descent of 5.
  ASSERT_EQ(setting_.Baseline(block, 30), 20);
  const std::uint16_t text = NumberFor(block, RunOf(CssFamilyClass::kSerif));
  const std::uint16_t larger = NumberFor(block, RunOf(CssFamilyClass::kSerif, 0, 1500));
  // A cross a book shows 14 CSS pixels high beside its 16: 18 pixels beside
  // text of 20, which stands on the baseline.
  const SegmentPicture cross{.number = 3, .width = 14, .height = 14, .sized = true};
  bn::layout::InlinePicture fitted = setting_.MeasureInline(block, {.file = &cross}, text);
  EXPECT_TRUE(fitted.drawn);
  EXPECT_EQ(fitted.width, 18);
  EXPECT_EQ(fitted.height, 18);
  EXPECT_EQ(fitted.below, 0);
  EXPECT_EQ(fitted.style, bn::layout::PictureStyle(4 * 18));
  EXPECT_EQ(Measured(fitted.style, "\x1A"), 18U);
  // Beside text of 30, 26 pixels, which reach down from the line's top.
  fitted = setting_.MeasureInline(block, {.file = &cross}, larger);
  EXPECT_EQ(fitted.height, 26);
  EXPECT_EQ(fitted.below, 6);
  // As the book declares it, in ems of its text.
  fitted = setting_.MeasureInline(block, {.height = Em(32), .file = &cross}, text);
  EXPECT_EQ(fitted.height, 10);
  // No higher than the line, and as wide as that leaves it.
  const SegmentPicture tall{.number = 4, .width = 14, .height = 28, .sized = true};
  fitted = setting_.MeasureInline(block, {.file = &tall}, larger);
  EXPECT_EQ(fitted.height, 30);
  EXPECT_EQ(fitted.width, 15);
  EXPECT_EQ(fitted.below, 10);
  // A picture whose size the chapter does not record is not drawn.
  EXPECT_FALSE(setting_.MeasureInline(block, {.height = Em(64)}, text).drawn);
}

TEST_F(FaceSettingTest, HoldsAPictureAmongTheWordsToTheNarrowerOfABlocksLinesOrToItsCell) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  SegmentBlock block;
  // A band 160 CSS pixels wide and 10 high: 13 pixels high beside text of 20,
  // and 208 wide, where the lines are 400.
  const SegmentPicture band{.number = 5, .width = 160, .height = 10, .sized = true};
  BlockOf(block);
  std::uint16_t text = NumberFor(block, RunOf(CssFamilyClass::kSerif));
  bn::layout::InlinePicture fitted = setting_.MeasureInline(block, {.file = &band}, text);
  EXPECT_EQ(fitted.width, 208);
  EXPECT_EQ(fitted.height, 13);
  // Lines of 340, and a first line of 190 with its indent of 150.
  block.style.marginLeft = Em(64);        // 20 pixels.
  block.style.marginRight = Percent(10);  // 40.
  block.style.indent = Em(480);           // 150.
  BlockOf(block);
  text = NumberFor(block, RunOf(CssFamilyClass::kSerif));
  fitted = setting_.MeasureInline(block, {.file = &band}, text);
  EXPECT_EQ(fitted.width, 190);
  EXPECT_EQ(fitted.height, 12);
  // In a cell 100 pixels wide, less the indent where the first line is
  // narrower, but never less than a pixel.
  block.style.indent = Em(32);  // 10.
  BlockOf(block);
  text = NumberFor(block, RunOf(CssFamilyClass::kSerif));
  fitted = setting_.MeasureInline(block, {.file = &band, .cellRoom = 400}, text);
  EXPECT_EQ(fitted.width, 90);
  EXPECT_EQ(fitted.height, 6);
  EXPECT_EQ(setting_.MeasureInline(block, {.file = &band, .cellRoom = 4}, text).width, 1);
}

TEST_F(FaceSettingTest, DropsNoCapitalInAnImageWithNoOutlines) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  bn::layout::DroppedMeasures dropped{.lines = 3, .width = 77};
  RunStyle run;
  run.size = 3000;
  setting_.MeasureDropped(block, {.letters = "T", .run = run}, dropped);
  EXPECT_EQ(dropped.lines, 0);
  EXPECT_EQ(dropped.width, 0);
  DroppedCapital letter;
  EXPECT_FALSE(setting_.Dropped(block, {.letters = "T", .run = run}, letter));
  EXPECT_EQ(letter.lines, 0);
}

// ---- A capital that is dropped ----

// An outline of a box, in units.
std::vector<std::uint8_t> BoxOutline(int left, int bottom, int right, int top) {
  return bn::test::OutlineOf({bn::test::BoxContour(left, bottom, right, top)});
}

// The test image, with outlines for the serif in regular and italic and for the
// sans in regular: a T and an opening quotation mark, each a box, with each
// face's T a different width. Capitals are 700 units of 1,000 high. The serif
// in regular also has a C, a J, a Q and a Y whose boxes reach 100, 200, 300 and
// 750 units below the baseline, as a letter's tail does.
std::vector<std::uint8_t> ImageWithOutlines() {
  bn::test::ImageOutlines serif;
  serif.role = kSerif;
  serif.style = kRegular;
  serif.glyphs['T'] = {.advance = 700, .bytes = BoxOutline(100, 0, 600, 700)};
  serif.glyphs[0x201C] = {.advance = 410, .bytes = BoxOutline(50, 400, 350, 700)};
  serif.glyphs['C'] = {.advance = 700, .bytes = BoxOutline(100, -100, 600, 700)};
  serif.glyphs['J'] = {.advance = 700, .bytes = BoxOutline(100, -200, 600, 700)};
  serif.glyphs['Q'] = {.advance = 700, .bytes = BoxOutline(100, -300, 600, 700)};
  serif.glyphs['Y'] = {.advance = 700, .bytes = BoxOutline(100, -750, 600, 700)};
  bn::test::ImageOutlines italic;
  italic.role = kSerif;
  italic.style = kItalic;
  italic.glyphs['T'] = {.advance = 800, .bytes = BoxOutline(150, 0, 750, 700)};
  bn::test::ImageOutlines sans;
  sans.role = kSans;
  sans.style = kRegular;
  sans.glyphs['T'] = {.advance = 600, .bytes = BoxOutline(100, 0, 500, 700)};
  return bn::test::WithOutlines(TestImage(), {serif, italic, sans});
}

// A left margin of `pixels` of the page's pixels, at the size of 20 that these
// tests use: a pixel as a book writes one is 20/16 of the page's pixels, and a
// length holds a book's pixels in eighths.
StyleLength MarginOf(std::int32_t pixels) {
  return {.em = 0, .px = static_cast<std::int16_t>(pixels * 8 * 16 / 20), .percent = 0};
}

class DroppedCapitalTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(fonts_.Open(image_), FontStatus::kOk);
    // The serif at 20: lines 30 apart.
    ASSERT_TRUE(setting_.Choose({.kind = FaceRole::kSerif,
                                 .size = 20,
                                 .body = BodyClass::kSerif,
                                 .pageWidth = 400,
                                 .pageHeight = 600,
                                 .spacing = bn::layout::kNoSpacingLimits,
                                 .raggedHyphens = bn::layout::kRaggedHyphens,
                                 .justifiedHyphens = bn::layout::kJustifiedHyphens}));
  }

  static RunStyle Sized(std::uint16_t size, std::uint16_t bits = 0,
                        CssFamilyClass familyClass = CssFamilyClass::kUnset) {
    return RunOf(familyClass, bits, size);
  }

  // The measures of `codePoint` in the outline face of `role` and `style`, at
  // the letter's size.
  LetterMeasures MeasuredIn(std::uint8_t role, std::uint8_t style, std::uint32_t codePoint,
                            const DroppedCapital& letter) const {
    const bn::draw::OutlineFace face = fonts_.FindOutlines(static_cast<FaceRole>(role), style);
    bn::draw::OutlineGlyph glyph;
    EXPECT_TRUE(face.Find(codePoint, glyph));
    const std::expected<LetterMeasures, LetterStatus> measures =
        LetterPainter::Measure(glyph, face.Units(), letter.size);
    EXPECT_TRUE(measures.has_value());
    return measures.value_or(LetterMeasures{});
  }

  std::vector<std::uint8_t> image_ = ImageWithOutlines();
  FontImage fonts_;
  FaceMeasure measure_;
  FaceSetting setting_{fonts_, measure_};
  const SegmentBlock block_ = BlockOfSize(1000);
};

TEST_F(DroppedCapitalTest, StandsBesideTwoOrThreeLinesByItsSizeRelativeToItsBlock) {
  DroppedCapital letter;
  EXPECT_FALSE(setting_.Dropped(block_, {.letters = "T", .run = Sized(1799)}, letter));
  EXPECT_EQ(letter.lines, 0);
  for (const auto& [size, lines] : {std::pair<std::uint16_t, int>{1800, 2}, {3000, 2}, {4000, 2}, {4001, 3}}) {
    ASSERT_TRUE(setting_.Dropped(block_, {.letters = "T", .run = Sized(size)}, letter)) << size;
    EXPECT_EQ(letter.lines, lines) << size;
    // It stands on the baseline of the last line beside it.
    EXPECT_EQ(letter.below, 30 * (lines - 1)) << size;
  }
}

TEST_F(DroppedCapitalTest, StandsBesideOneMoreLineForEachLineItsTailReachesInto) {
  // The lines are 30 pixels apart, in a face with an ascent of 16 and a
  // descent of 5. So the next line's text begins 14 pixels below the
  // baseline that the capital stands on.
  DroppedCapital plain;
  ASSERT_TRUE(setting_.Dropped(block_, {.letters = "T", .run = Sized(3000)}, plain));
  ASSERT_EQ(plain.lines, 2);
  for (const auto& [capital, lines] : {std::pair<char, int>{'J', 2}, {'Q', 3}, {'Y', 4}}) {
    DroppedCapital letter;
    ASSERT_TRUE(setting_.Dropped(block_, {.letters = std::string_view(&capital, 1), .run = Sized(3000)}, letter))
        << capital;
    const LetterMeasures measures = MeasuredIn(kSerif, kRegular, static_cast<std::uint8_t>(capital), letter);
    const int tail = measures.height - measures.top;
    EXPECT_EQ(letter.lines, lines) << capital;
    // Its tail reaches into every line beside it after the second, and no
    // further.
    EXPECT_GT(tail, 14 + (30 * (lines - 3))) << capital;
    EXPECT_LE(tail, 14 + (30 * (lines - 2))) << capital;
    // It is as large as a capital with no tail, and stands on the same
    // baseline: the second line's.
    EXPECT_EQ(letter.size, plain.size) << capital;
    EXPECT_EQ(letter.below, 30) << capital;
    bn::layout::DroppedMeasures dropped;
    setting_.MeasureDropped(block_, {.letters = std::string_view(&capital, 1), .run = Sized(3000)}, dropped);
    EXPECT_EQ(dropped.lines, lines) << capital;
  }
}

TEST_F(DroppedCapitalTest, LetsATailReachAsFarAsTheTextsDescentHoweverCloseTheLinesAre) {
  // Lines 18 pixels apart leave 2 pixels between a baseline and the top of
  // the face's ascent on the next line. The text's own descenders reach 5
  // pixels below the baseline, so a tail may reach that far too.
  SegmentBlock close = block_;
  close.style.has |= bn::epub::kBlockLineHeight;
  close.style.lineMultiple = 900;
  DroppedCapital letter;
  ASSERT_TRUE(setting_.Dropped(close, {.letters = "C", .run = Sized(3000)}, letter));
  const LetterMeasures measures = MeasuredIn(kSerif, kRegular, 'C', letter);
  const int tail = measures.height - measures.top;
  ASSERT_GT(tail, 2);
  ASSERT_LE(tail, 5);
  EXPECT_EQ(letter.lines, 2);
  // A tail that reaches further adds a line.
  ASSERT_TRUE(setting_.Dropped(close, {.letters = "J", .run = Sized(3000)}, letter));
  EXPECT_EQ(letter.lines, 3);
  EXPECT_EQ(letter.below, 18);
}

TEST_F(DroppedCapitalTest, IsAsHighAsTheLinesItStandsBesideLessOneAndTheTextsCapitals) {
  // The text's capitals at 20 are 14 pixels high, 896 sixty-fourths.
  const bn::draw::OutlineFace serif = fonts_.FindOutlines(FaceRole::kSerif, kRegular);
  for (const auto& [size, lines] : {std::pair<std::uint16_t, int>{3000, 2}, {5000, 3}}) {
    DroppedCapital letter;
    ASSERT_TRUE(setting_.Dropped(block_, {.letters = "T", .run = Sized(size)}, letter));
    EXPECT_EQ(letter.lines, lines);
    const auto wanted = static_cast<std::uint32_t>((30 * 64 * (lines - 1)) + 896);
    EXPECT_EQ(letter.size, LetterPainter::SizeForCapitals(serif, wanted));
    EXPECT_NEAR(static_cast<double>(LetterPainter::CapitalsAt(serif, letter.size)), wanted, 1.0) << lines;
    // So its picture is as high as its capitals, to a pixel.
    const LetterMeasures measures = MeasuredIn(kSerif, kRegular, 'T', letter);
    EXPECT_NEAR(measures.height, wanted / 64.0, 1.0);
  }
}

TEST_F(DroppedCapitalTest, NarrowsTheLinesBesideItByItsInkAndAThirdOfTheStep) {
  DroppedCapital letter;
  ASSERT_TRUE(setting_.Dropped(block_, {.letters = "T", .run = Sized(3000)}, letter));
  const LetterMeasures measures = MeasuredIn(kSerif, kRegular, 'T', letter);
  ASSERT_GT(measures.width, 0);
  // Its ink begins where it stands.
  ASSERT_EQ(letter.glyphs, 1);
  EXPECT_EQ(letter.pen[0] + measures.left, 0);
  EXPECT_EQ(letter.across, measures.width);
  EXPECT_EQ(letter.width, measures.width + 7);
  bn::layout::DroppedMeasures dropped;
  setting_.MeasureDropped(block_, {.letters = "T", .run = Sized(3000)}, dropped);
  EXPECT_EQ(dropped.lines, 2);
  EXPECT_EQ(dropped.width, letter.width * FaceMeasure::kUnitsToAPixel);
}

TEST_F(DroppedCapitalTest, PlacesEachCharacterByThePreviousOnesAdvanceRoundedToAWholePixel) {
  DroppedCapital letter;
  ASSERT_TRUE(setting_.Dropped(block_, {.letters = "\xE2\x80\x9CT", .run = Sized(3000)}, letter));
  ASSERT_EQ(letter.glyphs, 2);
  const LetterMeasures quote = MeasuredIn(kSerif, kRegular, 0x201C, letter);
  const LetterMeasures tee = MeasuredIn(kSerif, kRegular, 'T', letter);
  // The mark's advance is nearer to the whole pixel above it, and the pen moves
  // to that pixel.
  ASSERT_GE(quote.advance % 4, 2);
  EXPECT_EQ(letter.pen[0], -quote.left);
  EXPECT_EQ(letter.pen[1], letter.pen[0] + ((quote.advance + 2) / 4));
  EXPECT_EQ(letter.across, letter.pen[1] + tee.left + tee.width);
  EXPECT_EQ(letter.width, letter.across + 7);
}

TEST_F(DroppedCapitalTest, UsesTheOutlinesOfItsRunsFace) {
  DroppedCapital letter;
  ASSERT_TRUE(setting_.Dropped(block_, {.letters = "T", .run = Sized(3000, bn::epub::kTextItalic)}, letter));
  EXPECT_EQ(letter.face.Role(), FaceRole::kSerif);
  EXPECT_EQ(letter.face.Style(), kItalic);
  EXPECT_EQ(letter.across, MeasuredIn(kSerif, kItalic, 'T', letter).width);
  // Bold has no outlines of its own, so the letter uses the nearest style,
  // regular.
  ASSERT_TRUE(setting_.Dropped(block_, {.letters = "T", .run = Sized(3000, bn::epub::kTextBold)}, letter));
  EXPECT_EQ(letter.face.Style(), kRegular);
  // The sans, in a book whose text is in the serif.
  ASSERT_TRUE(setting_.Dropped(block_, {.letters = "T", .run = Sized(3000, 0, CssFamilyClass::kSans)}, letter));
  EXPECT_EQ(letter.face.Role(), FaceRole::kSans);
  EXPECT_EQ(letter.across, MeasuredIn(kSans, kRegular, 'T', letter).width);
}

TEST_F(DroppedCapitalTest, IsNotDroppedWithoutAnOutlineForEveryCharacterOrRoomBesideIt) {
  DroppedCapital letter;
  EXPECT_FALSE(setting_.Dropped(block_, {.letters = "A", .run = Sized(3000)}, letter));
  EXPECT_FALSE(setting_.Dropped(block_, {.letters = "TA", .run = Sized(3000)}, letter));
  EXPECT_FALSE(setting_.Dropped(block_, {.letters = "", .run = Sized(3000)}, letter));
  EXPECT_FALSE(setting_.Dropped(block_, {.letters = "\xE2\x80", .run = Sized(3000)}, letter));  // Cut short.
  EXPECT_FALSE(setting_.Dropped(block_, {.letters = "TTTT", .run = Sized(3000)}, letter));  // More than there may be.
  // The monospace face has no outlines.
  EXPECT_FALSE(setting_.Dropped(block_, {.letters = "T", .run = Sized(3000, 0, CssFamilyClass::kMono)}, letter));
  bn::layout::DroppedMeasures dropped{.lines = 3, .width = 77};
  setting_.MeasureDropped(block_, {.letters = "A", .run = Sized(3000)}, dropped);
  EXPECT_EQ(dropped.lines, 0);
  EXPECT_EQ(dropped.width, 0);

  // The lines beside it must not be narrower than a tenth of the page's text,
  // 40 pixels.
  ASSERT_TRUE(setting_.Dropped(block_, {.letters = "T", .run = Sized(5000)}, letter));
  const std::int32_t room = 400 - 40 - letter.width;
  SegmentBlock narrow = block_;
  narrow.style.has = static_cast<std::uint16_t>(narrow.style.has | bn::epub::kBlockMarginLeft);
  narrow.style.marginLeft = MarginOf(room - 2);
  EXPECT_TRUE(setting_.Dropped(narrow, {.letters = "T", .run = Sized(5000)}, letter));
  narrow.style.marginLeft = MarginOf(room + 2);
  EXPECT_FALSE(setting_.Dropped(narrow, {.letters = "T", .run = Sized(5000)}, letter));
}

TEST_F(DroppedCapitalTest, LeavesTheMeasuresNumbersUnchanged) {
  BlockMeasures measures;
  setting_.MeasureBlock(block_, measures);
  RunMeasures run;
  setting_.MeasureRun(block_, RunStyle{}, run);
  const std::uint32_t set = setting_.FacesSet();
  DroppedCapital letter;
  ASSERT_TRUE(setting_.Dropped(block_, {.letters = "T", .run = Sized(3000, bn::epub::kTextItalic)}, letter));
  bn::layout::DroppedMeasures dropped;
  setting_.MeasureDropped(block_, {.letters = "T", .run = Sized(3000, bn::epub::kTextItalic)}, dropped);
  EXPECT_EQ(dropped.lines, 2);
  EXPECT_EQ(setting_.FacesSet(), set);
  RunMeasures again;
  setting_.MeasureRun(block_, RunStyle{}, again);
  EXPECT_EQ(again.style, run.style);
}

// ---- A picture that is dropped ----

// A picture of a book whose size the chapter records.
SegmentPicture PictureOf(std::uint16_t width, std::uint16_t height) {
  return {.number = 0, .width = width, .height = height, .sized = true};
}

TEST_F(DroppedCapitalTest, SizesAPictureAsALetterBesideTheLinesThatItsSizeInTheBookCallsFor) {
  // The lines are 30 apart, the text's capitals are 14 pixels high, and a
  // third of the step of 20 is 7. A picture of 71 by 75 is more than four
  // times a book's 16 pixels high: three lines, so 74 high and 70 wide.
  const SegmentPicture large = PictureOf(71, 75);
  DroppedCapital dropped;
  ASSERT_TRUE(setting_.Dropped(block_, {.picture = DeclaredPicture{.file = &large}}, dropped));
  EXPECT_EQ(dropped.lines, 3);
  EXPECT_EQ(dropped.down, 74);
  EXPECT_EQ(dropped.across, 70);
  EXPECT_EQ(dropped.width, 77);
  EXPECT_EQ(dropped.below, 60);
  EXPECT_EQ(dropped.glyphs, 0);
  // One of 40 by 40 is two and a half times: two lines, so 44 each way.
  const SegmentPicture small = PictureOf(40, 40);
  ASSERT_TRUE(setting_.Dropped(block_, {.picture = DeclaredPicture{.file = &small}}, dropped));
  EXPECT_EQ(dropped.lines, 2);
  EXPECT_EQ(dropped.down, 44);
  EXPECT_EQ(dropped.across, 44);
  EXPECT_EQ(dropped.width, 51);
  EXPECT_EQ(dropped.below, 30);
  // The size that the document declares decides the lines, and the picture's
  // own shape decides its width: 2 em high is two lines.
  ASSERT_TRUE(setting_.Dropped(
      block_, {.picture = DeclaredPicture{.height = {.em = 128, .px = 0, .percent = 0}, .file = &large}}, dropped));
  EXPECT_EQ(dropped.lines, 2);
  EXPECT_EQ(dropped.down, 44);
  EXPECT_EQ(dropped.across, 42);
  // The pager's measures are the same, in the measure's units.
  bn::layout::DroppedMeasures measures;
  setting_.MeasureDropped(block_, {.picture = DeclaredPicture{.file = &large}}, measures);
  EXPECT_EQ(measures.lines, 3);
  EXPECT_EQ(measures.width, 77 * FaceMeasure::kUnitsToAPixel);
}

TEST_F(DroppedCapitalTest, SizesAPictureByItsBlocksTextAndLineHeight) {
  // A block of larger text has lines further apart and higher capitals. The
  // picture is as high as one of those lines and those capitals, whatever the
  // size of the block of 20 before it.
  const SegmentBlock larger = BlockOfSize(1500);
  BlockMeasures of;
  setting_.MeasureBlock(larger, of);
  ASSERT_GT(of.lineHeight, 30);
  const SegmentPicture picture = PictureOf(40, 40);
  DroppedCapital dropped;
  ASSERT_TRUE(setting_.Dropped(larger, {.picture = DeclaredPicture{.file = &picture}}, dropped));
  EXPECT_EQ(dropped.lines, 2);
  // It stands on the second line's baseline, and its top is above the first
  // line's by the height of the capitals.
  EXPECT_EQ(dropped.below, of.lineHeight);
  EXPECT_GT(dropped.down - dropped.below, 14);
  EXPECT_LT(dropped.down - dropped.below, of.lineHeight);
  EXPECT_EQ(dropped.across, dropped.down);
  EXPECT_GT(dropped.width, dropped.across + 7);
}

TEST_F(DroppedCapitalTest, DropsNoPictureThatIsTooSmallOrTooWideOrOfNoSizeOrHasNoRoomBesideIt) {
  DroppedCapital dropped;
  const SegmentPicture small = PictureOf(20, 28);
  const SegmentPicture wide = PictureOf(161, 75);
  SegmentPicture unread = PictureOf(71, 75);
  unread.sized = false;
  EXPECT_FALSE(setting_.Dropped(block_, {.picture = DeclaredPicture{.file = &small}}, dropped));
  EXPECT_FALSE(setting_.Dropped(block_, {.picture = DeclaredPicture{.file = &wide}}, dropped));
  EXPECT_FALSE(setting_.Dropped(block_, {.picture = DeclaredPicture{.file = &unread}}, dropped));
  EXPECT_FALSE(setting_.Dropped(block_, {.picture = DeclaredPicture{}}, dropped));
  EXPECT_EQ(dropped.lines, 0);
  bn::layout::DroppedMeasures measures{.lines = 3, .width = 77};
  setting_.MeasureDropped(block_, {.picture = DeclaredPicture{.file = &wide}}, measures);
  EXPECT_EQ(measures.lines, 0);
  EXPECT_EQ(measures.width, 0);
  // The lines beside it must not be narrower than a tenth of the page's text,
  // 40 pixels. The picture is 70 wide, and 77 with its gap.
  const SegmentPicture picture = PictureOf(71, 75);
  const std::int32_t room = 400 - 40 - 77;
  SegmentBlock narrow = block_;
  narrow.style.has = static_cast<std::uint16_t>(narrow.style.has | bn::epub::kBlockMarginLeft);
  narrow.style.marginLeft = MarginOf(room - 2);
  EXPECT_TRUE(setting_.Dropped(narrow, {.picture = DeclaredPicture{.file = &picture}}, dropped));
  narrow.style.marginLeft = MarginOf(room + 2);
  EXPECT_FALSE(setting_.Dropped(narrow, {.picture = DeclaredPicture{.file = &picture}}, dropped));
}

TEST_F(FaceSettingTest, DropsAPictureInAnImageWithNoOutlinesByTheAscentOfTheTextsFace) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockMeasures of;
  setting_.MeasureBlock(block, of);
  const bn::draw::Face face = fonts_.Nearest(FaceRole::kSerif, 0, 20);
  ASSERT_TRUE(face.Valid());
  const SegmentPicture picture = PictureOf(40, 40);
  DroppedCapital dropped;
  ASSERT_TRUE(setting_.Dropped(block, {.picture = DeclaredPicture{.file = &picture}}, dropped));
  EXPECT_EQ(dropped.lines, 2);
  EXPECT_EQ(dropped.below, of.lineHeight);
  EXPECT_EQ(dropped.down, of.lineHeight + face.Ascent());
  EXPECT_EQ(dropped.across, dropped.down);
}

// Hyphenators for two languages, each with a table that names its language.
struct TwoLanguages {
  TwoLanguages() {
    EXPECT_EQ(hyphenators[0].Open(english), bn::layout::HyphenStatus::kOk);
    EXPECT_EQ(hyphenators[1].Open(german), bn::layout::HyphenStatus::kOk);
  }
  std::vector<std::uint8_t> english = bn::test::PlainHyphenTable({"1a"}, 1, 1, {}, "en-US");
  std::vector<std::uint8_t> german = bn::test::PlainHyphenTable({"1b"}, 1, 1, {}, "de");
  std::array<Hyphenator, 2> hyphenators;
};

TEST_F(FaceSettingTest, AssignsARunNoHyphenatorUntilPassedAChaptersHyphenators) {
  TwoLanguages two;
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  RunMeasures run;
  run.hyphenator = &two.hyphenators[0];
  setting_.MeasureRun(block, RunOf(CssFamilyClass::kMono), run);
  EXPECT_EQ(run.hyphenator, nullptr);
  setting_.HyphenateIn(ChapterHyphenators(two.hyphenators, "en", "en", {}));
  setting_.MeasureRun(block, RunOf(CssFamilyClass::kMono), run);
  EXPECT_EQ(run.hyphenator, &two.hyphenators[0]);
  setting_.HyphenateIn(ChapterHyphenators());
  setting_.MeasureRun(block, RunOf(CssFamilyClass::kMono), run);
  EXPECT_EQ(run.hyphenator, nullptr);
}

TEST_F(FaceSettingTest, AssignsTheRunsOfAHeadingNoHyphenator) {
  TwoLanguages two;
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  setting_.HyphenateIn(ChapterHyphenators(two.hyphenators, "en", "en", {}));
  for (std::uint8_t level = 1; level <= 6; ++level) {
    SegmentBlock heading = BlockOfSize(1000);
    heading.kind = std::to_underlying(bn::epub::SegmentBlockKind::kHeading);
    heading.level = level;
    BlockOf(heading);
    RunMeasures run;
    run.hyphenator = &two.hyphenators[0];
    setting_.MeasureRun(heading, RunStyle{}, run);
    EXPECT_EQ(run.hyphenator, nullptr) << int{level};
    setting_.MeasureRun(heading, RunOf(CssFamilyClass::kSerif, bn::epub::kTextItalic), run);
    EXPECT_EQ(run.hyphenator, nullptr) << int{level};
  }
  // Every other kind of block receives the hyphenator.
  for (const auto kind : {bn::epub::SegmentBlockKind::kParagraph, bn::epub::SegmentBlockKind::kListItem,
                          bn::epub::SegmentBlockKind::kTableCell}) {
    SegmentBlock block = BlockOfSize(1000);
    block.kind = std::to_underlying(kind);
    BlockOf(block);
    RunMeasures run;
    setting_.MeasureRun(block, RunStyle{}, run);
    EXPECT_EQ(run.hyphenator, &two.hyphenators[0]) << int{std::to_underlying(kind)};
  }
}

TEST_F(FaceSettingTest, AssignsEachRunTheHyphenatorOfItsLanguage) {
  TwoLanguages two;
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block = BlockOfSize(1000);
  SegmentBlock heading = BlockOfSize(1000);
  heading.kind = std::to_underlying(bn::epub::SegmentBlockKind::kHeading);
  heading.level = 1;
  RunStyle own = RunOf(CssFamilyClass::kSerif);
  RunStyle german = own;
  german.language = 1;
  RunStyle english = own;
  english.language = 2;
  RunStyle french = own;
  french.language = 3;
  const auto given = [this](const SegmentBlock& in, const RunStyle& run) {
    BlockOf(in);
    RunMeasures measures;
    setting_.MeasureRun(in, run, measures);
    return measures.hyphenator;
  };

  // An English book with a passage in German, one in British English, and one
  // in French, for which there is no table.
  const std::array<std::string_view, 3> tags = {"de", "en-GB", "fr"};
  setting_.HyphenateIn(ChapterHyphenators(two.hyphenators, "en", "en", tags));
  EXPECT_EQ(given(block, own), &two.hyphenators[0]);
  EXPECT_EQ(given(block, german), &two.hyphenators[1]);
  EXPECT_EQ(given(block, english), &two.hyphenators[0]);
  EXPECT_EQ(given(block, french), nullptr);
  EXPECT_EQ(given(heading, german), nullptr);
  // Choosing again leaves the hyphenators as they were.
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSans, 20)));
  EXPECT_EQ(given(block, german), &two.hyphenators[1]);
  EXPECT_EQ(given(block, english), &two.hyphenators[0]);

  // A German book, whose language is given by its three-letter code, with the
  // same passages in it.
  setting_.HyphenateIn(ChapterHyphenators(two.hyphenators, "en", "ger", tags));
  EXPECT_EQ(given(block, own), &two.hyphenators[1]);
  EXPECT_EQ(given(block, english), &two.hyphenators[0]);
}

// ---- A rule's line ----

// A rule that the book shows as a line, with a left margin of 20 pixels at 20
// and a first-line indent of 30, which a rule does not use.
SegmentBlock RuleShownAsALine() {
  SegmentBlock block;
  block.kind = std::to_underlying(bn::epub::SegmentBlockKind::kRule);
  block.style.has = static_cast<std::uint16_t>(std::uint32_t{bn::epub::kBlockBreaking} | bn::epub::kBlockMarginLeft |
                                               bn::epub::kBlockIndent);
  block.style.breaking = bn::epub::kBreakRuleLine;
  block.style.marginLeft = Em(64);
  block.style.indent = Em(96);
  return block;
}

TEST_F(FaceSettingTest, MakesARulesLineAQuarterOfTheBlocksWidthAcrossTheMiddleOfItsLine) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  bn::layout::RuleLine rule;
  ASSERT_TRUE(setting_.Rule(RuleShownAsALine(), 30, 0, 0, rule));
  // The block's lines are 380 pixels wide, with no indent. The rule is a
  // quarter of that width, centered in it. It is a CSS pixel thick, which at 20
  // is a pixel and a quarter, so one pixel. It stands in the middle of the
  // line, with the odd pixel below.
  EXPECT_EQ(rule.width, 95);
  EXPECT_EQ(rule.left, 20 + 142);
  EXPECT_EQ(rule.thickness, 1);
  EXPECT_EQ(rule.top, 14);
}

TEST_F(FaceSettingTest, MakesARulesLineACssPixelThickAtTheReadersSize) {
  // A sixteenth of 20, 24 and 30, rounded to the nearest pixel, with a half
  // rounded up.
  for (const auto& [size, thick] : {std::pair{20, 1}, std::pair{24, 2}, std::pair{30, 2}}) {
    ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, static_cast<std::uint16_t>(size))));
    ASSERT_EQ(setting_.Size(), size);
    bn::layout::RuleLine rule;
    ASSERT_TRUE(setting_.Rule(RuleShownAsALine(), 30, 0, 0, rule));
    EXPECT_EQ(rule.thickness, thick) << size;
    EXPECT_EQ(rule.top, (30 - thick) / 2) << size;
  }
}

TEST_F(FaceSettingTest, MakesARulesLineAsWideAsTheBookCentersIt) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  SegmentBlock block = RuleShownAsALine();
  block.style.has = static_cast<std::uint16_t>(block.style.has | bn::epub::kBlockWidth);
  block.style.breaking = static_cast<std::uint16_t>(std::uint32_t{bn::epub::kBreakRuleLine} | bn::epub::kBreakCentred);
  block.style.width = Percent(25);
  bn::layout::RuleLine rule;
  // A quarter of the page's 400, in the middle of the 380 to the right of
  // the margin.
  ASSERT_TRUE(setting_.Rule(block, 30, 0, 0, rule));
  EXPECT_EQ(rule.width, 100);
  EXPECT_EQ(rule.left, 20 + 140);
  // No wider than the block's lines.
  block.style.width = Percent(150);
  ASSERT_TRUE(setting_.Rule(block, 30, 0, 0, rule));
  EXPECT_EQ(rule.width, 380);
  EXPECT_EQ(rule.left, 20);
  // A width that the book does not center the block by does not apply to the
  // rule.
  block.style.breaking = bn::epub::kBreakRuleLine;
  ASSERT_TRUE(setting_.Rule(block, 30, 0, 0, rule));
  EXPECT_EQ(rule.width, 95);
  // A width of zero produces no line.
  block.style.breaking = static_cast<std::uint16_t>(std::uint32_t{bn::epub::kBreakRuleLine} | bn::epub::kBreakCentred);
  block.style.width = Percent(0);
  EXPECT_FALSE(setting_.Rule(block, 30, 0, 0, rule));
}

TEST_F(FaceSettingTest, PlacesARulesLineInARowOfATableInItsCellsColumns) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  constexpr std::uint16_t kUnit = bn::layout::FaceMeasure::kUnitsToAPixel;
  bn::layout::RuleLine rule;
  // Columns 200 wide, 150 from the left of the page's text: the rule is a
  // quarter of their width, centered in them, and the block's margins and
  // indent are ignored.
  ASSERT_TRUE(setting_.Rule(RuleShownAsALine(), 30, 150 * kUnit, 200 * kUnit, rule));
  EXPECT_EQ(rule.width, 50);
  EXPECT_EQ(rule.left, 150 + 75);
  EXPECT_EQ(rule.top, 14);
  // As wide as the book centers it, as a fraction of the page's text, centered
  // in the columns, and no wider than they are.
  SegmentBlock block = RuleShownAsALine();
  block.style.has = static_cast<std::uint16_t>(block.style.has | bn::epub::kBlockWidth);
  block.style.breaking = static_cast<std::uint16_t>(std::uint32_t{bn::epub::kBreakRuleLine} | bn::epub::kBreakCentred);
  block.style.width = Percent(25);
  ASSERT_TRUE(setting_.Rule(block, 30, 150 * kUnit, 200 * kUnit, rule));
  EXPECT_EQ(rule.width, 100);
  EXPECT_EQ(rule.left, 150 + 50);
  block.style.width = Percent(75);
  ASSERT_TRUE(setting_.Rule(block, 30, 150 * kUnit, 200 * kUnit, rule));
  EXPECT_EQ(rule.width, 200);
  EXPECT_EQ(rule.left, 150);
  // Columns of less than a pixel have no room for a line.
  EXPECT_FALSE(setting_.Rule(RuleShownAsALine(), 30, 150 * kUnit, kUnit - 1, rule));
}

TEST_F(FaceSettingTest, ReturnsNoLineForARuleShownAsSpaceOrABlockThatIsNoRule) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  SegmentBlock space = RuleShownAsALine();
  space.style.breaking = 0;
  bn::layout::RuleLine rule;
  EXPECT_FALSE(setting_.Rule(space, 30, 0, 0, rule));
  SegmentBlock paragraph = RuleShownAsALine();
  paragraph.kind = std::to_underlying(bn::epub::SegmentBlockKind::kParagraph);
  EXPECT_FALSE(setting_.Rule(paragraph, 30, 0, 0, rule));
}

// ---- Lines under and through text ----

// The test image with lines for its 20 faces. The serif at 30 has lines of its
// own in its regular and its bold, the serif's regular at 20 has an underline
// and no line through, and the rest have the same lines.
std::vector<std::uint8_t> ImageWithLines() {
  std::vector<bn::test::ImageLines> lines(
      20, {.underline = -2, .underlineThickness = 1, .strikeout = 5, .strikeoutThickness = 1});
  lines[0] = {.underline = -3, .underlineThickness = 2, .strikeout = 10, .strikeoutThickness = 2};
  lines[2] = {.underline = -4, .underlineThickness = 3, .strikeout = 11, .strikeoutThickness = 2};
  lines[4] = {.underline = -1, .underlineThickness = 1, .strikeout = 0, .strikeoutThickness = 0};
  return bn::test::WithLines(TestImage(), lines);
}

TEST_F(FaceSettingTest, PlacesUnderlinesAndStrikeoutsWhereTheFacesFontDoes) {
  image_ = ImageWithLines();
  ASSERT_EQ(fonts_.Open(image_), FontStatus::kOk);
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 30)));
  const SegmentBlock block = BlockOfSize(1000);
  static_cast<void>(BlockOf(block));
  const bn::draw::FaceLines regular = setting_.Lines(NumberFor(block, RunOf(CssFamilyClass::kUnset)));
  EXPECT_EQ(regular.underline, -3);
  EXPECT_EQ(regular.underlineThickness, 2);
  EXPECT_EQ(regular.strikeout, 10);
  EXPECT_EQ(regular.strikeoutThickness, 2);
  const bn::draw::FaceLines bold = setting_.Lines(NumberFor(block, RunOf(CssFamilyClass::kUnset, kBold)));
  EXPECT_EQ(bold.underline, -4);
  EXPECT_EQ(bold.underlineThickness, 3);
  EXPECT_EQ(bold.strikeout, 11);

  // At 20 the font specifies no line through, so the line is three fifths of
  // the x-height of 10 up, and a CSS pixel thick, which at 20 is a pixel.
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  static_cast<void>(BlockOf(block));
  const bn::draw::FaceLines small = setting_.Lines(NumberFor(block, RunOf(CssFamilyClass::kUnset)));
  EXPECT_EQ(small.underline, -1);
  EXPECT_EQ(small.underlineThickness, 1);
  EXPECT_EQ(small.strikeout, 6);
  EXPECT_EQ(small.strikeoutThickness, 1);
}

TEST_F(FaceSettingTest, WorksOutUnderlinesAndStrikeoutsFromTheFaceWhereTheImageRecordsNone) {
  // A tenth of the size below the baseline, three fifths of the x-height of
  // 10 up, and a sixteenth of the size thick, to the nearest pixel.
  const SegmentBlock block = BlockOfSize(1000);
  for (const auto& [size, under, thick] : {std::tuple{30, -3, 2}, std::tuple{24, -2, 2}, std::tuple{20, -2, 1}}) {
    ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, static_cast<std::uint16_t>(size))));
    static_cast<void>(BlockOf(block));
    const bn::draw::FaceLines lines = setting_.Lines(NumberFor(block, RunOf(CssFamilyClass::kUnset)));
    EXPECT_EQ(lines.underline, under) << size;
    EXPECT_EQ(lines.underlineThickness, thick) << size;
    EXPECT_EQ(lines.strikeout, 6) << size;
    EXPECT_EQ(lines.strikeoutThickness, thick) << size;
  }
  // A style with no face has no lines.
  FaceMeasure measure;
  const FaceSetting unchosen(fonts_, measure);
  EXPECT_EQ(unchosen.Lines(0).underlineThickness, 0);
  EXPECT_EQ(unchosen.Lines(0).strikeoutThickness, 0);
}

TEST_F(FaceSettingTest, LimitsUnderlinesAndStrikeoutsToTheirFacesSize) {
  const std::vector<bn::test::ImageLines> lines(
      20, {.underline = -500, .underlineThickness = 40, .strikeout = 300, .strikeoutThickness = 9});
  image_ = bn::test::WithLines(TestImage(), lines);
  ASSERT_EQ(fonts_.Open(image_), FontStatus::kOk);
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 30)));
  const SegmentBlock block = BlockOfSize(1000);
  static_cast<void>(BlockOf(block));
  // No further from the baseline than the size, and a quarter of it thick
  // at the most.
  const bn::draw::FaceLines held = setting_.Lines(NumberFor(block, RunOf(CssFamilyClass::kUnset)));
  EXPECT_EQ(held.underline, -30);
  EXPECT_EQ(held.underlineThickness, 7);
  EXPECT_EQ(held.strikeout, 30);
  EXPECT_EQ(held.strikeoutThickness, 7);
}

// ---- Where a block's lines stand ----

TEST_F(FaceSettingTest, PlacesABlocksLinesAtItsLeftMarginAndItsFirstLineAtItsIndentFromThere) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  SegmentBlock block;
  bn::layout::BlockPlace place = setting_.PlaceOf(block);
  EXPECT_EQ(place.restLeft, 0);
  EXPECT_EQ(place.firstLeft, 0);
  EXPECT_EQ(place.restWidth, 400);
  EXPECT_EQ(place.firstWidth, 400);

  block.style.marginLeft = Em(64);        // 20 pixels.
  block.style.marginRight = Percent(10);  // 40.
  block.style.indent = Em(96);            // 30.
  place = setting_.PlaceOf(block);
  EXPECT_EQ(place.restLeft, 20);
  EXPECT_EQ(place.firstLeft, 50);
  EXPECT_EQ(place.restWidth, 340);
  EXPECT_EQ(place.firstWidth, 310);
  // The pager receives these widths, and where the lines begin.
  const BlockMeasures measures = BlockOf(block);
  EXPECT_EQ(measures.restWidth, place.restWidth * 4);
  EXPECT_EQ(measures.firstWidth, place.firstWidth * 4);
  EXPECT_EQ(measures.left, place.restLeft * 4);
  // In a row of a table, columns are half the reader's 20 apart, and none is
  // narrower than twice 20.
  EXPECT_EQ(measures.columnGap, 10 * 4);
  EXPECT_EQ(measures.narrowestColumn, 40 * 4);

  // A first line with a hanging indent begins to the left of the rest, and no
  // further left than the page's edge.
  block.style.indent = Em(-32);
  place = setting_.PlaceOf(block);
  EXPECT_EQ(place.restLeft, 20);
  EXPECT_EQ(place.firstLeft, 10);
  EXPECT_EQ(place.firstWidth, 350);
  block.style.indent = Em(-640);
  place = setting_.PlaceOf(block);
  EXPECT_EQ(place.firstLeft, 0);
  EXPECT_EQ(place.firstWidth, 360);

  // A negative margin begins the lines at the edge. Lines kept a tenth of the
  // page wide begin no further right than leaves room for them.
  block.style.marginLeft = Em(-640);
  block.style.indent = {};
  EXPECT_EQ(setting_.PlaceOf(block).restLeft, 0);
  block.style.marginLeft = Percent(95);
  block.style.marginRight = Percent(60);
  block.style.indent = Percent(50);
  place = setting_.PlaceOf(block);
  EXPECT_EQ(place.restWidth, 40);
  EXPECT_EQ(place.restLeft, 360);
  EXPECT_EQ(place.firstWidth, 40);
  EXPECT_EQ(place.firstLeft, 360);
}

TEST_F(FaceSettingTest, JustifiesLinesAsTheReaderChooses) {
  using bn::epub::AlignNumber;
  using bn::epub::StyleAlign;
  using bn::layout::Justification;
  using bn::layout::LineAlign;
  const auto alignOf = [this](Justification justification, StyleAlign align, std::uint8_t direction, bool said = true,
                              bool heading = false) {
    ReadingChoices choices = Choices(FaceRole::kSerif, 20);
    choices.justification = justification;
    EXPECT_TRUE(setting_.Choose(choices));
    SegmentBlock block;
    block.kind =
        std::to_underlying(heading ? bn::epub::SegmentBlockKind::kHeading : bn::epub::SegmentBlockKind::kParagraph);
    block.level = heading ? 2 : 0;
    block.style.has = said ? bn::epub::kBlockAlign : std::uint16_t{0};
    block.style.align = AlignNumber(align);
    block.style.direction = direction;
    return setting_.PlaceOf(block).align;
  };
  // Ragged: a block that the book justifies is aligned to the start side.
  EXPECT_EQ(alignOf(Justification::kRagged, StyleAlign::kJustify, 0), LineAlign::kLeft);
  EXPECT_EQ(alignOf(Justification::kRagged, StyleAlign::kJustify, 1), LineAlign::kRight);
  EXPECT_EQ(alignOf(Justification::kRagged, StyleAlign::kStart, 0), LineAlign::kLeft);
  // As in the book.
  EXPECT_EQ(alignOf(Justification::kAsTheBook, StyleAlign::kJustify, 0), LineAlign::kJustified);
  EXPECT_EQ(alignOf(Justification::kAsTheBook, StyleAlign::kStart, 0, false), LineAlign::kLeft);
  // Justified: a block aligned to the start side, whether the book specifies
  // that side or specifies nothing, is justified.
  EXPECT_EQ(alignOf(Justification::kJustified, StyleAlign::kStart, 0, false), LineAlign::kJustified);
  EXPECT_EQ(alignOf(Justification::kJustified, StyleAlign::kStart, 0), LineAlign::kJustified);
  EXPECT_EQ(alignOf(Justification::kJustified, StyleAlign::kLeft, 0), LineAlign::kJustified);
  EXPECT_EQ(alignOf(Justification::kJustified, StyleAlign::kStart, 1), LineAlign::kJustified);
  EXPECT_EQ(alignOf(Justification::kJustified, StyleAlign::kJustify, 0), LineAlign::kJustified);
  // Under all three options, centered, right and end alignment stay. The
  // reader's choice never justifies a heading, though the book may justify one.
  for (const Justification justification :
       {Justification::kRagged, Justification::kAsTheBook, Justification::kJustified}) {
    EXPECT_EQ(alignOf(justification, StyleAlign::kCenter, 0), LineAlign::kCentre);
    EXPECT_EQ(alignOf(justification, StyleAlign::kRight, 0), LineAlign::kRight);
    EXPECT_EQ(alignOf(justification, StyleAlign::kEnd, 0), LineAlign::kRight);
    EXPECT_EQ(alignOf(justification, StyleAlign::kLeft, 1), LineAlign::kLeft);
    EXPECT_EQ(alignOf(justification, StyleAlign::kStart, 0, false, true), LineAlign::kLeft);
  }
  EXPECT_EQ(alignOf(Justification::kAsTheBook, StyleAlign::kJustify, 0, true, true), LineAlign::kJustified);
}

TEST_F(FaceSettingTest, PlacesTheFirstLinesIndentAtItsRightInABlockReadFromRightToLeft) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  SegmentBlock block;
  block.style.direction = 1;
  block.style.marginLeft = Em(64);
  block.style.indent = Em(96);
  bn::layout::BlockPlace place = setting_.PlaceOf(block);
  EXPECT_EQ(place.restLeft, 20);
  EXPECT_EQ(place.firstLeft, 20);
  EXPECT_EQ(place.firstWidth, 350);
  // A hanging indent reaches no further than the page's right edge.
  block.style.indent = Em(-640);
  place = setting_.PlaceOf(block);
  EXPECT_EQ(place.firstWidth, 380);
  EXPECT_EQ(place.firstLeft, 20);
  // The indent is limited by itself, and added to the right margin as limited.
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSerif, 20)));
  block.style.marginRight = Percent(30);
  block.style.indent = Em(96);
  place = setting_.PlaceOf(block);
  EXPECT_EQ(place.restWidth, 400 - 20 - 80);
  EXPECT_EQ(place.firstWidth, 400 - 20 - 80 - 20);
  EXPECT_EQ(place.firstLeft, 20);
}

TEST_F(FaceSettingTest, AlignsABlocksLinesAsItsRecordSpecifiesAndToTheStartSideWhereItSpecifiesNothing) {
  using bn::epub::AlignNumber;
  using bn::epub::StyleAlign;
  using bn::layout::LineAlign;
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const auto alignOf = [this](StyleAlign align, std::uint8_t direction, bool said = true) {
    SegmentBlock block;
    block.style.has = said ? bn::epub::kBlockAlign : std::uint16_t{0};
    block.style.align = AlignNumber(align);
    block.style.direction = direction;
    return setting_.PlaceOf(block).align;
  };
  EXPECT_EQ(alignOf(StyleAlign::kLeft, 0), LineAlign::kLeft);
  EXPECT_EQ(alignOf(StyleAlign::kRight, 0), LineAlign::kRight);
  EXPECT_EQ(alignOf(StyleAlign::kCenter, 0), LineAlign::kCentre);
  EXPECT_EQ(alignOf(StyleAlign::kJustify, 0), LineAlign::kJustified);
  EXPECT_EQ(alignOf(StyleAlign::kStart, 0), LineAlign::kLeft);
  EXPECT_EQ(alignOf(StyleAlign::kEnd, 0), LineAlign::kRight);
  EXPECT_EQ(alignOf(StyleAlign::kStart, 1), LineAlign::kRight);
  EXPECT_EQ(alignOf(StyleAlign::kEnd, 1), LineAlign::kLeft);
  EXPECT_EQ(alignOf(StyleAlign::kLeft, 1), LineAlign::kLeft);
  EXPECT_EQ(alignOf(StyleAlign::kJustify, 1), LineAlign::kJustified);
  // A record that does not specify an alignment holds nothing in its place for
  // it: the setting ignores whatever is there.
  EXPECT_EQ(alignOf(StyleAlign::kCenter, 0, false), LineAlign::kLeft);
  EXPECT_EQ(alignOf(StyleAlign::kCenter, 1, false), LineAlign::kRight);
  // A number that is no alignment counts as specifying nothing.
  SegmentBlock block;
  block.style.has = bn::epub::kBlockAlign;
  block.style.align = 200;
  EXPECT_EQ(setting_.PlaceOf(block).align, LineAlign::kLeft);
}

TEST_F(FaceSettingTest, PlacesALinesBaselineWhereTheReadersFaceAtTheBlocksStepWouldInALineThatHigh) {
  // Every face of the image has an ascent of 16 and a descent of 5.
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block;
  // A line of 30: half of the 9 extra pixels is above the ascent, with the odd
  // pixel below.
  EXPECT_EQ(setting_.Baseline(block, 30), 20);
  EXPECT_EQ(setting_.Baseline(block, 21), 16);
  EXPECT_EQ(setting_.Baseline(block, 22), 16);
  EXPECT_EQ(setting_.Baseline(block, 23), 17);
  // A line shorter than the face is high: the letters reach above its top by
  // half of the shortfall, with the odd pixel above.
  EXPECT_EQ(setting_.Baseline(block, 18), 14);
  EXPECT_EQ(setting_.Baseline(block, 17), 14);
  EXPECT_EQ(setting_.Baseline(block, 1), 6);
  // As far down as the result can hold.
  EXPECT_EQ(setting_.Baseline(block, 65535), 32767);
  // With no face to lay out text in, there is no baseline.
  FontImage none;
  FaceMeasure measure;
  FaceSetting empty(none, measure);
  EXPECT_FALSE(empty.Choose(Choices(FaceRole::kSerif, 20)));
  EXPECT_EQ(empty.Baseline(block, 30), 0);
}

// ---- A list's marker ----

// An image with one face, a serif at 20 pixels: a space of 5 pixels, a period
// of 3, figures of 10, and the letters of roman numerals of 7. If `bullet`, the
// face has a bullet whose ink is `across` pixels square, a pixel right of its
// pen and 3 more than `across` up from the baseline, with an advance 2 more
// than `across`. If `circle`, it has a white bullet with an advance of 9. If
// `lent`, the image also has a fallback face at 20, with a bullet, a white
// bullet and a small black square, each 12 pixels square with an advance of 14.
std::vector<std::uint8_t> MarkerImage(bool bullet, bool circle = false, std::uint8_t across = 6, bool lent = false) {
  ImageFace face = bn::test::EmptyFace(kSerif, kRegular, 20);
  face.lineHeight = LineOf(kSerif, 20);
  face.glyphs[' '] = bn::test::Blank(4 * 5);
  face.glyphs['.'] = bn::test::Block(4 * 3, 2, 2);
  for (char figure = '0'; figure <= '9'; ++figure) {
    face.glyphs[static_cast<std::uint32_t>(figure)] = bn::test::Block(4 * 10, 8, 12);
  }
  for (const char letter : std::string_view("ivxlcdm")) {
    face.glyphs[static_cast<std::uint32_t>(letter)] = bn::test::Block(4 * 7, 5, 10);
  }
  if (bullet) {
    bn::test::ImageGlyph glyph = bn::test::Block(static_cast<std::uint16_t>(4 * (across + 2)), across, across);
    glyph.left = 1;
    glyph.top = static_cast<std::int8_t>(across + 3);
    face.glyphs[0x2022] = glyph;
  }
  if (circle) {
    face.glyphs[0x25E6] = bn::test::Block(4 * 9, 6, 6, 2);
  }
  if (!lent) {
    return bn::test::FontImageBytes({face});
  }
  ImageFace fallback = bn::test::EmptyFace(kFallback, kRegular, 20);
  fallback.lineHeight = LineOf(kSerif, 20);
  for (const std::uint32_t shape : {0x2022U, 0x25E6U, 0x25AAU}) {
    fallback.glyphs[shape] = bn::test::Block(4 * 14, 12, 12);
  }
  return bn::test::FontImageBytes({face, fallback});
}

class MarkerTest : public testing::Test {
 protected:
  void Open(bool bullet, bool circle = false, std::uint8_t across = 6, bool lent = false) {
    image_ = MarkerImage(bullet, circle, across, lent);
    ASSERT_EQ(fonts_.Open(image_), FontStatus::kOk);
    ASSERT_TRUE(setting_.Choose({.kind = FaceRole::kSerif,
                                 .size = 20,
                                 .body = BodyClass::kSerif,
                                 .pageWidth = 400,
                                 .pageHeight = 600,
                                 .spacing = bn::layout::kNoSpacingLimits,
                                 .raggedHyphens = bn::layout::kRaggedHyphens,
                                 .justifiedHyphens = bn::layout::kJustifiedHyphens}));
  }

  // The first block of a list item, with `marker` and the item's number, and a
  // left margin of 40 of a book's pixels: 50 here.
  static SegmentBlock Item(StyleMarker marker, std::uint32_t number, bool rightToLeft = false) {
    SegmentBlock block;
    block.style.has = static_cast<std::uint16_t>(std::uint32_t{bn::epub::kBlockSize} | bn::epub::kBlockMarginLeft |
                                                 bn::epub::kBlockMarker);
    block.style.size = 1000;
    block.style.marginLeft = {.em = 0, .px = 320, .percent = 0};
    block.style.direction = rightToLeft ? 1 : 0;
    block.style.marker = std::to_underlying(marker);
    block.style.markerNumber = number;
    return block;
  }

  // The markers of a block, as the viewer requests them: in the number of the
  // block's own face, which the setting assigns a run that specifies nothing,
  // and beside the block's drop cap or not.
  std::vector<ListMarker> MarkersOf(const SegmentBlock& block, bool besideCapital = false) {
    BlockMeasures measures;
    setting_.MeasureBlock(block, measures);
    RunMeasures run;
    setting_.MeasureRun(block, RunStyle{}, run);
    own_ = run.style;
    std::array<ListMarker, bn::layout::kMostMarkers> markers;
    const std::size_t count = setting_.Markers(block, own_, besideCapital, markers);
    return {markers.begin(), markers.begin() + static_cast<std::ptrdiff_t>(count)};
  }

  // The marker of a block with one marker at most.
  ListMarker MarkerOf(const SegmentBlock& block, bool expected = true) {
    const std::vector<ListMarker> markers = MarkersOf(block);
    EXPECT_EQ(markers.size(), expected ? 1U : 0U);
    return markers.empty() ? ListMarker{} : markers.front();
  }

  // Gives a block the marker of an item around its own: `marker`, numbered
  // `number`, whose start side is `out` of a book's pixels out from the
  // block's.
  static void AddOuter(SegmentBlock& block, StyleMarker marker, std::uint32_t number, std::int16_t out) {
    block.style.outer.at(block.style.outerMarkers) = {
        .marker = std::to_underlying(marker), .number = number, .offset = {.em = 0, .px = out, .percent = 0}};
    ++block.style.outerMarkers;
  }

  std::vector<std::uint8_t> image_;
  FontImage fonts_;
  FaceMeasure measure_;
  FaceSetting setting_{fonts_, measure_};
  std::uint16_t own_ = 0;
};

TEST_F(MarkerTest, ShowsANumberAsTextInTheBlocksOwnFaceEndingASpaceBeforeTheFirstLine) {
  Open(true);
  const SegmentBlock block = Item(StyleMarker::kDecimal, 12);
  const ListMarker marker = MarkerOf(block);
  EXPECT_FALSE(marker.picture);
  EXPECT_EQ(marker.Text(), "12.");
  EXPECT_EQ(marker.style, own_);
  EXPECT_EQ(marker.advance, 10 + 10 + 3);
  EXPECT_EQ(setting_.PlaceOf(block).firstLeft, 50);
  EXPECT_EQ(marker.pen, 50 - 5 - 23);
  // Roman numerals the same way.
  const ListMarker roman = MarkerOf(Item(StyleMarker::kLowerRoman, 14));
  EXPECT_EQ(roman.Text(), "xiv.");
  EXPECT_EQ(roman.advance, 7 + 7 + 7 + 3);
  EXPECT_EQ(roman.pen, 50 - 5 - 24);
}

TEST_F(MarkerTest, ShowsADiscAsTextWithTheFacesOwnBullet) {
  Open(true);
  const ListMarker marker = MarkerOf(Item(StyleMarker::kDisc, 1));
  EXPECT_FALSE(marker.picture);
  EXPECT_EQ(marker.Text(), "\xE2\x80\xA2");
  EXPECT_EQ(marker.advance, 8);
  EXPECT_EQ(marker.pen, 50 - 5 - 8);
}

TEST_F(MarkerTest, DrawsACircleInTheBoxOfTheFacesBullet) {
  Open(true);
  const ListMarker marker = MarkerOf(Item(StyleMarker::kCircle, 1));
  EXPECT_TRUE(marker.picture);
  EXPECT_EQ(marker.shape, bn::draw::MarkerShape::kCircle);
  EXPECT_EQ(marker.Text(), "\xE2\x97\xA6");
  EXPECT_EQ((std::array<int, 4>{marker.width, marker.height, marker.left, marker.top}),
            (std::array<int, 4>{6, 6, 1, 9}));
  EXPECT_EQ(marker.advance, 8);
  EXPECT_EQ(marker.pen, 50 - 5 - 8);
}

TEST_F(MarkerTest, ShowsTheFacesOwnCircleWhereItHasOne) {
  Open(true, true);
  const ListMarker marker = MarkerOf(Item(StyleMarker::kCircle, 1));
  EXPECT_FALSE(marker.picture);
  EXPECT_EQ(marker.Text(), "\xE2\x97\xA6");
  EXPECT_EQ(marker.advance, 9);
  EXPECT_EQ(marker.pen, 50 - 5 - 9);
  // The square it has no glyph for is still drawn.
  EXPECT_TRUE(MarkerOf(Item(StyleMarker::kSquare, 1)).picture);
}

TEST_F(MarkerTest, DrawsAShapeThatOnlyTheFallbackHasAsTheFacesOwnWouldBe) {
  // The fallback has a circle and a square, twice the size of the face's
  // bullet. The setting still places them in the bullet's box, as it does
  // where there is no fallback.
  Open(true, false, 6, true);
  const ListMarker circle = MarkerOf(Item(StyleMarker::kCircle, 1));
  ASSERT_TRUE(measure_.FallbackOf(own_).Valid());
  EXPECT_TRUE(circle.picture);
  EXPECT_EQ(circle.shape, bn::draw::MarkerShape::kCircle);
  EXPECT_EQ((std::array<int, 4>{circle.width, circle.height, circle.left, circle.top}),
            (std::array<int, 4>{6, 6, 1, 9}));
  EXPECT_EQ(circle.advance, 8);
  const ListMarker square = MarkerOf(Item(StyleMarker::kSquare, 1));
  EXPECT_TRUE(square.picture);
  EXPECT_EQ((std::array<int, 4>{square.width, square.height, square.left, square.top}),
            (std::array<int, 4>{5, 5, 1, 9}));
  // The disc is the face's own bullet, not the fallback's.
  const ListMarker disc = MarkerOf(Item(StyleMarker::kDisc, 1));
  EXPECT_FALSE(disc.picture);
  EXPECT_EQ(disc.advance, 8);

  // A face with no bullet of its own has its disc drawn to the size of its
  // x-height, even though its fallback has a bullet.
  Open(false, false, 6, true);
  const ListMarker drawn = MarkerOf(Item(StyleMarker::kDisc, 1));
  EXPECT_TRUE(drawn.picture);
  EXPECT_EQ((std::array<int, 4>{drawn.width, drawn.height, drawn.left, drawn.top}), (std::array<int, 4>{6, 6, 2, 8}));
  EXPECT_EQ(drawn.advance, 10);

  // A face that has the circle itself shows it as text, whatever its fallback
  // has.
  Open(true, true, 6, true);
  const ListMarker own = MarkerOf(Item(StyleMarker::kCircle, 1));
  EXPECT_FALSE(own.picture);
  EXPECT_EQ(own.advance, 9);
}

TEST_F(MarkerTest, DrawsASquareSevenEighthsTheSizeOfTheBulletsBoxCenteredInIt) {
  Open(true);
  const ListMarker marker = MarkerOf(Item(StyleMarker::kSquare, 1));
  EXPECT_TRUE(marker.picture);
  EXPECT_EQ(marker.shape, bn::draw::MarkerShape::kSquare);
  // Five pixels of six, with the pixel left over at its right and its bottom.
  EXPECT_EQ((std::array<int, 4>{marker.width, marker.height, marker.left, marker.top}),
            (std::array<int, 4>{5, 5, 1, 9}));
  EXPECT_EQ(marker.advance, 8);
}

TEST_F(MarkerTest, CentersASquareInALargerBullet) {
  // Fourteen of sixteen, a pixel in from each side.
  Open(true, false, 16);
  const ListMarker marker = MarkerOf(Item(StyleMarker::kSquare, 1));
  EXPECT_EQ((std::array<int, 4>{marker.width, marker.height, marker.left, marker.top}),
            (std::array<int, 4>{14, 14, 2, 18}));
}

TEST_F(MarkerTest, DrawsADiscByTheXHeightOfAFaceWithNoBullet) {
  Open(false);
  const ListMarker marker = MarkerOf(Item(StyleMarker::kDisc, 1));
  EXPECT_TRUE(marker.picture);
  EXPECT_EQ(marker.shape, bn::draw::MarkerShape::kDisc);
  // The test faces' x-height is 10: a disc 6 across, its middle 5 up, with 2
  // on either side.
  EXPECT_EQ((std::array<int, 4>{marker.width, marker.height, marker.left, marker.top}),
            (std::array<int, 4>{6, 6, 2, 8}));
  EXPECT_EQ(marker.advance, 10);
  EXPECT_EQ(marker.pen, 50 - 5 - 10);
}

TEST_F(MarkerTest, BeginsASpaceAfterTheFirstLineEndsInABlockReadFromRightToLeft) {
  Open(true);
  const SegmentBlock block = Item(StyleMarker::kDecimal, 3, true);
  const ListMarker marker = MarkerOf(block);
  const bn::layout::BlockPlace place = setting_.PlaceOf(block);
  EXPECT_EQ(marker.pen, place.firstLeft + place.firstWidth + 5);
}

TEST_F(MarkerTest, ExtendsPastThePagesTextAsFarAsTheRoomBesideItAndMovesTheItemInByTheShortfall) {
  Open(true);
  // "12." and a space are 28 pixels, and an item for which the book sets no
  // margin has no room for them. Where the choices state no room beside the
  // page's text, the marker reaches past the text by all 28.
  SegmentBlock item = Item(StyleMarker::kDecimal, 12);
  item.style.marginLeft = {};
  EXPECT_EQ(MarkerOf(item).pen, -28);
  EXPECT_EQ(setting_.PlaceOf(item).firstLeft, 0);

  // With 8 pixels beside the page's text, the setting moves the item's lines in
  // by the other 20, and each is 20 narrower.
  ASSERT_TRUE(setting_.Choose({.kind = FaceRole::kSerif,
                               .size = 20,
                               .body = BodyClass::kSerif,
                               .pageWidth = 400,
                               .pageHeight = 600,
                               .pageMargin = 8,
                               .spacing = bn::layout::kNoSpacingLimits,
                               .raggedHyphens = bn::layout::kRaggedHyphens,
                               .justifiedHyphens = bn::layout::kJustifiedHyphens}));
  BlockMeasures measures;
  setting_.MeasureBlock(item, measures);
  EXPECT_EQ(measures.firstWidth, 380 * 4);
  EXPECT_EQ(measures.restWidth, 380 * 4);
  EXPECT_EQ(measures.left, 20 * 4);
  EXPECT_EQ(MarkerOf(item).pen, -8);
  bn::layout::BlockPlace place = setting_.PlaceOf(item);
  EXPECT_EQ((std::array<int, 4>{place.firstLeft, place.restLeft, place.firstWidth, place.restWidth}),
            (std::array<int, 4>{20, 20, 380, 380}));
  // An item whose margin leaves its marker room is not moved.
  EXPECT_EQ(MarkerOf(Item(StyleMarker::kDecimal, 12)).pen, 50 - 28);
  EXPECT_EQ(setting_.PlaceOf(Item(StyleMarker::kDecimal, 12)).firstLeft, 50);

  // In a block read from right to left, the marker begins a space after the
  // first line ends, and would end 20 past the 8 beside the page. So the lines
  // end 20 short of the right, and begin where they did.
  SegmentBlock fromRight = Item(StyleMarker::kDecimal, 12, true);
  fromRight.style.marginLeft = {};
  const ListMarker marker = MarkerOf(fromRight);
  place = setting_.PlaceOf(fromRight);
  EXPECT_EQ((std::array<int, 4>{place.firstLeft, place.restLeft, place.firstWidth, place.restWidth}),
            (std::array<int, 4>{0, 0, 380, 380}));
  EXPECT_EQ(marker.pen + marker.advance, 400 + 8);

  // Lines keep a tenth of the page's text: an item 50 wide is moved in by 10,
  // and its marker still reaches 10 past the room beside the page.
  SegmentBlock narrow = Item(StyleMarker::kDecimal, 12);
  narrow.style.has = static_cast<std::uint16_t>(narrow.style.has | bn::epub::kBlockMarginRight);
  narrow.style.marginLeft = {};
  narrow.style.marginRight = {.em = 0, .px = 2240, .percent = 0};
  setting_.MeasureBlock(narrow, measures);
  EXPECT_EQ(measures.restWidth, 40 * 4);
  EXPECT_EQ(MarkerOf(narrow).pen, -18);
}

TEST_F(MarkerTest, ReturnsNoneForABlockWithNoMarkerOrAnUnknownOne) {
  Open(true);
  SegmentBlock plain = Item(StyleMarker::kDecimal, 3);
  plain.style.has = bn::epub::kBlockSize;
  MarkerOf(plain, false);
  MarkerOf(Item(StyleMarker::kNone, 3), false);
  SegmentBlock unknown = Item(StyleMarker::kDecimal, 3);
  unknown.style.marker = 200;
  MarkerOf(unknown, false);
}

TEST_F(MarkerTest, ReturnsNoMarkerWithoutSteps) {
  image_ = bn::test::FontImageBytes({MadeFace(kFallback, kRegular, 20)});
  ASSERT_EQ(fonts_.Open(image_), FontStatus::kOk);
  EXPECT_FALSE(setting_.Choose({.kind = FaceRole::kSerif,
                                .size = 20,
                                .body = BodyClass::kSerif,
                                .pageWidth = 400,
                                .pageHeight = 600,
                                .spacing = bn::layout::kNoSpacingLimits,
                                .raggedHyphens = bn::layout::kRaggedHyphens,
                                .justifiedHyphens = bn::layout::kJustifiedHyphens}));
  std::array<ListMarker, bn::layout::kMostMarkers> markers;
  EXPECT_EQ(setting_.Markers(Item(StyleMarker::kDecimal, 3), 0, false, markers), 0U);
}

TEST_F(MarkerTest, PlacesTheMarkerOfAnOuterItemOnTheSameLineASpaceOutsideThatItem) {
  Open(true);
  // A disc ends a space before the line, at 37. The outer item's side is 40
  // of a book's pixels further out, at 0, and its "3." ends a space before it.
  SegmentBlock block = Item(StyleMarker::kDisc, 1);
  AddOuter(block, StyleMarker::kDecimal, 3, 320);
  const std::vector<ListMarker> markers = MarkersOf(block);
  ASSERT_EQ(markers.size(), 2U);
  EXPECT_EQ(markers[0].Text(), "\xE2\x80\xA2");
  EXPECT_EQ(markers[0].pen, 50 - 5 - 8);
  EXPECT_EQ(markers[1].Text(), "3.");
  EXPECT_EQ(markers[1].style, own_);
  EXPECT_EQ(markers[1].advance, 13);
  EXPECT_EQ(markers[1].pen, 0 - 5 - 13);
  // The side of an item further out would be left of the page's text, where
  // no margin reaches, so its marker ends a space before the "3.".
  AddOuter(block, StyleMarker::kUpperAlpha, 2, 480);
  const std::vector<ListMarker> three = MarkersOf(block);
  ASSERT_EQ(three.size(), 3U);
  EXPECT_EQ(three[2].Text(), "B.");
  EXPECT_EQ(three[2].pen, -18 - 5 - three[2].advance);
}

TEST_F(MarkerTest, KeepsAnOuterMarkerASpaceOutsideTheMarkerInsideIt) {
  Open(true);
  // The outer item's side, at 40, is inside the disc, which begins at 37: the
  // "3." ends a space before the disc instead, so that they do not overlap.
  SegmentBlock block = Item(StyleMarker::kDisc, 1);
  AddOuter(block, StyleMarker::kDecimal, 3, 64);
  const std::vector<ListMarker> markers = MarkersOf(block);
  ASSERT_EQ(markers.size(), 2U);
  EXPECT_EQ(markers[1].pen, 37 - 5 - 13);
  // Where the item's own marker is none, the outer one ends a space before
  // the line or its item, whichever is further out.
  SegmentBlock none = Item(StyleMarker::kNone, 1);
  AddOuter(none, StyleMarker::kDecimal, 3, 64);
  const std::vector<ListMarker> alone = MarkersOf(none);
  ASSERT_EQ(alone.size(), 1U);
  EXPECT_EQ(alone[0].Text(), "3.");
  EXPECT_EQ(alone[0].pen, 40 - 5 - 13);
  // An outer marker that is none is left out.
  SegmentBlock blank = Item(StyleMarker::kDisc, 1);
  AddOuter(blank, StyleMarker::kNone, 3, 320);
  EXPECT_EQ(MarkersOf(blank).size(), 1U);
}

TEST_F(MarkerTest, HoldsAnOuterItemsMarginAsItHoldsTheBlocks) {
  Open(true);
  ASSERT_TRUE(setting_.Choose({.kind = FaceRole::kSerif,
                               .size = 20,
                               .body = BodyClass::kSerif,
                               .pageWidth = 400,
                               .pageHeight = 600,
                               .spacing = bn::layout::SpacingLimits{},
                               .raggedHyphens = bn::layout::kRaggedHyphens,
                               .justifiedHyphens = bn::layout::kJustifiedHyphens}));
  // The block's 250 pixels are held at 60, 15% of the page. The outer item's
  // side, 245 further out, is at 5, which needs no holding.
  SegmentBlock block = Item(StyleMarker::kDisc, 1);
  block.style.marginLeft = {.em = 0, .px = 1600, .percent = 0};
  AddOuter(block, StyleMarker::kDecimal, 3, 1568);
  ASSERT_EQ(setting_.PlaceOf(block).firstLeft, 60);
  const std::vector<ListMarker> markers = MarkersOf(block);
  ASSERT_EQ(markers.size(), 2U);
  EXPECT_EQ(markers[0].pen, 60 - 5 - 8);
  EXPECT_EQ(markers[1].pen, 5 - 5 - 13);
}

TEST_F(MarkerTest, MovesTheItemInForTheMarkerThatReachesFurthest) {
  Open(true);
  ASSERT_TRUE(setting_.Choose({.kind = FaceRole::kSerif,
                               .size = 20,
                               .body = BodyClass::kSerif,
                               .pageWidth = 400,
                               .pageHeight = 600,
                               .pageMargin = 8,
                               .spacing = bn::layout::kNoSpacingLimits,
                               .raggedHyphens = bn::layout::kRaggedHyphens,
                               .justifiedHyphens = bn::layout::kJustifiedHyphens}));
  // The "3." would begin 18 left of the page's text, 10 past the 8 beside it:
  // the lines move in by 10, and both markers with them.
  SegmentBlock block = Item(StyleMarker::kDisc, 1);
  AddOuter(block, StyleMarker::kDecimal, 3, 320);
  const std::vector<ListMarker> markers = MarkersOf(block);
  ASSERT_EQ(markers.size(), 2U);
  EXPECT_EQ(setting_.PlaceOf(block).firstLeft, 60);
  EXPECT_EQ(markers[0].pen, 60 - 5 - 8);
  EXPECT_EQ(markers[1].pen, -8);
}

TEST_F(MarkerTest, PlacesTheMarkerOfAnItemWithADropCapASpaceOutsideTheCapital) {
  Open(true);
  // The first line is indented by 25 pixels, or reaches out by as many. A drop
  // cap takes the place of the indent and stands at 50, where the later lines
  // begin. A capital that is not dropped is in the first line.
  for (const int indent : {25, -25}) {
    SegmentBlock block = Item(StyleMarker::kDecimal, 3);
    block.style.has =
        static_cast<std::uint16_t>(std::uint32_t{block.style.has} | bn::epub::kBlockIndent | bn::epub::kBlockBreaking);
    block.style.indent = {.em = 0, .px = static_cast<std::int16_t>(indent * 8 * 16 / 20), .percent = 0};
    block.style.breaking = 1U << bn::epub::kBreakDroppedShift;
    AddOuter(block, StyleMarker::kDecimal, 4, 16);
    const std::vector<ListMarker> beside = MarkersOf(block, true);
    ASSERT_EQ(setting_.PlaceOf(block).firstLeft, 50 + indent);
    ASSERT_EQ(beside.size(), 2U);
    EXPECT_EQ(beside[0].pen, 50 - 5 - 13) << indent;
    EXPECT_EQ(beside[1].pen, 32 - 5 - 13) << indent;
    const std::vector<ListMarker> inLine = MarkersOf(block);
    ASSERT_EQ(inLine.size(), 2U);
    EXPECT_EQ(inLine[0].pen, 50 + indent - 5 - 13) << indent;
  }
}

TEST_F(MarkerTest, MovesAnItemThatMayHaveADropCapInForItsMarkerWhetherTheCapitalIsDroppedOrNot) {
  Open(true);
  ASSERT_TRUE(setting_.Choose({.kind = FaceRole::kSerif,
                               .size = 20,
                               .body = BodyClass::kSerif,
                               .pageWidth = 400,
                               .pageHeight = 600,
                               .pageMargin = 8,
                               .spacing = bn::layout::kNoSpacingLimits,
                               .raggedHyphens = bn::layout::kRaggedHyphens,
                               .justifiedHyphens = bn::layout::kJustifiedHyphens}));
  // An item with no margin and a first line indented by 25 pixels, or with
  // margins of 25 and a first line that reaches out by as many. "3." and a space
  // are 18 pixels, 10 more than the 8 beside the page's text, so the lines move
  // in by 10. The marker then begins at the panel's edge where it stands
  // furthest out: beside the capital where the first line is indented, and
  // before the first line where it reaches out.
  for (const bool fromRight : {false, true}) {
    for (const int indent : {25, -25}) {
      SegmentBlock block = Item(StyleMarker::kDecimal, 3, fromRight);
      block.style.has = static_cast<std::uint16_t>(std::uint32_t{block.style.has} | bn::epub::kBlockMarginRight |
                                                   bn::epub::kBlockIndent | bn::epub::kBlockBreaking);
      const std::int16_t margin = indent < 0 ? 160 : 0;
      block.style.marginLeft = {.em = 0, .px = margin, .percent = 0};
      block.style.marginRight = {.em = 0, .px = margin, .percent = 0};
      block.style.indent = {.em = 0, .px = static_cast<std::int16_t>(indent * 8 * 16 / 20), .percent = 0};
      block.style.breaking = 1U << bn::epub::kBreakDroppedShift;
      const std::string which = std::to_string(indent) + (fromRight ? " from the right" : " from the left");
      // How far the marker is from the panel's edge.
      const auto fromEdge = [&](bool besideCapital) {
        const std::vector<ListMarker> markers = MarkersOf(block, besideCapital);
        EXPECT_EQ(markers.size(), 1U) << which;
        return fromRight ? 408 - (markers.front().pen + markers.front().advance) : markers.front().pen + 8;
      };
      EXPECT_EQ(fromEdge(indent > 0), 0) << which;
      EXPECT_EQ(fromEdge(indent < 0), 25) << which;
      const bn::layout::BlockPlace place = setting_.PlaceOf(block);
      EXPECT_EQ(place.restWidth, 400 - (indent < 0 ? 50 : 0) - 10) << which;
      EXPECT_EQ(place.restLeft, (indent < 0 ? 25 : 0) + (fromRight ? 0 : 10)) << which;
      // Where the record marks no drop cap, the marker of an indented line has
      // room, and the lines do not move.
      block.style.breaking = 0;
      EXPECT_EQ(fromEdge(false), indent < 0 ? 0 : 15) << which;
    }
  }
}

TEST_F(MarkerTest, PlacesAnOuterMarkerASpaceAfterItsItemInABlockReadFromRightToLeft) {
  Open(true);
  // The block's right side is 50 in from the page's, at 350, and the outer
  // item's is 40 of a book's pixels further right, at the page's.
  SegmentBlock block = Item(StyleMarker::kDisc, 1, true);
  block.style.has = static_cast<std::uint16_t>(block.style.has | bn::epub::kBlockMarginRight);
  block.style.marginLeft = {};
  block.style.marginRight = {.em = 0, .px = 320, .percent = 0};
  AddOuter(block, StyleMarker::kDecimal, 3, 320);
  const std::vector<ListMarker> markers = MarkersOf(block);
  ASSERT_EQ(markers.size(), 2U);
  EXPECT_EQ(markers[0].pen, 350 + 5);
  EXPECT_EQ(markers[1].pen, 400 + 5);
}

}  // namespace
