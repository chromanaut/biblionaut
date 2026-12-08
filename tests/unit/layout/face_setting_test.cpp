#include "layout/face_setting.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "byte_map_fakes.h"
#include "draw/font.h"
#include "draw/letter.h"
#include "epub/bundle.h"
#include "epub/css.h"
#include "epub/segment.h"
#include "epub/style_values.h"
#include "font_image.h"
#include "hyphen_patterns.h"
#include "layout/chapter_hyphenators.h"
#include "layout/chapter_pager.h"
#include "layout/face_measure.h"
#include "layout/hyphenator.h"
#include "outline_image.h"

namespace {

using bn::draw::FaceRole;
using bn::draw::FontImage;
using bn::draw::FontStatus;
using bn::draw::LetterMeasures;
using bn::draw::LetterPainter;
using bn::draw::LetterStatus;
using bn::epub::BundleTotals;
using bn::epub::CssFamilyClass;
using bn::epub::RunStyle;
using bn::epub::SegmentBlock;
using bn::epub::SegmentPicture;
using bn::epub::StyleLength;
using bn::epub::StyleMarker;
using bn::layout::BlockMeasures;
using bn::layout::BodyClass;
using bn::layout::BodyClassOf;
using bn::layout::ChapterHyphenators;
using bn::layout::DroppedLetter;
using bn::layout::FaceMeasure;
using bn::layout::FaceSetting;
using bn::layout::Hyphenator;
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
// Every bit a run's style may have but the two for bold and italic.
constexpr std::uint16_t kNeitherBoldNorItalic = 0x7CU;

// How wide a face of the test image draws an a, in pixels: no two faces
// alike, so that a width says which face text was measured in.
constexpr std::uint32_t WidthIn(std::uint8_t role, std::uint8_t style, std::uint16_t size) {
  return size + (40U * role) + (100U * style);
}

// What a fallback face draws for a character only it has.
constexpr std::string_view kAlpha = "\xCE\xB1";
constexpr std::uint32_t FallbackWidth(std::uint16_t size) { return 500U + size; }

// How far apart a face of the test image says its baselines are.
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

  // A page 400 by 600, a book's spacing held to no limits: tests of the
  // limits give their own (Limited()).
  ReadingChoices Choices(FaceRole kind, std::uint16_t size, BodyClass body = BodyClass::kSerif) {
    return {.kind = kind,
            .size = size,
            .body = body,
            .pageWidth = 400,
            .pageHeight = 600,
            .spacing = bn::layout::kNoSpacingLimits};
  }

  // Limits of these tests' own, none of them the reader's defaults: on the
  // page of 400 by 600, margins of 80 at the most, indents of 20, spaces of
  // 180; and lines of text set at 20 between 18 and 30 apart, at 30 between
  // 27 and 45.
  static constexpr bn::layout::SpacingLimits kLimits{
      .mostMargin = 200, .mostIndent = 50, .mostSpace = 300, .leastLineHeight = 900, .mostLineHeight = 1500};

  ReadingChoices Limited(FaceRole kind, std::uint16_t size, BodyClass body = BodyClass::kSerif) {
    ReadingChoices choices = Choices(kind, size, body);
    choices.spacing = kLimits;
    return choices;
  }

  // How wide `text` is measured in a style number, in pixels.
  std::uint32_t Measured(std::uint16_t style, std::string_view text = "a") {
    const std::array<std::uint8_t, 1> ends{static_cast<std::uint8_t>(text.size())};
    std::array<std::uint16_t, 1> widths{};
    std::array<std::uint16_t, 1> hyphens{};
    measure_.Measure(text, style, ends, widths, hyphens);
    return widths[0] / FaceMeasure::kUnitsToAPixel;
  }

  // The style number a run of a block is given.
  std::uint16_t NumberFor(const SegmentBlock& block, const RunStyle& run) {
    RunMeasures measures;
    setting_.MeasureRun(block, run, measures);
    return measures.style;
  }

  // How wide an a of a run is measured, as the pager would have it set:
  // the block asked of first, and then the run.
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

// ---- The book's body class ----

BundleTotals TotalsOf(std::uint64_t unset, std::uint64_t serif, std::uint64_t sans) {
  BundleTotals totals;
  totals.classCharacters[std::to_underlying(CssFamilyClass::kUnset)] = unset;
  totals.classCharacters[std::to_underlying(CssFamilyClass::kSerif)] = serif;
  totals.classCharacters[std::to_underlying(CssFamilyClass::kSans)] = sans;
  totals.classCharacters[std::to_underlying(CssFamilyClass::kMono)] = 1'000'000;
  totals.classCharacters[std::to_underlying(CssFamilyClass::kScript)] = 1'000'000;
  totals.classCharacters[std::to_underlying(CssFamilyClass::kOther)] = 1'000'000;
  return totals;
}

TEST(BodyClassTest, ABookIsSansOnlyWhereMoreOfItIsSansThanIsSerifAndUnnamedTogether) {
  EXPECT_EQ(BodyClassOf(TotalsOf(0, 0, 0)), BodyClass::kSerif);
  EXPECT_EQ(BodyClassOf(TotalsOf(100, 0, 0)), BodyClass::kSerif);
  EXPECT_EQ(BodyClassOf(TotalsOf(0, 100, 0)), BodyClass::kSerif);
  EXPECT_EQ(BodyClassOf(TotalsOf(0, 0, 1)), BodyClass::kSans);
  EXPECT_EQ(BodyClassOf(TotalsOf(60, 40, 100)), BodyClass::kSerif);
  EXPECT_EQ(BodyClassOf(TotalsOf(60, 40, 101)), BodyClass::kSans);
  EXPECT_EQ(BodyClassOf(TotalsOf(0, 100, 99)), BodyClass::kSerif);
  EXPECT_EQ(BodyClassOf(TotalsOf(100, 0, 101)), BodyClass::kSans);
}

TEST(BodyClassTest, ABookWithAChapterNotImportedHasNoBodyClassYet) {
  BundleTotals totals = TotalsOf(0, 0, 500);
  totals.notImported = 1;
  EXPECT_EQ(BodyClassOf(totals), BodyClass::kUndetermined);
  totals.notImported = 0;
  EXPECT_EQ(BodyClassOf(totals), BodyClass::kSans);
}

TEST(BodyClassTest, EachBodyClassHasAName) {
  EXPECT_STREQ(bn::layout::BodyClassName(BodyClass::kUndetermined), "undetermined");
  EXPECT_STREQ(bn::layout::BodyClassName(BodyClass::kSerif), "serif");
  EXPECT_STREQ(bn::layout::BodyClassName(BodyClass::kSans), "sans");
}

// ---- Sizes ----

TEST_F(FaceSettingTest, TheStepsAreTheSizesTheImageHasARegularFaceOfTheReadersKindAt) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 24)));
  EXPECT_EQ(std::vector<std::uint16_t>(setting_.Steps().begin(), setting_.Steps().end()),
            (std::vector<std::uint16_t>{20, 24, 30}));
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSans, 24)));
  EXPECT_EQ(std::vector<std::uint16_t>(setting_.Steps().begin(), setting_.Steps().end()),
            (std::vector<std::uint16_t>{20, 30}));
}

TEST_F(FaceSettingTest, AKindThatIsNeitherSerifNorSansIsTakenAsSerif) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kMono, 24)));
  EXPECT_EQ(setting_.Steps().size(), 3U);
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset)), WidthIn(kSerif, kRegular, 24));
}

TEST_F(FaceSettingTest, TheReadersSizeIsTheNearestStepAndTheSmallerOfTwoAsNear) {
  const std::vector<std::pair<std::uint16_t, std::uint16_t>> cases = {
      {0, 20},  {1, 20},  {20, 20}, {21, 20}, {22, 20}, {23, 24},   {24, 24},
      {26, 24}, {27, 24}, {28, 30}, {30, 30}, {31, 30}, {1000, 30}, {65535, 30}};
  for (const auto& [asked, step] : cases) {
    ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, asked)));
    EXPECT_EQ(setting_.Size(), step) << "asked for " << asked;
  }
}

TEST_F(FaceSettingTest, NoMoreStepsAreKeptThanTheMostAndThoseAreTheSmallest) {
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

TEST_F(FaceSettingTest, AnImageWithNoRegularFaceOfTheKindSetsNothing) {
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

  // And the other kind of the same image does.
  EXPECT_TRUE(setting.Choose(Choices(FaceRole::kSans, 20)));
}

TEST_F(FaceSettingTest, ARunIsSetAtTheStepNearestItsSizeOfItsBlocksOfTheReaders) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 24)));
  struct Case {
    std::uint16_t block;
    std::uint16_t run;
    std::uint16_t step;
  };
  // 24 pixels by the block's thousandths by the run's.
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
                                   // 22 pixels is as near 20 as 24, and is set at 20; a little over is 24.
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

