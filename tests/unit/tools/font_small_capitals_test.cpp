#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "font/small_capitals.h"
#include "opentype_tables.h"

// These tests build the GSUB table from its description in the OpenType
// specification, without the code of ReadSmallCapitals(). Each test covers one
// rule of the format.

namespace {

using bn::font_tool::FontSubstitutes;
using bn::font_tool::ReadOldstyleFigures;
using bn::font_tool::ReadSmallCapitals;
using bn::test::Append;
using bn::test::Coverage;
using bn::test::Lookup;
using bn::test::Put16;
using bn::test::Set16;
using Bytes = bn::test::TableBytes;

// Returns a single substitution of format 1, which adds `delta` to the number
// of each glyph, modulo 65,536.
Bytes Delta(const std::vector<std::uint16_t>& glyphs, std::uint16_t delta, bool coverageAsRanges = false) {
  Bytes out;
  Put16(out, 1);
  Put16(out, 6);  // The coverage table follows directly.
  Put16(out, delta);
  Append(out, Coverage(glyphs, coverageAsRanges));
  return out;
}

// Returns a single substitution of format 2, which replaces the first glyph of
// each pair with the second.
Bytes Each(const std::vector<std::pair<std::uint16_t, std::uint16_t>>& pairs) {
  std::vector<std::uint16_t> covered;
  covered.reserve(pairs.size());
  for (const auto& [glyph, by] : pairs) {
    covered.push_back(glyph);
  }
  Bytes out;
  Put16(out, 2);
  Put16(out, 0);  // The offset of the coverage table, set below.
  Put16(out, static_cast<std::uint32_t>(pairs.size()));
  for (const auto& [glyph, by] : pairs) {
    Put16(out, by);
  }
  Set16(out, 2, static_cast<std::uint32_t>(out.size()));
  Append(out, Coverage(covered));
  return out;
}

// Returns a lookup of single substitutions.
Lookup Substituting(std::vector<Bytes> subtables, bool extension = false) {
  return {.type = 1, .flag = 0, .subtables = std::move(subtables), .extension = extension};
}

// Returns a GSUB table with one script, whose feature `feature` uses all of
// `lookups`.
Bytes SmallCapitalsBy(const std::vector<Lookup>& lookups, const char* feature = "smcp") {
  std::vector<std::uint16_t> all;
  all.reserve(lookups.size());
  for (std::size_t i = 0; i < lookups.size(); ++i) {
    all.push_back(static_cast<std::uint16_t>(i));
  }
  return bn::test::LayoutTable({{.tag = "DFLT", .features = {{.tag = feature, .lookups = all}}, .otherLanguage = {}}},
                               lookups, 7);
}

using Found = std::vector<std::uint16_t>;
// The glyphs of a, b, and c, and a glyph that no lookup covers.
const std::vector<std::uint16_t> kGlyphs = {68, 69, 70, 100};

TEST(FontSmallCapitals, ReadsASubstitutionThatAddsANumberToEachGlyph) {
  const FontSubstitutes read = ReadSmallCapitals(SmallCapitalsBy({Substituting({Delta({68, 69, 70}, 300)})}), kGlyphs);
  EXPECT_EQ(read.glyphs, (Found{368, 369, 370, 0}));
  EXPECT_EQ(read.subtablesLeftOut, 0U);
  EXPECT_FALSE(read.damaged);
  // The sum wraps around at 16 bits, so a font can write a negative number.
  EXPECT_EQ(ReadSmallCapitals(SmallCapitalsBy({Substituting({Delta({68}, 0xFFFE)})}), kGlyphs).glyphs,
            (Found{66, 0, 0, 0}));
  // A coverage table of ranges.
  EXPECT_EQ(ReadSmallCapitals(SmallCapitalsBy({Substituting({Delta({68, 69, 70}, 10, true)})}), kGlyphs).glyphs,
            (Found{78, 79, 80, 0}));
}

TEST(FontSmallCapitals, ReadsASubstitutionThatListsASubstituteForEachGlyph) {
  const FontSubstitutes read =
      ReadSmallCapitals(SmallCapitalsBy({Substituting({Each({{68, 500}, {70, 502}})})}), kGlyphs);
  EXPECT_EQ(read.glyphs, (Found{500, 0, 502, 0}));
  // The same lookup as an extension.
  EXPECT_EQ(ReadSmallCapitals(SmallCapitalsBy({Substituting({Each({{69, 501}})}, true)}), kGlyphs).glyphs,
            (Found{0, 501, 0, 0}));
}

TEST(FontSmallCapitals, PassesAGlyphThroughTheLookupsInTurnAndTheFirstSubtableOfEachThatCoversIt) {
  // The first subtable covers only a, and the second covers a and b, so a gets
  // the substitute of the first. The second lookup then replaces that
  // substitute.
  const Bytes gsub = SmallCapitalsBy(
      {Substituting({Each({{68, 500}}), Each({{68, 600}, {69, 601}})}), Substituting({Each({{500, 700}})})});
  EXPECT_EQ(ReadSmallCapitals(gsub, kGlyphs).glyphs, (Found{700, 601, 0, 0}));
  // A glyph that is its own substitute has no small capital.
  EXPECT_EQ(ReadSmallCapitals(SmallCapitalsBy({Substituting({Each({{68, 68}})})}), kGlyphs).glyphs,
            (Found{0, 0, 0, 0}));
}

TEST(FontSmallCapitals, ReadsOnlySmcpAndCountsSubtablesThatAreNotSingleSubstitutions) {
  // Another feature, and no table.
  EXPECT_EQ(ReadSmallCapitals(SmallCapitalsBy({Substituting({Delta({68}, 1)})}, "c2sc"), kGlyphs).glyphs,
            (Found{0, 0, 0, 0}));
  EXPECT_EQ(ReadSmallCapitals({}, kGlyphs).glyphs, (Found{0, 0, 0, 0}));
  // Count a subtable of another lookup type, and one of a format that does not
  // exist.
  Bytes third = Delta({68}, 1);
  Set16(third, 0, 3);
  const FontSubstitutes read =
      ReadSmallCapitals(SmallCapitalsBy({{.type = 4, .flag = 0, .subtables = {Delta({69}, 1)}, .extension = false},
                                         Substituting({third, Delta({70}, 1)})}),
                        kGlyphs);
  EXPECT_EQ(read.glyphs, (Found{0, 0, 71, 0}));
  EXPECT_EQ(read.subtablesLeftOut, 2U);
}

TEST(FontSmallCapitals, ReadsOldstyleFiguresUnderOnumAndSmallCapitalsOnlyUnderSmcp) {
  const Bytes figures = SmallCapitalsBy({Substituting({Delta({68}, 5)})}, "onum");
  EXPECT_EQ(ReadOldstyleFigures(figures, kGlyphs).glyphs, (Found{73, 0, 0, 0}));
  EXPECT_EQ(ReadSmallCapitals(figures, kGlyphs).glyphs, (Found{0, 0, 0, 0}));
  EXPECT_EQ(ReadOldstyleFigures(SmallCapitalsBy({Substituting({Delta({68}, 5)})}), kGlyphs).glyphs,
            (Found{0, 0, 0, 0}));
}

TEST(FontSmallCapitals, ReadsNothingFromOutsideATableThatIsCutShortOrHasAnyByteChanged) {
  const Bytes good =
      SmallCapitalsBy({Substituting({Each({{68, 500}, {70, 502}})}), Substituting({Delta({69}, 3)}, true)});
  const FontSubstitutes whole = ReadSmallCapitals(good, kGlyphs);
  ASSERT_EQ(whole.glyphs, (Found{500, 72, 502, 0}));
  ASSERT_FALSE(whole.damaged);
  std::size_t damaged = 0;
  for (std::size_t length = 0; length < good.size(); ++length) {
    // Copy the bytes, so that AddressSanitizer catches a read past their end.
    const Bytes cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length));
    const FontSubstitutes read = ReadSmallCapitals(cut, kGlyphs);
    damaged += read.damaged ? 1U : 0U;
    ASSERT_EQ(read.glyphs.size(), kGlyphs.size()) << length;
  }
  // Every truncated table is damaged, except those too short to have a script.
  EXPECT_GT(damaged, good.size() - 12);
  for (std::size_t at = 0; at < good.size(); ++at) {
    for (const std::uint8_t change : {std::uint8_t{0x01}, std::uint8_t{0x80}, std::uint8_t{0xFF}}) {
      Bytes spoiled = good;
      spoiled[at] ^= change;
      ASSERT_EQ(ReadSmallCapitals(spoiled, kGlyphs).glyphs.size(), kGlyphs.size()) << at;
    }
  }
}

}  // namespace
