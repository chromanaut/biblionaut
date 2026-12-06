#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "font/small_capitals.h"
#include "opentype_tables.h"

// The reader of a font's small capitals is given tables written here, a
// number at a time from the description of their layout (the OpenType table
// GSUB), so that each thing it has to know of them is tried by itself.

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

// A single substitution of the first form: `delta` added to each glyph of
// `glyphs`, its 16 bits kept.
Bytes Delta(const std::vector<std::uint16_t>& glyphs, std::uint16_t delta, bool coverageAsRanges = false) {
  Bytes out;
  Put16(out, 1);
  Put16(out, 6);  // The coverage comes right after.
  Put16(out, delta);
  Append(out, Coverage(glyphs, coverageAsRanges));
  return out;
}

// A single substitution of the second form: each of `glyphs`, in order, put
// in place by the glyph after it.
Bytes Each(const std::vector<std::pair<std::uint16_t, std::uint16_t>>& pairs) {
  std::vector<std::uint16_t> covered;
  covered.reserve(pairs.size());
  for (const auto& [glyph, by] : pairs) {
    covered.push_back(glyph);
  }
  Bytes out;
  Put16(out, 2);
  Put16(out, 0);  // Where the coverage is: set below.
  Put16(out, static_cast<std::uint32_t>(pairs.size()));
  for (const auto& [glyph, by] : pairs) {
    Put16(out, by);
  }
  Set16(out, 2, static_cast<std::uint32_t>(out.size()));
  Append(out, Coverage(covered));
  return out;
}

// A lookup of single substitutions with these subtables.
Lookup Substituting(std::vector<Bytes> subtables, bool extension = false) {
  return {.type = 1, .flag = 0, .subtables = std::move(subtables), .extension = extension};
}

// A GSUB table whose one script has `smcp` of all of `lookups`, and
// `other` of none.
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
// Glyphs 68 to 70 for a, b and c, and 100 for what no lookup covers.
const std::vector<std::uint16_t> kGlyphs = {68, 69, 70, 100};

TEST(FontSmallCapitals, ReadsASubstitutionThatAddsANumberToEachGlyph) {
  const FontSubstitutes read = ReadSmallCapitals(SmallCapitalsBy({Substituting({Delta({68, 69, 70}, 300)})}), kGlyphs);
  EXPECT_EQ(read.glyphs, (Found{368, 369, 370, 0}));
  EXPECT_EQ(read.subtablesLeftOut, 0U);
  EXPECT_FALSE(read.damaged);
  // A number that takes a glyph past the last is taken in 16 bits, as a
  // font has it: less than nothing, written so.
  EXPECT_EQ(ReadSmallCapitals(SmallCapitalsBy({Substituting({Delta({68}, 0xFFFE)})}), kGlyphs).glyphs,
            (Found{66, 0, 0, 0}));
  // The glyphs covered written as ranges.
  EXPECT_EQ(ReadSmallCapitals(SmallCapitalsBy({Substituting({Delta({68, 69, 70}, 10, true)})}), kGlyphs).glyphs,
            (Found{78, 79, 80, 0}));
}

TEST(FontSmallCapitals, ReadsASubstitutionThatGivesAGlyphForEach) {
  const FontSubstitutes read =
      ReadSmallCapitals(SmallCapitalsBy({Substituting({Each({{68, 500}, {70, 502}})})}), kGlyphs);
  EXPECT_EQ(read.glyphs, (Found{500, 0, 502, 0}));
  // And one written as an extension.
  EXPECT_EQ(ReadSmallCapitals(SmallCapitalsBy({Substituting({Each({{69, 501}})}, true)}), kGlyphs).glyphs,
            (Found{0, 501, 0, 0}));
}

TEST(FontSmallCapitals, TakesAGlyphThroughTheLookupsInTurnAndTheFirstSubtableOfEachThatCoversIt) {
  // The first lookup's first subtable has a, its second a and b; the
  // second lookup takes what the first made of a on again.
  const Bytes gsub = SmallCapitalsBy(
      {Substituting({Each({{68, 500}}), Each({{68, 600}, {69, 601}})}), Substituting({Each({{500, 700}})})});
  EXPECT_EQ(ReadSmallCapitals(gsub, kGlyphs).glyphs, (Found{700, 601, 0, 0}));
  // A glyph put in its own place has no small capital.
  EXPECT_EQ(ReadSmallCapitals(SmallCapitalsBy({Substituting({Each({{68, 68}})})}), kGlyphs).glyphs,
            (Found{0, 0, 0, 0}));
}

TEST(FontSmallCapitals, ReadsOnlySmcpAndCountsWhatIsNotASingleSubstitution) {
  // Under another feature, nothing; nor in an empty table, or none.
  EXPECT_EQ(ReadSmallCapitals(SmallCapitalsBy({Substituting({Delta({68}, 1)})}, "c2sc"), kGlyphs).glyphs,
            (Found{0, 0, 0, 0}));
  EXPECT_EQ(ReadSmallCapitals({}, kGlyphs).glyphs, (Found{0, 0, 0, 0}));
  // A subtable of another type, or of a form there is none of, is left out
  // and counted.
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
    // In memory of its own size, so that a byte read past the cut is seen.
    const Bytes cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length));
    const FontSubstitutes read = ReadSmallCapitals(cut, kGlyphs);
    damaged += read.damaged ? 1U : 0U;
    ASSERT_EQ(read.glyphs.size(), kGlyphs.size()) << length;
  }
  // All but the shortest, which have not so much as a script, are seen to
  // be cut.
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