TEST_F(FaceSettingTest, TheBooksBodyIsSetInTheReadersKindAndTheOtherKindInTheOther) {
  struct Case {
    BodyClass body;
    FaceRole reader;
    std::uint8_t unnamed;  // What text that names no face, or a serif, is set in,
    std::uint8_t sans;     // and what text in a sans is.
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

TEST_F(FaceSettingTest, WhileTheBodyClassIsNotKnownAllProportionalTextIsInTheReadersKind) {
  for (const FaceRole reader : {FaceRole::kSerif, FaceRole::kSans}) {
    ASSERT_TRUE(setting_.Choose(Choices(reader, 20, BodyClass::kUndetermined)));
    const auto kind = std::to_underlying(reader);
    EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset)), WidthIn(kind, kRegular, 20));
    EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kSerif)), WidthIn(kind, kRegular, 20));
    EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kSans)), WidthIn(kind, kRegular, 20));
    EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kMono)), WidthIn(kMono, kRegular, 20));
  }
}

TEST_F(FaceSettingTest, MonospaceTextIsInTheMonospaceFaceWhateverTheReaderChose) {
  for (const FaceRole reader : {FaceRole::kSerif, FaceRole::kSans}) {
    for (const BodyClass body : {BodyClass::kSerif, BodyClass::kSans}) {
      ASSERT_TRUE(setting_.Choose(Choices(reader, 30, body)));
      EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kMono)), WidthIn(kMono, kRegular, 30));
      // The image has no bold or italic of it: the regular is the nearest.
      EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kMono, bn::epub::kTextBold | bn::epub::kTextItalic)),
                WidthIn(kMono, kRegular, 30));
    }
  }
}

TEST_F(FaceSettingTest, TextInAHandIsTheReadersKindWithItsItalicTurnedOver) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20, BodyClass::kSans)));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kScript)), WidthIn(kSerif, kItalic, 20));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kScript, bn::epub::kTextItalic)), WidthIn(kSerif, kRegular, 20));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kScript, bn::epub::kTextBold)), WidthIn(kSerif, kBoldItalic, 20));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kScript, bn::epub::kTextBold | bn::epub::kTextItalic)),
            WidthIn(kSerif, kBold, 20));
}

TEST_F(FaceSettingTest, TextOfAFaceNothingIsKnownOfIsInTheReadersKind) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20, BodyClass::kSans)));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kOther)), WidthIn(kSerif, kRegular, 20));
  // A class there is none of is taken the same way.
  RunStyle run;
  run.familyClass = 6;
  EXPECT_EQ(RunWidth(run), WidthIn(kSerif, kRegular, 20));
  run.familyClass = 255;
  EXPECT_EQ(RunWidth(run), WidthIn(kSerif, kRegular, 20));
}

TEST_F(FaceSettingTest, ARunIsBoldOrItalicAsItsStyleSaysInTheNearestStyleTheImageHas) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 24)));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset, bn::epub::kTextBold)), WidthIn(kSerif, kBold, 24));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset, bn::epub::kTextItalic)), WidthIn(kSerif, kItalic, 24));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset, bn::epub::kTextBold | bn::epub::kTextItalic)),
            WidthIn(kSerif, kBoldItalic, 24));
  // Nothing else a style says changes the face.
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset, kNeitherBoldNorItalic)), WidthIn(kSerif, kRegular, 24));
  // The sans has a bold and no italic: bold italic gives way to bold, and
  // italic to regular.
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kSans, bn::epub::kTextBold | bn::epub::kTextItalic), 1250),
            WidthIn(kSans, kBold, 30));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kSans, bn::epub::kTextItalic), 1250), WidthIn(kSans, kRegular, 30));
}

TEST_F(FaceSettingTest, AKindTheImageHasNoneOfAtAStepGivesWayToTheReadersKind) {
  // Neither the sans nor the monospace face is in the image at 24 pixels.
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 24)));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kSans)), WidthIn(kSerif, kRegular, 24));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kMono, bn::epub::kTextBold)), WidthIn(kSerif, kBold, 24));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kSans), 1250), WidthIn(kSans, kRegular, 30));
  const FaceSetting::Which which = setting_.FaceFor(BlockOfSize(1000), RunOf(CssFamilyClass::kMono));
  EXPECT_EQ(which, (FaceSetting::Which{.kind = FaceRole::kSerif, .style = kRegular, .size = 24}));
}

// ---- Numbers ----

TEST_F(FaceSettingTest, ARunsNumberHasItsFaceAndTheFallbackFaceOfItsSize) {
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

TEST_F(FaceSettingTest, AStepTheImageHasNoFallbackFaceAtHasNone) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 24)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  const std::uint16_t number = NumberFor(block, RunOf(CssFamilyClass::kUnset));
  EXPECT_EQ(measure_.FaceOf(number).Size(), 24);
  EXPECT_FALSE(measure_.FallbackOf(number).Valid());
}

TEST_F(FaceSettingTest, RunsInOneFaceShareANumberAndKeepItFromOneBlockToTheNext) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  const std::uint16_t plain = NumberFor(block, RunOf(CssFamilyClass::kUnset));
  const std::uint16_t bold = NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextBold));
  EXPECT_NE(plain, bold);
  // Runs that come to the same face, however they say it.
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

// The runs of the test image's faces a serif reader's block can be in: 17
// of them, the first the block's own.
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

TEST_F(FaceSettingTest, ANinthFaceInABlockIsSetInTheBlocksOwnFaceAndCounted) {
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

  // The ninth, and the tenth: each in the block's own, which is the first.
  EXPECT_EQ(NumberFor(block, runs[8]), numbers[0]);
  EXPECT_EQ(NumberFor(block, runs[9]), numbers[0]);
  EXPECT_EQ(setting_.RunsGivenUp(), 2U);
  EXPECT_EQ(setting_.FacesSet(), FaceSetting::kMostFaces);
  // Every face a run of the block took is where it was.
  for (std::size_t i = 0; i < FaceSetting::kMostFaces; ++i) {
    EXPECT_EQ(NumberFor(block, runs[i]), numbers[i]);
    const FaceSetting::Which which = setting_.FaceFor(block, runs[i]);
    EXPECT_EQ(Measured(numbers[i]), WidthIn(std::to_underlying(which.kind), which.style, which.size));
  }
  EXPECT_EQ(setting_.RunsNotHeld(), 0U);
}

TEST_F(FaceSettingTest, ANewFaceTakesTheNumberUsedLeastLatelyThatTheBlockHasNotTaken) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const std::vector<RunStyle> runs = EveryFace();
  SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  std::vector<std::uint16_t> numbers;
  numbers.reserve(FaceSetting::kMostFaces);
  for (std::size_t i = 0; i < FaceSetting::kMostFaces; ++i) {
    numbers.push_back(NumberFor(block, runs[i]));
  }
  // The second and the third are used again, so that they are not the
  // ones used least lately.
  EXPECT_EQ(NumberFor(block, runs[1]), numbers[1]);
  EXPECT_EQ(NumberFor(block, runs[2]), numbers[2]);
  // In the next block, the faces taken first are 3 and then 0; a new face
  // then has the number of the one used least lately of the rest, which is
  // 4's; and the one after that 5's.
  BlockOf(block);
  EXPECT_EQ(NumberFor(block, runs[3]), numbers[3]);
  EXPECT_EQ(NumberFor(block, runs[0]), numbers[0]);
  EXPECT_EQ(NumberFor(block, runs[8]), numbers[4]);
  EXPECT_EQ(NumberFor(block, runs[9]), numbers[5]);
  EXPECT_EQ(setting_.FacesSet(), FaceSetting::kMostFaces + 2);
  EXPECT_EQ(setting_.RunsGivenUp(), 0U);
  const FaceSetting::Which which = setting_.FaceFor(block, runs[8]);
  EXPECT_EQ(Measured(numbers[4]), WidthIn(std::to_underlying(which.kind), which.style, which.size));
  // The face that lost its number is given another when it is wanted again:
  // the one used least lately of those left, which is 6's.
  const std::uint16_t again = NumberFor(block, runs[4]);
  EXPECT_EQ(again, numbers[6]);
  EXPECT_EQ(Measured(again), WidthIn(kSerif, kRegular, 24));
}

TEST_F(FaceSettingTest, ARunGivenUpIsSetInItsBlocksOwnFaceWhicheverNumberThatHas) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const std::vector<RunStyle> runs = EveryFace();
  const SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  for (std::size_t i = 0; i < FaceSetting::kMostFaces; ++i) {
    NumberFor(block, runs[i]);
  }
  // The first is used again, so that the number used least lately is not
  // number 0.
  const std::uint16_t first = NumberFor(block, runs[0]);

  // A block of text half as large again, whose own face none of those is.
  const SegmentBlock large = BlockOfSize(1500);
  BlockOf(large);
  const std::uint16_t own = NumberFor(large, RunOf(CssFamilyClass::kUnset));
  EXPECT_NE(own, first);
  EXPECT_NE(own, 0);
  EXPECT_EQ(Measured(own), WidthIn(kSerif, kRegular, 30));
  // Seven faces more, at 30 pixels and at 24; and a ninth, at 20.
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

