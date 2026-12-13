#include "epub/quote_marks.h"

#include <gtest/gtest.h>

#include <string>

namespace {

using bn::epub::QuoteMarks;
using bn::epub::QuoteMarksOf;

constexpr QuoteMarks kEnglish = {
    .open = u'\u201C', .close = u'\u201D', .innerOpen = u'\u2018', .innerClose = u'\u2019'};

TEST(QuoteMarks, ReturnsTheMarksOfTheLanguageThatATagsFirstSubtagNames) {
  const QuoteMarks german = {.open = u'\u201E', .close = u'\u201C', .innerOpen = u'\u201A', .innerClose = u'\u2018'};
  const QuoteMarks french = {.open = u'\u00AB', .close = u'\u00BB', .innerOpen = u'\u00AB', .innerClose = u'\u00BB'};
  const QuoteMarks japanese = {.open = u'\u300C', .close = u'\u300D', .innerOpen = u'\u300E', .innerClose = u'\u300F'};
  EXPECT_EQ(QuoteMarksOf("de"), german);
  EXPECT_EQ(QuoteMarksOf("de-CH"), german);
  EXPECT_EQ(QuoteMarksOf("DE_at"), german);
  EXPECT_EQ(QuoteMarksOf("fr"), french);
  EXPECT_EQ(QuoteMarksOf("Fr-BE"), french);
  EXPECT_EQ(QuoteMarksOf("ja"), japanese);
  EXPECT_EQ(QuoteMarksOf("en"), kEnglish);
  EXPECT_EQ(QuoteMarksOf("en-GB"), kEnglish);
  // Norwegian's two written forms (`nb` and `nn`) have the marks of Norwegian,
  // which CLDR names as their parent; and a language with a code of three
  // letters.
  const QuoteMarks norwegian = {.open = u'\u00AB', .close = u'\u00BB', .innerOpen = u'\u2018', .innerClose = u'\u2019'};
  EXPECT_EQ(QuoteMarksOf("nb"), norwegian);
  EXPECT_EQ(QuoteMarksOf("nn-NO"), norwegian);
  EXPECT_EQ(QuoteMarksOf("no"), norwegian);
  EXPECT_EQ(QuoteMarksOf("ast"),
            (QuoteMarks{.open = u'\u00AB', .close = u'\u00BB', .innerOpen = u'\u201C', .innerClose = u'\u201D'}));
}

TEST(QuoteMarks, ReturnsTheMarksThatATagsScriptOrRegionGivesItsLanguage) {
  // Chinese in its traditional script, named or likely in the tag's region;
  // and in its simplified script, named or likely, and with neither.
  const QuoteMarks traditional = {
      .open = u'\u300C', .close = u'\u300D', .innerOpen = u'\u300E', .innerClose = u'\u300F'};
  for (const char* tag : {"zh-Hant", "zh-TW", "zh_hk", "ZH-MO", "zh-US", "zh-Hant-CN", "zh-yue-HK", "zh-Hant-x-cn"}) {
    EXPECT_EQ(QuoteMarksOf(tag), traditional) << tag;
  }
  for (const char* tag : {"zh", "zh-CN", "zh-SG", "zh-Hans-TW", "zh-x-tw", "zh-419"}) {
    EXPECT_EQ(QuoteMarksOf(tag), kEnglish) << tag;
  }

  // Portuguese in Portugal and the regions that take its marks; and in Brazil
  // and elsewhere, which have English's.
  const QuoteMarks portugal = {.open = u'\u00AB', .close = u'\u00BB', .innerOpen = u'\u201C', .innerClose = u'\u201D'};
  for (const char* tag : {"pt-PT", "pt_AO", "PT-mz", "pt-Latn-PT"}) {
    EXPECT_EQ(QuoteMarksOf(tag), portugal) << tag;
  }
  for (const char* tag : {"pt", "pt-BR", "pt-US", "pt-x-pt"}) {
    EXPECT_EQ(QuoteMarksOf(tag), kEnglish) << tag;
  }

  // French in Canada and in Switzerland, whose inner pairs differ from
  // France's.
  EXPECT_EQ(QuoteMarksOf("fr-CA"),
            (QuoteMarks{.open = u'\u00AB', .close = u'\u00BB', .innerOpen = u'\u201D', .innerClose = u'\u201C'}));
  EXPECT_EQ(QuoteMarksOf("fr_ch"),
            (QuoteMarks{.open = u'\u00AB', .close = u'\u00BB', .innerOpen = u'\u2039', .innerClose = u'\u203A'}));

  // The same region gives other languages nothing of their own.
  EXPECT_EQ(QuoteMarksOf("de-CH").open, u'\u201E');
  EXPECT_EQ(QuoteMarksOf("en-CA"), kEnglish);
}

TEST(QuoteMarks, ReturnsEnglishsMarksForATagThatNamesNoLanguageWithMarksOfItsOwn) {
  for (const char* tag :
       {"", "x", "xx", "zzz", "abcd", "d", "-de", "d-e", "de1", "1de", "\xC3\xA9n", "en-", "q\x7F", "da\x80"}) {
    EXPECT_EQ(QuoteMarksOf(tag), kEnglish) << tag;
  }
  // A subtag that is not a language's: a script, or a region.
  EXPECT_EQ(QuoteMarksOf("Latn-DE"), kEnglish);
}

TEST(QuoteMarks, HasEveryLanguageWhoseMarksDifferFromEnglishs) { EXPECT_EQ(bn::epub::QuoteMarkLanguages(), 103U); }

}  // namespace
