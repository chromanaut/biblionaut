#include "layout/reading_choices.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <utility>

#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/css.h"
#include "layout/spacing_limits.h"

namespace {

using bn::epub::BundleTotals;
using bn::epub::CssFamilyClass;
using bn::layout::BodyClass;
using bn::layout::BodyClassOf;
using bn::layout::Justification;
using bn::layout::ReadingChoices;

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

TEST(BodyClass, IsSansOnlyWhereMoreTextIsSansThanSerifAndUnnamedTogether) {
  EXPECT_EQ(BodyClassOf(TotalsOf(0, 0, 0)), BodyClass::kSerif);
  EXPECT_EQ(BodyClassOf(TotalsOf(100, 0, 0)), BodyClass::kSerif);
  EXPECT_EQ(BodyClassOf(TotalsOf(0, 100, 0)), BodyClass::kSerif);
  EXPECT_EQ(BodyClassOf(TotalsOf(0, 0, 1)), BodyClass::kSans);
  EXPECT_EQ(BodyClassOf(TotalsOf(60, 40, 100)), BodyClass::kSerif);
  EXPECT_EQ(BodyClassOf(TotalsOf(60, 40, 101)), BodyClass::kSans);
  EXPECT_EQ(BodyClassOf(TotalsOf(0, 100, 99)), BodyClass::kSerif);
  EXPECT_EQ(BodyClassOf(TotalsOf(100, 0, 101)), BodyClass::kSans);
}

TEST(BodyClass, IsUndeterminedWhileAChapterHasNotBeenImportedAndTheRestHoldTooLittleTextToTell) {
  BundleTotals totals = TotalsOf(0, 0, 500);
  totals.notImported = 1;
  EXPECT_EQ(BodyClassOf(totals), BodyClass::kUndetermined);
  totals.notImported = 0;
  EXPECT_EQ(BodyClassOf(totals), BodyClass::kSans);
}

TEST(BodyClass, IsSettledByEnoughTextInASerifASansAndNoNamedFaceTogether) {
  using bn::layout::kBodyClassCharacters;
  // TotalsOf() adds a million characters in each of the other classes, which do
  // not affect the result.
  for (const std::uint32_t notImported : {1U, 500U}) {
    BundleTotals totals = TotalsOf(0, 0, kBodyClassCharacters - 1);
    totals.notImported = notImported;
    EXPECT_EQ(BodyClassOf(totals), BodyClass::kUndetermined);
    totals = TotalsOf(0, 0, kBodyClassCharacters);
    totals.notImported = notImported;
    EXPECT_EQ(BodyClassOf(totals), BodyClass::kSans);
    totals = TotalsOf(kBodyClassCharacters / 2, kBodyClassCharacters / 2, 0);
    totals.notImported = notImported;
    EXPECT_EQ(BodyClassOf(totals), BodyClass::kSerif);
    // A title page in the typeface of the book's headings, and then the text.
    totals = TotalsOf(0, kBodyClassCharacters - 20, 20);
    totals.notImported = notImported;
    EXPECT_EQ(BodyClassOf(totals), BodyClass::kSerif);
  }
}

TEST(BodyClass, IsSettledByAsMuchTextAsTheCallerStates) {
  BundleTotals totals = TotalsOf(10, 0, 20);
  totals.notImported = 1;
  EXPECT_EQ(BodyClassOf(totals, 31), BodyClass::kUndetermined);
  EXPECT_EQ(BodyClassOf(totals, 30), BodyClass::kSans);
  EXPECT_EQ(BodyClassOf(totals, 0), BodyClass::kSans);
  // If the caller needs no characters, a book without imported chapters has the
  // class of a book without text.
  totals = TotalsOf(0, 0, 0);
  totals.notImported = 3;
  EXPECT_EQ(BodyClassOf(totals, 0), BodyClass::kSerif);
  EXPECT_EQ(BodyClassOf(totals), BodyClass::kUndetermined);
}

TEST(BodyClass, EachHasAName) {
  EXPECT_STREQ(bn::layout::BodyClassName(BodyClass::kUndetermined), "undetermined");
  EXPECT_STREQ(bn::layout::BodyClassName(BodyClass::kSerif), "serif");
  EXPECT_STREQ(bn::layout::BodyClassName(BodyClass::kSans), "sans");
}

TEST(Justification, EachHasAName) {
  EXPECT_STREQ(bn::layout::JustificationName(Justification::kRagged), "ragged");
  EXPECT_STREQ(bn::layout::JustificationName(Justification::kAsTheBook), "as in the book");
  EXPECT_STREQ(bn::layout::JustificationName(Justification::kJustified), "justified");
}

TEST(ReadingChoices, StartFromSerifTextAsTheBookAlignsItWithTheDefaultLimits) {
  const ReadingChoices choices;
  EXPECT_EQ(choices.kind, bn::draw::FaceRole::kSerif);
  EXPECT_EQ(choices.body, BodyClass::kUndetermined);
  EXPECT_EQ(choices.justification, Justification::kAsTheBook);
  EXPECT_EQ(choices.spacing, bn::layout::SpacingLimits{});
  EXPECT_EQ(choices.pageMargin, bn::layout::kAnyMargin);
  EXPECT_EQ(choices.raggedHyphens, bn::layout::kRaggedHyphens);
  EXPECT_EQ(choices.justifiedHyphens, bn::layout::kJustifiedHyphens);
}

}  // namespace