TEST_F(FaceSettingTest, TheRecordOfTheBlockBeforeMayBeAskedOfFirst) {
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
      EXPECT_EQ(Measured(number), WidthIn(std::to_underlying(which.kind), which.style, which.size)) << i;
    }
  }
  EXPECT_EQ(setting_.RunsGivenUp(), 12U);
}

TEST_F(FaceSettingTest, TextInSmallCapitalsIsInItsFaceWithANumberOfItsOwn) {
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
  // The same face as text that is not: its small letters are drawn as its
  // small capitals, which this image has none of, and so as they are.
  EXPECT_EQ(measure_.FaceOf(small).Style(), measure_.FaceOf(plain).Style());
  EXPECT_EQ(measure_.FaceOf(smallBold).Style(), kBold);
  EXPECT_EQ(Measured(small), Measured(plain));
  // Another run in small capitals takes the same number.
  EXPECT_EQ(NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextSmallCaps)), small);
  EXPECT_TRUE(setting_.FaceFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextSmallCaps)).smallCapitals);
  EXPECT_FALSE(setting_.FaceFor(block, RunOf(CssFamilyClass::kUnset)).smallCapitals);
}

TEST_F(FaceSettingTest, TextWithOldStyleFiguresIsInItsFaceWithANumberOfItsOwn) {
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
  // The same face as text that is not: its figures are drawn as its
  // old-style figures, which this image has none of, and so as they are.
  EXPECT_EQ(measure_.FaceOf(oldstyle).Style(), measure_.FaceOf(plain).Style());
  EXPECT_EQ(Measured(oldstyle), Measured(plain));
  EXPECT_EQ(NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextOldstyleFigures)), oldstyle);
  EXPECT_TRUE(setting_.FaceFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextOldstyleFigures)).oldstyleFigures);
  EXPECT_FALSE(setting_.FaceFor(block, RunOf(CssFamilyClass::kUnset)).oldstyleFigures);
}

TEST_F(FaceSettingTest, RaisedTextStandsAThirdOfItsBlocksStepAndAPixelUpAndLoweredAFifthAndAPixelDown) {
  // The reader's size is 20, and the block's step 30: so far is of the
  // block's step, and the text is set at the step its own size comes to.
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

TEST_F(FaceSettingTest, RaisedTextHasANumberOfItsOwnThoughItIsInTheFaceOfTextThatIsNot) {
  // At the smallest step what is raised and smaller is set at that step
  // too, in the same face as the text it is in.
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

TEST_F(FaceSettingTest, ForgettingLeavesNoNumberWithAFace) {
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
  // And a run is given its face anew.
  BlockOf(block);
  EXPECT_EQ(Measured(NumberFor(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextBold))), WidthIn(kSerif, kBold, 20));
  EXPECT_EQ(setting_.FacesSet(), 3U);
}

TEST_F(FaceSettingTest, ChoosingAgainForgetsTheFacesOfTheChoiceBefore) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset)), WidthIn(kSerif, kRegular, 20));
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSans, 30)));
  for (std::uint16_t number = 0; number < FaceSetting::kMostFaces; ++number) {
    EXPECT_FALSE(measure_.FaceOf(number).Valid());
  }
  EXPECT_EQ(RunWidth(RunOf(CssFamilyClass::kUnset)), WidthIn(kSans, kRegular, 30));
}

// ---- Faces of an image that is read a face at a time ----

// How many bytes of a map holding the test image's header and `faces` of
// its faces come to.
std::size_t RoomFor(const std::vector<std::uint8_t>& image, const std::vector<FaceSetting::Which>& faces) {
  bn::test::CopyingByteMap map(image);
  FontImage fonts;
  EXPECT_EQ(fonts.Open(map), FontStatus::kOk);
  for (const FaceSetting::Which& which : faces) {
    bn::draw::Face face = fonts.Find(which.kind, which.style, which.size);
    EXPECT_TRUE(fonts.Hold(face));
  }
  return map.MappedBytes();
}

TEST_F(FaceSettingTest, ARunWhoseFaceCannotBeHeldIsSetInTheBlocksOwnFaceAndCounted) {
  // Room for the serif's regular and its fallback face, and no more.
  const std::size_t room = RoomFor(image_, {{.kind = FaceRole::kSerif, .style = kRegular, .size = 20},
                                            {.kind = FaceRole::kFallback, .style = kRegular, .size = 20}});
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
  // It is asked for again each time, and had once there is room.
  setting.MeasureRun(block, RunOf(CssFamilyClass::kUnset, bn::epub::kTextBold), bold);
  EXPECT_EQ(setting.RunsNotHeld(), 2U);
}

TEST_F(FaceSettingTest, AFallbackFaceThatCannotBeHeldIsDoneWithout) {
  const std::size_t room = RoomFor(image_, {{.kind = FaceRole::kSerif, .style = kRegular, .size = 20}});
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

TEST_F(FaceSettingTest, WhereTheBlocksOwnFaceCannotBeHeldTheFaceUsedLastIsTaken) {
  // Room for the serif at 30 pixels, its italic and their fallback, which
  // the first block is in; the second block's own face, at 20, cannot be
  // held.
  const std::size_t room = RoomFor(image_, {{.kind = FaceRole::kSerif, .style = kRegular, .size = 30},
                                            {.kind = FaceRole::kFallback, .style = kRegular, .size = 30},
                                            {.kind = FaceRole::kSerif, .style = kItalic, .size = 30}});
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

TEST_F(FaceSettingTest, WithNoFaceHeldAtAllTextTakesNoRoom) {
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
  // The metrics of a face are had without holding it.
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

TEST_F(FaceSettingTest, AnEmIsTheReadersSizeAndABooksPixelASixteenthOfIt) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 24)));
  EXPECT_EQ(setting_.Pixels(Em(64)), 24);
  EXPECT_EQ(setting_.Pixels(Em(32)), 12);
  EXPECT_EQ(setting_.Pixels(Em(1)), 0);  // Three eighths of a pixel.
  EXPECT_EQ(setting_.Pixels(Em(2)), 1);  // Three quarters.
  EXPECT_EQ(setting_.Pixels(Em(-64)), -24);
  EXPECT_EQ(setting_.Pixels(Em(-2)), -1);
  EXPECT_EQ(setting_.Pixels(Px(8 * 16)), 24);
  EXPECT_EQ(setting_.Pixels(Px(8)), 2);    // One and a half: a half goes up,
  EXPECT_EQ(setting_.Pixels(Px(-8)), -1);  // below nothing as above it.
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

TEST_F(FaceSettingTest, ABlocksLinesAreAsWideAsThePageLessItsMarginsAndItsFirstLessItsIndent) {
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

  // A first line that hangs out is wider than the rest, and reaches no
  // further than the page's edge.
  block.style.indent = Em(-64);
  measures = BlockOf(block);
  EXPECT_EQ(measures.restWidth, 340 * 4);
  EXPECT_EQ(measures.firstWidth, 360 * 4);
  block.style.indent = Em(-640);
  EXPECT_EQ(BlockOf(block).firstWidth, 360 * 4);

  // A margin less than nothing is nothing: it makes no line wider than the
  // page, and takes no width from the other side's. And none makes a line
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

TEST_F(FaceSettingTest, AMarginIsHeldToItsLimitOfThePage) {
  // A fifth of the page's 400 pixels is 80, whichever side.
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSerif, 20)));
  SegmentBlock block;
  block.style.marginLeft = Percent(30);
  block.style.marginRight = Em(64 * 5);  // 100 pixels.
  BlockMeasures measures = BlockOf(block);
  EXPECT_EQ(measures.restWidth, 240 * 4);
  EXPECT_EQ(measures.firstWidth, 240 * 4);
  EXPECT_EQ(measures.left, 80 * 4);
  // One of 80 is as it is, and so is one less.
  block.style.marginLeft = Em(256);      // 80.
  block.style.marginRight = Percent(5);  // 20.
  measures = BlockOf(block);
  EXPECT_EQ(measures.restWidth, 300 * 4);
  EXPECT_EQ(measures.left, 80 * 4);
  // On a page 200 wide, 40.
  ReadingChoices choices = Limited(FaceRole::kSerif, 20);
  choices.pageWidth = 200;
  ASSERT_TRUE(setting_.Choose(choices));
  block.style.marginLeft = Percent(30);
  block.style.marginRight = {};
  EXPECT_EQ(BlockOf(block).restWidth, 160 * 4);
}

TEST_F(FaceSettingTest, TheMarginsOfBlocksOneInsideAnotherAreHeldTogether) {
  // At 20 pixels a browser's quotation is 40 of a book's pixels, 50 here,
  // in from each side; two, one inside the other, would be 100 and are held
  // to 80; and three are no further in than two.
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
  // instead of 160. One at 70% is 280 wide, as the book says.
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSerif, 20)));
  bn::layout::BlockPlace place = setting_.PlaceOf(CenteredAt(Percent(40)));
  EXPECT_EQ(place.restLeft, 80);
  EXPECT_EQ(place.restWidth, 240);
  place = setting_.PlaceOf(CenteredAt(Percent(70)));
  EXPECT_EQ(place.restLeft, 60);
  EXPECT_EQ(place.restWidth, 280);
}

TEST_F(FaceSettingTest, TheFirstLinesIndentIsHeldByItselfOnTopOfTheMargin) {
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSerif, 20)));
  // An indent within 20 is as it is, and one past it is 20.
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
  // In a block whose margin is held, as a paragraph in a quotation, it is
  // kept, on top of the margin as held.
  block.style.marginLeft = Percent(30);
  block.style.indent = Em(32);
  place = setting_.PlaceOf(block);
  EXPECT_EQ(place.restLeft, 80);
  EXPECT_EQ(place.firstLeft, 90);
  EXPECT_EQ(place.restWidth, 320);
  EXPECT_EQ(place.firstWidth, 310);
  EXPECT_EQ(BlockOf(block).firstWidth, 310 * 4);
}

TEST_F(FaceSettingTest, AHangingIndentIsHeldByItselfAndToTheEdgeOfThePage) {
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSerif, 20)));
  // A first line that hangs out begins as far back as its indent says, 20
  // at the most, and no further back than the page's edge.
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
  // From a margin that is held, back from where it is held.
  block.style.marginLeft = Percent(30);
  block.style.indent = Em(-32);
  place = setting_.PlaceOf(block);
  EXPECT_EQ(place.restLeft, 80);
  EXPECT_EQ(place.firstLeft, 70);
  EXPECT_EQ(place.firstWidth, 330);
}

TEST_F(FaceSettingTest, WithNoLimitsABooksSpacingIsAsItIsWritten) {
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

TEST_F(FaceSettingTest, TheReaderChoosesTheLimitsAndTheirOwnAreTheDefault) {
  EXPECT_EQ(ReadingChoices{}.spacing, bn::layout::SpacingLimits{});
  // Choosing again with other limits gives other answers.
  SegmentBlock block;
  block.style.marginLeft = Percent(30);
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSerif, 20)));
  EXPECT_EQ(setting_.PlaceOf(block).restLeft, 80);
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  EXPECT_EQ(setting_.PlaceOf(block).restLeft, 120);
}

TEST_F(FaceSettingTest, AWiderPageThanTheMeasureCanSayIsHeldToWhatItCan) {
  ReadingChoices choices = Choices(FaceRole::kSerif, 20);
  choices.pageWidth = 65535;
  ASSERT_TRUE(setting_.Choose(choices));
  const BlockMeasures measures = BlockOf(SegmentBlock{});
  EXPECT_EQ(measures.restWidth, FaceMeasure::kMostPixels * FaceMeasure::kUnitsToAPixel);
  EXPECT_EQ(measures.firstWidth, measures.restWidth);
  choices.pageWidth = 40000;
  ASSERT_TRUE(setting_.Choose(choices));
  EXPECT_EQ(BlockOf(SegmentBlock{}).restWidth, FaceMeasure::kMostPixels * FaceMeasure::kUnitsToAPixel);
  // A percentage is of the page as it is held.
  EXPECT_EQ(setting_.Pixels(Percent(100)), FaceMeasure::kMostPixels);
}

TEST_F(FaceSettingTest, ALineIsAsHighAsItsBlockSaysOrAsTheReadersFaceGivesAtItsStep) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSans, 20, BodyClass::kSerif)));
  // Nothing said: the reader's kind of face, at the step the block's text
  // is set at, though the block's own text is in the other kind.
  EXPECT_EQ(BlockOf(BlockOfSize(1000)).lineHeight, LineOf(kSans, 20));
  EXPECT_EQ(BlockOf(BlockOfSize(1400)).lineHeight, LineOf(kSans, 30));

  // A multiple of the step, to the nearest pixel.
  SegmentBlock block = BlockOfSize(1000);
  block.style.has |= bn::epub::kBlockLineHeight;
  block.style.lineMultiple = 1200;
  EXPECT_EQ(BlockOf(block).lineHeight, 24);
  block.style.lineMultiple = 1225;  // 24.5 pixels.
  EXPECT_EQ(BlockOf(block).lineHeight, 25);
  block.style.size = 1400;  // Set at 30.
  block.style.lineMultiple = 1500;
  EXPECT_EQ(BlockOf(block).lineHeight, 45);
  block.style.lineMultiple = 1;
  EXPECT_EQ(BlockOf(block).lineHeight, 1);
  block.style.lineMultiple = 65535;
  EXPECT_EQ(BlockOf(block).lineHeight, 1966);

  // A length, where the multiple is nothing; less than nothing is still a
  // line a pixel high.
  block.style.lineMultiple = 0;
  block.style.lineHeight = Em(96);
  EXPECT_EQ(BlockOf(block).lineHeight, 30);
  block.style.lineHeight = Em(-96);
  EXPECT_EQ(BlockOf(block).lineHeight, 1);

  // What the record holds of a height it does not say it has is not read.
  block.style.has = bn::epub::kBlockSize;
  block.style.lineMultiple = 3000;
  EXPECT_EQ(BlockOf(block).lineHeight, LineOf(kSans, 30));
}

TEST_F(FaceSettingTest, ALineHeightOfNothingIsNormalWhichIsTheReadersFacesOwn) {
  // As the importer writes `line-height: normal`, and not held, though the
  // limits would have lines at 20 no further apart than 30.
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSans, 20, BodyClass::kSerif)));
  SegmentBlock block = BlockOfSize(1000);
  block.style.has |= bn::epub::kBlockLineHeight;
  EXPECT_EQ(BlockOf(block).lineHeight, LineOf(kSans, 20));
  block.style.size = 1400;
  EXPECT_EQ(BlockOf(block).lineHeight, LineOf(kSans, 30));
}

TEST_F(FaceSettingTest, ALineIsHeldToItsLimitsOfItsStep) {
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSans, 20, BodyClass::kSerif)));
  // At 20, 18 apart at the least and 30 at the most.
  SegmentBlock block = BlockOfSize(1000);
  block.style.has |= bn::epub::kBlockLineHeight;
  for (const auto& [multiple, high] :
       {std::pair<std::uint16_t, int>{1, 18}, {600, 18}, {1200, 24}, {1500, 30}, {3000, 30}, {65535, 30}}) {
    block.style.lineMultiple = multiple;
    EXPECT_EQ(BlockOf(block).lineHeight, high) << multiple;
  }
  // At 30, 27 and 45; and a length the same way.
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

TEST_F(FaceSettingTest, TheSpacesAboveAndBelowABlockAreItsLengthsAndNeverLessThanNothing) {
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
  EXPECT_EQ(measures.hyphenPenalty, FaceSetting::kHyphenPenalty);
}

TEST_F(FaceSettingTest, TheSpacesAboveAndBelowABlockAreHeldToTheirLimitOfThePage) {
  // Of the page's 600 pixels, 180: seven ems at 20, 140, are as they are,
  // and so is 30% of the page's width, 120; ten ems, and the page's width,
  // are 180.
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
  // On a page 300 high, 90.
  ReadingChoices choices = Limited(FaceRole::kSerif, 20);
  choices.pageHeight = 300;
  ASSERT_TRUE(setting_.Choose(choices));
  measures = BlockOf(block);
  EXPECT_EQ(measures.spaceBefore, 90);
  EXPECT_EQ(measures.spaceAfter, 90);
}

TEST_F(FaceSettingTest, APictureIsMadeToFitThePage) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block;
  const StyleLength none;
  SegmentPicture picture{.number = 0, .width = 200, .height = 150, .sized = true};
  // As it is, where it fits; made smaller to the page's width; and never
  // higher than the page.
  EXPECT_EQ(setting_.PictureHeight(block, none, none, &picture), 150);
  picture = {.number = 0, .width = 800, .height = 300, .sized = true};
  EXPECT_EQ(setting_.PictureHeight(block, none, none, &picture), 150);
  picture = {.number = 0, .width = 801, .height = 3, .sized = true};
  EXPECT_EQ(setting_.PictureHeight(block, none, none, &picture), 1);
  picture = {.number = 0, .width = 100, .height = 5000, .sized = true};
  EXPECT_EQ(setting_.PictureHeight(block, none, none, &picture), 600);
  picture = {.number = 0, .width = 65535, .height = 65535, .sized = true};
  EXPECT_EQ(setting_.PictureHeight(block, none, none, &picture), 400);
  // Its own size is taken before what the document declares.
  picture = {.number = 0, .width = 200, .height = 150, .sized = true};
  EXPECT_EQ(setting_.PictureHeight(block, Em(64), Em(640), &picture), 150);

  // One whose size is not known: as high as it is declared, or as a picture
  // of which nothing is known.
  picture.sized = false;
  EXPECT_EQ(setting_.PictureHeight(block, none, Em(128), &picture), 40);
  EXPECT_EQ(setting_.PictureHeight(block, none, Em(128), nullptr), 40);
  EXPECT_EQ(setting_.PictureHeight(block, none, Em(6400), nullptr), 600);
  EXPECT_EQ(setting_.PictureHeight(block, Em(640), none, nullptr), FaceSetting::kUnknownPicture);
  EXPECT_EQ(setting_.PictureHeight(block, none, Em(-64), nullptr), FaceSetting::kUnknownPicture);
  picture = {.number = 0, .width = 0, .height = 150, .sized = true};
  EXPECT_EQ(setting_.PictureHeight(block, none, none, &picture), FaceSetting::kUnknownPicture);
  picture = {.number = 0, .width = 150, .height = 0, .sized = true};
  EXPECT_EQ(setting_.PictureHeight(block, none, none, &picture), FaceSetting::kUnknownPicture);

  // On a page of no height, a pixel.
  ReadingChoices choices = Choices(FaceRole::kSerif, 20);
  choices.pageHeight = 0;
  ASSERT_TRUE(setting_.Choose(choices));
  EXPECT_EQ(setting_.PictureHeight(block, none, none, nullptr), 1);
}

TEST_F(FaceSettingTest, DropsNoCapitalInAnImageWithNoOutlines) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block = BlockOfSize(1000);
  BlockOf(block);
  bn::layout::DroppedMeasures dropped{.lines = 3, .width = 77};
  RunStyle run;
  run.size = 3000;
  setting_.MeasureDropped(block, run, "T", dropped);
  EXPECT_EQ(dropped.lines, 0);
  EXPECT_EQ(dropped.width, 0);
  DroppedLetter letter;
  EXPECT_FALSE(setting_.Dropped(block, run, "T", letter));
  EXPECT_EQ(letter.lines, 0);
}

// ---- A capital that is dropped ----

// An outline of a box, in units.
std::vector<std::uint8_t> BoxOutline(int left, int bottom, int right, int top) {
  return bn::test::OutlineOf({bn::test::BoxContour(left, bottom, right, top)});
}

// The test image, with outlines for the serif in regular and italic and the
// sans in regular: a T and an opening quotation mark, each a box, and a T
// of each face as wide as no other; capitals 700 units of 1,000 high. The
// serif in regular also has a C, a J, a Q and a Y whose boxes reach 100, 200,
// 300 and 750 units below the baseline, as a letter's tail does.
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

// A margin to the left of so many of the page's pixels, at the size of 20
// that these tests read at: a pixel as a book writes one is 20/16 of them,
// and a length has it in eighths.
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
                                 .spacing = bn::layout::kNoSpacingLimits}));
  }

  static RunStyle Sized(std::uint16_t size, std::uint16_t bits = 0,
                        CssFamilyClass familyClass = CssFamilyClass::kUnset) {
    return RunOf(familyClass, bits, size);
  }

  // What the face of outlines `role` and `style` makes of `codePoint` at
  // the size the letter was given.
  LetterMeasures MeasuredIn(std::uint8_t role, std::uint8_t style, std::uint32_t codePoint,
                            const DroppedLetter& letter) const {
    const bn::draw::OutlineFace face = fonts_.FindOutlines(static_cast<FaceRole>(role), style);
    bn::draw::OutlineGlyph glyph;
    EXPECT_TRUE(face.Find(codePoint, glyph));
    LetterMeasures measures;
    EXPECT_EQ(LetterPainter::Measure(glyph, face.Units(), letter.size, measures), LetterStatus::kOk);
    return measures;
  }

  std::vector<std::uint8_t> image_ = ImageWithOutlines();
  FontImage fonts_;
  FaceMeasure measure_;
  FaceSetting setting_{fonts_, measure_};
  const SegmentBlock block_ = BlockOfSize(1000);
};

TEST_F(DroppedCapitalTest, StandsBesideTwoLinesOrThreeByItsSizeAgainstItsBlocks) {
  DroppedLetter letter;
  EXPECT_FALSE(setting_.Dropped(block_, Sized(1799), "T", letter));
  EXPECT_EQ(letter.lines, 0);
  for (const auto& [size, lines] : {std::pair<std::uint16_t, int>{1800, 2}, {3000, 2}, {4000, 2}, {4001, 3}}) {
    ASSERT_TRUE(setting_.Dropped(block_, Sized(size), "T", letter)) << size;
    EXPECT_EQ(letter.lines, lines) << size;
    // It stands on the baseline of the last line beside it.
    EXPECT_EQ(letter.below, 30 * (lines - 1)) << size;
  }
}

TEST_F(DroppedCapitalTest, StandsBesideOneMoreLineForEachLineItsTailReachesInto) {
  // The lines are 30 pixels apart, in a face with an ascent of 16 and a
  // descent of 5. So the next line's text begins 14 pixels below the
  // baseline that the capital stands on.
  DroppedLetter plain;
  ASSERT_TRUE(setting_.Dropped(block_, Sized(3000), "T", plain));
  ASSERT_EQ(plain.lines, 2);
  for (const auto& [capital, lines] : {std::pair<char, int>{'J', 2}, {'Q', 3}, {'Y', 4}}) {
    DroppedLetter letter;
    ASSERT_TRUE(setting_.Dropped(block_, Sized(3000), std::string_view(&capital, 1), letter)) << capital;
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
    setting_.MeasureDropped(block_, Sized(3000), std::string_view(&capital, 1), dropped);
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
  DroppedLetter letter;
  ASSERT_TRUE(setting_.Dropped(close, Sized(3000), "C", letter));
  const LetterMeasures measures = MeasuredIn(kSerif, kRegular, 'C', letter);
  const int tail = measures.height - measures.top;
  ASSERT_GT(tail, 2);
  ASSERT_LE(tail, 5);
  EXPECT_EQ(letter.lines, 2);
  // A tail that reaches further adds a line.
  ASSERT_TRUE(setting_.Dropped(close, Sized(3000), "J", letter));
  EXPECT_EQ(letter.lines, 3);
  EXPECT_EQ(letter.below, 18);
}

TEST_F(DroppedCapitalTest, IsAsHighAsTheLinesItStandsBesideLessOneAndTheTextsCapitals) {
  // The text's capitals at 20 are 14 pixels high, 896 sixty-fourths.
  const bn::draw::OutlineFace serif = fonts_.FindOutlines(FaceRole::kSerif, kRegular);
  for (const auto& [size, lines] : {std::pair<std::uint16_t, int>{3000, 2}, {5000, 3}}) {
    DroppedLetter letter;
    ASSERT_TRUE(setting_.Dropped(block_, Sized(size), "T", letter));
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
  DroppedLetter letter;
  ASSERT_TRUE(setting_.Dropped(block_, Sized(3000), "T", letter));
  const LetterMeasures measures = MeasuredIn(kSerif, kRegular, 'T', letter);
  ASSERT_GT(measures.width, 0);
  // Its ink begins where it stands.
  ASSERT_EQ(letter.glyphs, 1);
  EXPECT_EQ(letter.pen[0] + measures.left, 0);
  EXPECT_EQ(letter.ink, measures.width);
  EXPECT_EQ(letter.width, measures.width + 7);
  bn::layout::DroppedMeasures dropped;
  setting_.MeasureDropped(block_, Sized(3000), "T", dropped);
  EXPECT_EQ(dropped.lines, 2);
  EXPECT_EQ(dropped.width, letter.width * FaceMeasure::kUnitsToAPixel);
}

TEST_F(DroppedCapitalTest, PutsEachCharacterAWholePixelOnFromTheOneBeforeByItsAdvance) {
  DroppedLetter letter;
  ASSERT_TRUE(setting_.Dropped(block_, Sized(3000), "\xE2\x80\x9CT", letter));
  ASSERT_EQ(letter.glyphs, 2);
  const LetterMeasures quote = MeasuredIn(kSerif, kRegular, 0x201C, letter);
  const LetterMeasures tee = MeasuredIn(kSerif, kRegular, 'T', letter);
  // The mark's advance is the nearer to the whole pixel above it, which
  // the pen goes to.
  ASSERT_GE(quote.advance % 4, 2);
  EXPECT_EQ(letter.pen[0], -quote.left);
  EXPECT_EQ(letter.pen[1], letter.pen[0] + ((quote.advance + 2) / 4));
  EXPECT_EQ(letter.ink, letter.pen[1] + tee.left + tee.width);
  EXPECT_EQ(letter.width, letter.ink + 7);
}

TEST_F(DroppedCapitalTest, IsInTheOutlinesOfTheFaceItsRunIsIn) {
  DroppedLetter letter;
  ASSERT_TRUE(setting_.Dropped(block_, Sized(3000, bn::epub::kTextItalic), "T", letter));
  EXPECT_EQ(letter.face.Role(), FaceRole::kSerif);
  EXPECT_EQ(letter.face.Style(), kItalic);
  EXPECT_EQ(letter.ink, MeasuredIn(kSerif, kItalic, 'T', letter).width);
  // Bold has no outlines of its own: the nearest, regular.
  ASSERT_TRUE(setting_.Dropped(block_, Sized(3000, bn::epub::kTextBold), "T", letter));
  EXPECT_EQ(letter.face.Style(), kRegular);
  // The sans, in a book whose text is in the serif.
  ASSERT_TRUE(setting_.Dropped(block_, Sized(3000, 0, CssFamilyClass::kSans), "T", letter));
  EXPECT_EQ(letter.face.Role(), FaceRole::kSans);
  EXPECT_EQ(letter.ink, MeasuredIn(kSans, kRegular, 'T', letter).width);
}

TEST_F(DroppedCapitalTest, IsNotDroppedWithoutAnOutlineForEveryCharacterOrRoomBesideIt) {
  DroppedLetter letter;
  EXPECT_FALSE(setting_.Dropped(block_, Sized(3000), "A", letter));
  EXPECT_FALSE(setting_.Dropped(block_, Sized(3000), "TA", letter));
  EXPECT_FALSE(setting_.Dropped(block_, Sized(3000), "", letter));
  EXPECT_FALSE(setting_.Dropped(block_, Sized(3000), "\xE2\x80", letter));  // Cut short.
  EXPECT_FALSE(setting_.Dropped(block_, Sized(3000), "TTTT", letter));      // More than there may be.
  // The monospace face has no outlines.
  EXPECT_FALSE(setting_.Dropped(block_, Sized(3000, 0, CssFamilyClass::kMono), "T", letter));
  bn::layout::DroppedMeasures dropped{.lines = 3, .width = 77};
  setting_.MeasureDropped(block_, Sized(3000), "A", dropped);
  EXPECT_EQ(dropped.lines, 0);
  EXPECT_EQ(dropped.width, 0);

  // Lines beside it are not to be narrower than a tenth of the page's
  // text, 40 pixels.
  ASSERT_TRUE(setting_.Dropped(block_, Sized(5000), "T", letter));
  const std::int32_t room = 400 - 40 - letter.width;
  SegmentBlock narrow = block_;
  narrow.style.has = static_cast<std::uint16_t>(narrow.style.has | bn::epub::kBlockMarginLeft);
  narrow.style.marginLeft = MarginOf(room - 2);
  EXPECT_TRUE(setting_.Dropped(narrow, Sized(5000), "T", letter));
  narrow.style.marginLeft = MarginOf(room + 2);
  EXPECT_FALSE(setting_.Dropped(narrow, Sized(5000), "T", letter));
}

TEST_F(DroppedCapitalTest, AsksNothingOfTheMeasuresNumbers) {
  BlockMeasures measures;
  setting_.MeasureBlock(block_, measures);
  RunMeasures run;
  setting_.MeasureRun(block_, RunStyle{}, run);
  const std::uint32_t set = setting_.FacesSet();
  DroppedLetter letter;
  ASSERT_TRUE(setting_.Dropped(block_, Sized(3000, bn::epub::kTextItalic), "T", letter));
  bn::layout::DroppedMeasures dropped;
  setting_.MeasureDropped(block_, Sized(3000, bn::epub::kTextItalic), "T", dropped);
  EXPECT_EQ(dropped.lines, 2);
  EXPECT_EQ(setting_.FacesSet(), set);
  RunMeasures again;
  setting_.MeasureRun(block_, RunStyle{}, again);
  EXPECT_EQ(again.style, run.style);
}

// Hyphenators of two languages, each with a table that says which.
struct TwoLanguages {
  TwoLanguages() {
    EXPECT_EQ(hyphenators[0].Open(english), bn::layout::HyphenStatus::kOk);
    EXPECT_EQ(hyphenators[1].Open(german), bn::layout::HyphenStatus::kOk);
  }
  std::vector<std::uint8_t> english = bn::test::PlainHyphenTable({"1a"}, 1, 1, {}, "en-US");
  std::vector<std::uint8_t> german = bn::test::PlainHyphenTable({"1b"}, 1, 1, {}, "de");
  std::array<Hyphenator, 2> hyphenators;
};

TEST_F(FaceSettingTest, GivesARunNoHyphenatorUntilTheChaptersAreTold) {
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

TEST_F(FaceSettingTest, GivesTheRunsOfAHeadingNoHyphenator) {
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
  // Every other kind of block has it.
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

TEST_F(FaceSettingTest, GivesEachRunTheHyphenatorOfItsLanguage) {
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

  // An English book with a passage in German, one in English of England
  // and one in French, of which there is no table.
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

  // A German book with the same passages in it, by the three-letter code.
  setting_.HyphenateIn(ChapterHyphenators(two.hyphenators, "en", "ger", tags));
  EXPECT_EQ(given(block, own), &two.hyphenators[1]);
  EXPECT_EQ(given(block, english), &two.hyphenators[0]);
}

// ---- A rule's line ----

// A rule the book shows as a line, its margin to the left 20 pixels at 20
// and its first line set in 30, which a rule has no use for.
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

TEST_F(FaceSettingTest, ARulesLineIsAQuarterOfTheBlocksWidthAcrossTheMiddleOfItsLine) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  bn::layout::RuleLine rule;
  ASSERT_TRUE(setting_.Rule(RuleShownAsALine(), 30, 0, 0, rule));
  // 380 pixels between the sides, with no indent: a quarter of them, in
  // the middle; a CSS pixel thick, which at 20 is a pixel and a quarter, so
  // one; and in the middle of the line, the odd pixel below.
  EXPECT_EQ(rule.width, 95);
  EXPECT_EQ(rule.left, 20 + 142);
  EXPECT_EQ(rule.thickness, 1);
  EXPECT_EQ(rule.top, 14);
}

TEST_F(FaceSettingTest, ARulesLineIsACssPixelThickAtTheReadersSize) {
  // A sixteenth of 20, 24 and 30, to the nearest pixel, a half going up.
  for (const auto& [size, thick] : {std::pair{20, 1}, std::pair{24, 2}, std::pair{30, 2}}) {
    ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, static_cast<std::uint16_t>(size))));
    ASSERT_EQ(setting_.Size(), size);
    bn::layout::RuleLine rule;
    ASSERT_TRUE(setting_.Rule(RuleShownAsALine(), 30, 0, 0, rule));
    EXPECT_EQ(rule.thickness, thick) << size;
    EXPECT_EQ(rule.top, (30 - thick) / 2) << size;
  }
}

TEST_F(FaceSettingTest, ARulesLineIsAsWideAsTheBookCentresIt) {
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
  // A width the book does not centre the block by is not the rule's.
  block.style.breaking = bn::epub::kBreakRuleLine;
  ASSERT_TRUE(setting_.Rule(block, 30, 0, 0, rule));
  EXPECT_EQ(rule.width, 95);
  // And one of nothing is no line.
  block.style.breaking = static_cast<std::uint16_t>(std::uint32_t{bn::epub::kBreakRuleLine} | bn::epub::kBreakCentred);
  block.style.width = Percent(0);
  EXPECT_FALSE(setting_.Rule(block, 30, 0, 0, rule));
}

TEST_F(FaceSettingTest, ARulesLineInARowOfATableIsInItsCellsColumns) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  constexpr std::uint16_t kUnit = bn::layout::FaceMeasure::kUnitsToAPixel;
  bn::layout::RuleLine rule;
  // Columns 200 wide, 150 from the left of the page's text: a quarter of
  // them, in their middle, the block's sides and indent left aside.
  ASSERT_TRUE(setting_.Rule(RuleShownAsALine(), 30, 150 * kUnit, 200 * kUnit, rule));
  EXPECT_EQ(rule.width, 50);
  EXPECT_EQ(rule.left, 150 + 75);
  EXPECT_EQ(rule.top, 14);
  // As wide as the book centres it, of the page's text, in the middle of
  // the columns, and no wider than they are.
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

TEST_F(FaceSettingTest, ARuleShownAsSpaceAndABlockThatIsNoRuleHaveNoLine) {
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

// The test image with lines for its 20 faces: the serif's at 30 its own in
// its regular and its bold, at 20 an underline and no line through, and
// the rest alike.
std::vector<std::uint8_t> ImageWithLines() {
  std::vector<bn::test::ImageLines> lines(
      20, {.underline = -2, .underlineThickness = 1, .strikeout = 5, .strikeoutThickness = 1});
  lines[0] = {.underline = -3, .underlineThickness = 2, .strikeout = 10, .strikeoutThickness = 2};
  lines[2] = {.underline = -4, .underlineThickness = 3, .strikeout = 11, .strikeoutThickness = 2};
  lines[4] = {.underline = -1, .underlineThickness = 1, .strikeout = 0, .strikeoutThickness = 0};
  return bn::test::WithLines(TestImage(), lines);
}

TEST_F(FaceSettingTest, TextHasItsLinesWhereItsFacesFontDrawsThem) {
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

  // At 20 the font says nothing of a line through: three fifths of the
  // x-height of 10, and a CSS pixel thick, which at 20 is a pixel.
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  static_cast<void>(BlockOf(block));
  const bn::draw::FaceLines small = setting_.Lines(NumberFor(block, RunOf(CssFamilyClass::kUnset)));
  EXPECT_EQ(small.underline, -1);
  EXPECT_EQ(small.underlineThickness, 1);
  EXPECT_EQ(small.strikeout, 6);
  EXPECT_EQ(small.strikeoutThickness, 1);
}

TEST_F(FaceSettingTest, TextHasLinesWorkedOutFromItsFaceWhereTheImageSaysNothingOfThem) {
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
  // A style whose face is none has none.
  FaceMeasure measure;
  const FaceSetting unchosen(fonts_, measure);
  EXPECT_EQ(unchosen.Lines(0).underlineThickness, 0);
  EXPECT_EQ(unchosen.Lines(0).strikeoutThickness, 0);
}

TEST_F(FaceSettingTest, ALineIsHeldWithinItsFacesSize) {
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

TEST_F(FaceSettingTest, ABlocksLinesBeginAtItsLeftMarginAndItsFirstAtItsIndentFromThere) {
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
  // The widths are the ones the pager is given, and where the lines begin.
  const BlockMeasures measures = BlockOf(block);
  EXPECT_EQ(measures.restWidth, place.restWidth * 4);
  EXPECT_EQ(measures.firstWidth, place.firstWidth * 4);
  EXPECT_EQ(measures.left, place.restLeft * 4);
  // A row of a table: half the reader's 20 between its columns, and none
  // narrower than twice it.
  EXPECT_EQ(measures.columnGap, 10 * 4);
  EXPECT_EQ(measures.narrowestColumn, 40 * 4);

  // A first line that hangs out begins to the left of the rest, and no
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

  // A margin less than nothing begins the lines at the edge; and lines
  // kept a tenth of the page wide begin no further right than leaves room
  // for them.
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
  // Ragged: a block the book spreads stands at the side lines start from.
  EXPECT_EQ(alignOf(Justification::kRagged, StyleAlign::kJustify, 0), LineAlign::kLeft);
  EXPECT_EQ(alignOf(Justification::kRagged, StyleAlign::kJustify, 1), LineAlign::kRight);
  EXPECT_EQ(alignOf(Justification::kRagged, StyleAlign::kStart, 0), LineAlign::kLeft);
  // As the book says.
  EXPECT_EQ(alignOf(Justification::kAsTheBook, StyleAlign::kJustify, 0), LineAlign::kJustified);
  EXPECT_EQ(alignOf(Justification::kAsTheBook, StyleAlign::kStart, 0, false), LineAlign::kLeft);
  // Justified: a block at the side lines start from, by the book's word or
  // for want of one, is spread.
  EXPECT_EQ(alignOf(Justification::kJustified, StyleAlign::kStart, 0, false), LineAlign::kJustified);
  EXPECT_EQ(alignOf(Justification::kJustified, StyleAlign::kStart, 0), LineAlign::kJustified);
  EXPECT_EQ(alignOf(Justification::kJustified, StyleAlign::kLeft, 0), LineAlign::kJustified);
  EXPECT_EQ(alignOf(Justification::kJustified, StyleAlign::kStart, 1), LineAlign::kJustified);
  EXPECT_EQ(alignOf(Justification::kJustified, StyleAlign::kJustify, 0), LineAlign::kJustified);
  // Under all three: the middle, the right and the end stay; and a heading
  // is never spread for the reader, though the book may spread one.
  for (const Justification justification :
       {Justification::kRagged, Justification::kAsTheBook, Justification::kJustified}) {
    EXPECT_EQ(alignOf(justification, StyleAlign::kCenter, 0), LineAlign::kCentre);
    EXPECT_EQ(alignOf(justification, StyleAlign::kRight, 0), LineAlign::kRight);
    EXPECT_EQ(alignOf(justification, StyleAlign::kEnd, 0), LineAlign::kRight);
    EXPECT_EQ(alignOf(justification, StyleAlign::kLeft, 1), LineAlign::kLeft);
    EXPECT_EQ(alignOf(justification, StyleAlign::kStart, 0, false, true), LineAlign::kLeft);
  }
  EXPECT_EQ(alignOf(Justification::kAsTheBook, StyleAlign::kJustify, 0, true, true), LineAlign::kJustified);
  EXPECT_STREQ(bn::layout::JustificationName(Justification::kRagged), "ragged");
  EXPECT_STREQ(bn::layout::JustificationName(Justification::kAsTheBook), "as the book says");
  EXPECT_STREQ(bn::layout::JustificationName(Justification::kJustified), "justified");
}

TEST_F(FaceSettingTest, InABlockReadFromRightToLeftTheFirstLinesIndentIsAtItsRight) {
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  SegmentBlock block;
  block.style.direction = 1;
  block.style.marginLeft = Em(64);
  block.style.indent = Em(96);
  bn::layout::BlockPlace place = setting_.PlaceOf(block);
  EXPECT_EQ(place.restLeft, 20);
  EXPECT_EQ(place.firstLeft, 20);
  EXPECT_EQ(place.firstWidth, 350);
  // One that hangs out reaches no further than the page does, at its right.
  block.style.indent = Em(-640);
  place = setting_.PlaceOf(block);
  EXPECT_EQ(place.firstWidth, 380);
  EXPECT_EQ(place.firstLeft, 20);
  // Held by itself, on top of the margin at the right as held.
  ASSERT_TRUE(setting_.Choose(Limited(FaceRole::kSerif, 20)));
  block.style.marginRight = Percent(30);
  block.style.indent = Em(96);
  place = setting_.PlaceOf(block);
  EXPECT_EQ(place.restWidth, 400 - 20 - 80);
  EXPECT_EQ(place.firstWidth, 400 - 20 - 80 - 20);
  EXPECT_EQ(place.firstLeft, 20);
}

TEST_F(FaceSettingTest, ABlocksLinesStandAsItsRecordSaysAndFromTheSideTheyStartAtWhereItSaysNothing) {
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
  // A record that does not say has nothing in its place for it: whatever
  // is there is not looked at.
  EXPECT_EQ(alignOf(StyleAlign::kCenter, 0, false), LineAlign::kLeft);
  EXPECT_EQ(alignOf(StyleAlign::kCenter, 1, false), LineAlign::kRight);
  // A number that is none is as nothing said.
  SegmentBlock block;
  block.style.has = bn::epub::kBlockAlign;
  block.style.align = 200;
  EXPECT_EQ(setting_.PlaceOf(block).align, LineAlign::kLeft);
}

TEST_F(FaceSettingTest, ALinesBaselineIsWhereTheReadersFaceAtTheBlocksStepWouldHaveItInALineThatHigh) {
  // Every face of the image has an ascent of 16 and a descent of 5.
  ASSERT_TRUE(setting_.Choose(Choices(FaceRole::kSerif, 20)));
  const SegmentBlock block;
  // A line of 30: the 9 over is half above the ascent, the odd pixel below.
  EXPECT_EQ(setting_.Baseline(block, 30), 20);
  EXPECT_EQ(setting_.Baseline(block, 21), 16);
  EXPECT_EQ(setting_.Baseline(block, 22), 16);
  EXPECT_EQ(setting_.Baseline(block, 23), 17);
  // A line lower than the face is high: the letters stand above its top by
  // half of what is lacking, the odd pixel above.
  EXPECT_EQ(setting_.Baseline(block, 18), 14);
  EXPECT_EQ(setting_.Baseline(block, 17), 14);
  EXPECT_EQ(setting_.Baseline(block, 1), 6);
  // As far down as can be said.
  EXPECT_EQ(setting_.Baseline(block, 65535), 32767);
  // With no face to read in there is no baseline to say.
  FontImage none;
  FaceMeasure measure;
  FaceSetting empty(none, measure);
  EXPECT_FALSE(empty.Choose(Choices(FaceRole::kSerif, 20)));
  EXPECT_EQ(empty.Baseline(block, 30), 0);
}

// ---- A list's marker ----

// An image with one face, a serif at 20 pixels: a space of 5 pixels, a full
// stop of 3, figures of 10, the letters of roman numerals of 7, and, if
// `bullet`, a bullet whose ink is `across` pixels square, a pixel on from
// its pen and 3 more than that up from the baseline, which goes on 2 more;
// and if `circle`, a white bullet that goes on 9. If `lent`, a fallback
// face at 20 too, with a bullet, a white bullet and a small black square,
// each 12 pixels square and going on 14.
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
                                 .spacing = bn::layout::kNoSpacingLimits}));
  }

  // A block that is the first of an item of a list, with `marker` and the
  // item's number, its margin to the left 40 pixels of a book's: 50 here.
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

  // The marker of a block, as the viewer asks: in the number of the block's
  // own face, which the run that says nothing is given.
  ListMarker MarkerOf(const SegmentBlock& block, bool expected = true) {
    BlockMeasures measures;
    setting_.MeasureBlock(block, measures);
    RunMeasures run;
    setting_.MeasureRun(block, RunStyle{}, run);
    own_ = run.style;
    ListMarker marker;
    EXPECT_EQ(setting_.Marker(block, own_, marker), expected);
    return marker;
  }

  std::vector<std::uint8_t> image_;
  FontImage fonts_;
  FaceMeasure measure_;
  FaceSetting setting_{fonts_, measure_};
  std::uint16_t own_ = 0;
};

TEST_F(MarkerTest, ANumberIsItsTextInTheBlocksOwnFaceEndingASpaceBeforeTheFirstLine) {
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

TEST_F(MarkerTest, ADiscIsTheFacesOwnBulletAsText) {
  Open(true);
  const ListMarker marker = MarkerOf(Item(StyleMarker::kDisc, 1));
  EXPECT_FALSE(marker.picture);
  EXPECT_EQ(marker.Text(), "\xE2\x80\xA2");
  EXPECT_EQ(marker.advance, 8);
  EXPECT_EQ(marker.pen, 50 - 5 - 8);
}

TEST_F(MarkerTest, ACircleIsDrawnInTheBoxOfTheFacesBullet) {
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

TEST_F(MarkerTest, ACircleIsTheFacesOwnWhereItHasOne) {
  Open(true, true);
  const ListMarker marker = MarkerOf(Item(StyleMarker::kCircle, 1));
  EXPECT_FALSE(marker.picture);
  EXPECT_EQ(marker.Text(), "\xE2\x97\xA6");
  EXPECT_EQ(marker.advance, 9);
  EXPECT_EQ(marker.pen, 50 - 5 - 9);
  // The square it has no glyph for is still drawn.
  EXPECT_TRUE(MarkerOf(Item(StyleMarker::kSquare, 1)).picture);
}

TEST_F(MarkerTest, AShapeOnlyTheFallbackHasIsDrawnAsTheFacesOwnWouldBe) {
  // The fallback has a circle and a square, twice the size of the face's
  // bullet: they are drawn in the bullet's box all the same, as they are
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

  // A face with no bullet of its own has its disc drawn by its x-height,
  // though its fallback has a bullet.
  Open(false, false, 6, true);
  const ListMarker drawn = MarkerOf(Item(StyleMarker::kDisc, 1));
  EXPECT_TRUE(drawn.picture);
  EXPECT_EQ((std::array<int, 4>{drawn.width, drawn.height, drawn.left, drawn.top}), (std::array<int, 4>{6, 6, 2, 8}));
  EXPECT_EQ(drawn.advance, 10);

  // And a face that has the circle itself has it as text, whatever its
  // fallback has.
  Open(true, true, 6, true);
  const ListMarker own = MarkerOf(Item(StyleMarker::kCircle, 1));
  EXPECT_FALSE(own.picture);
  EXPECT_EQ(own.advance, 9);
}

TEST_F(MarkerTest, ASquareIsSevenEighthsOfTheBulletsBoxInItsMiddle) {
  Open(true);
  const ListMarker marker = MarkerOf(Item(StyleMarker::kSquare, 1));
  EXPECT_TRUE(marker.picture);
  EXPECT_EQ(marker.shape, bn::draw::MarkerShape::kSquare);
  // Five of six, the pixel left over at its right and its bottom.
  EXPECT_EQ((std::array<int, 4>{marker.width, marker.height, marker.left, marker.top}),
            (std::array<int, 4>{5, 5, 1, 9}));
  EXPECT_EQ(marker.advance, 8);
}

TEST_F(MarkerTest, ASquareStandsInTheMiddleOfALargerBullet) {
  // Fourteen of sixteen, a pixel in from each side.
  Open(true, false, 16);
  const ListMarker marker = MarkerOf(Item(StyleMarker::kSquare, 1));
  EXPECT_EQ((std::array<int, 4>{marker.width, marker.height, marker.left, marker.top}),
            (std::array<int, 4>{14, 14, 2, 18}));
}

TEST_F(MarkerTest, AFaceWithNoBulletHasItsDiscDrawnByItsXHeight) {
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

TEST_F(MarkerTest, InABlockReadFromRightToLeftItBeginsASpaceAfterTheFirstLineEnds) {
  Open(true);
  const SegmentBlock block = Item(StyleMarker::kDecimal, 3, true);
  const ListMarker marker = MarkerOf(block);
  const bn::layout::BlockPlace place = setting_.PlaceOf(block);
  EXPECT_EQ(marker.pen, place.firstLeft + place.firstWidth + 5);
}

TEST_F(MarkerTest, ReachesAsFarPastThePagesTextAsItIsToldThereIsRoomAndMovesItsItemInForTheRest) {
  Open(true);
  // "12." and a space are 28 pixels, which an item the book gives no margin
  // has none of: where the page says nothing of the room beside it, the
  // marker reaches past it by all 28.
  SegmentBlock item = Item(StyleMarker::kDecimal, 12);
  item.style.marginLeft = {};
  EXPECT_EQ(MarkerOf(item).pen, -28);
  EXPECT_EQ(setting_.PlaceOf(item).firstLeft, 0);

  // With 8 pixels beside the page's text, the item's lines are moved in by
  // the other 20, and each is 20 narrower.
  ASSERT_TRUE(setting_.Choose({.kind = FaceRole::kSerif,
                               .size = 20,
                               .body = BodyClass::kSerif,
                               .pageWidth = 400,
                               .pageHeight = 600,
                               .pageMargin = 8,
                               .spacing = bn::layout::kNoSpacingLimits}));
  BlockMeasures measures;
  setting_.MeasureBlock(item, measures);
  EXPECT_EQ(measures.firstWidth, 380 * 4);
  EXPECT_EQ(measures.restWidth, 380 * 4);
  EXPECT_EQ(measures.left, 20 * 4);
  EXPECT_EQ(MarkerOf(item).pen, -8);
  bn::layout::BlockPlace place = setting_.PlaceOf(item);
  EXPECT_EQ((std::array<int, 4>{place.firstLeft, place.restLeft, place.firstWidth, place.restWidth}),
            (std::array<int, 4>{20, 20, 380, 380}));
  // Not an item whose margin leaves its marker room.
  EXPECT_EQ(MarkerOf(Item(StyleMarker::kDecimal, 12)).pen, 50 - 28);
  EXPECT_EQ(setting_.PlaceOf(Item(StyleMarker::kDecimal, 12)).firstLeft, 50);

  // Read from right to left, the marker begins a space after the first
  // line ends, and would end 20 past the 8 beside the page: the lines end
  // 20 short of the right, where they begin as they did.
  SegmentBlock fromRight = Item(StyleMarker::kDecimal, 12, true);
  fromRight.style.marginLeft = {};
  const ListMarker marker = MarkerOf(fromRight);
  place = setting_.PlaceOf(fromRight);
  EXPECT_EQ((std::array<int, 4>{place.firstLeft, place.restLeft, place.firstWidth, place.restWidth}),
            (std::array<int, 4>{0, 0, 380, 380}));
  EXPECT_EQ(marker.pen + marker.advance, 400 + 8);

  // Lines are left a tenth of the page's text: an item 50 wide is moved in
  // by 10, and its marker still reaches 10 past the room beside the page.
  SegmentBlock narrow = Item(StyleMarker::kDecimal, 12);
  narrow.style.has = static_cast<std::uint16_t>(narrow.style.has | bn::epub::kBlockMarginRight);
  narrow.style.marginLeft = {};
  narrow.style.marginRight = {.em = 0, .px = 2240, .percent = 0};
  setting_.MeasureBlock(narrow, measures);
  EXPECT_EQ(measures.restWidth, 40 * 4);
  EXPECT_EQ(MarkerOf(narrow).pen, -18);
}

TEST_F(MarkerTest, ABlockWithNoMarkerOrNoneThatIsKnownHasNone) {
  Open(true);
  SegmentBlock plain = Item(StyleMarker::kDecimal, 3);
  plain.style.has = bn::epub::kBlockSize;
  MarkerOf(plain, false);
  MarkerOf(Item(StyleMarker::kNone, 3), false);
  SegmentBlock unknown = Item(StyleMarker::kDecimal, 3);
  unknown.style.marker = 200;
  MarkerOf(unknown, false);
}

TEST_F(MarkerTest, NoMarkerWithNoSteps) {
  image_ = bn::test::FontImageBytes({MadeFace(kFallback, kRegular, 20)});
  ASSERT_EQ(fonts_.Open(image_), FontStatus::kOk);
  EXPECT_FALSE(setting_.Choose({.kind = FaceRole::kSerif,
                                .size = 20,
                                .body = BodyClass::kSerif,
                                .pageWidth = 400,
                                .pageHeight = 600,
                                .spacing = bn::layout::kNoSpacingLimits}));
  ListMarker marker;
  EXPECT_FALSE(setting_.Marker(Item(StyleMarker::kDecimal, 3), 0, marker));
}

}  // namespace
