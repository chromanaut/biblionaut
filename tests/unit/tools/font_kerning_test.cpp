#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <numeric>
#include <random>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "core/checksum.h"
#include "core/endian.h"
#include "draw/kerning_table.h"
#include "font/kerning.h"
#include "opentype_tables.h"

// These tests write tables for ReadKerning a number at a time, following the
// description of their layout (the OpenType tables GPOS and GDEF), so that each
// test exercises one thing that the code must know about them.

namespace {

using bn::draw::KerningTable;
using bn::font_tool::FacePair;
using bn::font_tool::FontKerning;
using bn::font_tool::KernedPair;
using bn::font_tool::KerningClasses;
using bn::font_tool::KerningIndex;
using bn::font_tool::MakeKerningClasses;
using bn::font_tool::ReadKerning;
using bn::test::Append;
using bn::test::Classes;
using bn::test::Coverage;
using bn::test::Lookup;
using bn::test::Put16;
using bn::test::Put32;
using bn::test::Script;
using bn::test::Set16;
using Bytes = bn::test::TableBytes;

// The values that a value record may hold. PutValue writes only those that the
// record's format includes.
struct Value {
  int xPlacement = 0;
  int yPlacement = 0;
  int xAdvance = 0;
  int yAdvance = 0;
};
constexpr unsigned kXPlacement = 0x0001;
constexpr unsigned kYPlacement = 0x0002;
constexpr unsigned kXAdvance = 0x0004;
constexpr unsigned kYAdvance = 0x0008;

void PutValue(Bytes& out, std::uint16_t format, const Value& value) {
  if ((format & kXPlacement) != 0) {
    Put16(out, static_cast<std::uint16_t>(value.xPlacement));
  }
  if ((format & kYPlacement) != 0) {
    Put16(out, static_cast<std::uint16_t>(value.yPlacement));
  }
  if ((format & kXAdvance) != 0) {
    Put16(out, static_cast<std::uint16_t>(value.xAdvance));
  }
  if ((format & kYAdvance) != 0) {
    Put16(out, static_cast<std::uint16_t>(value.yAdvance));
  }
}

// One pair of a list of pairs: the second glyph, and the two glyphs' values.
struct Second {
  std::uint16_t glyph = 0;
  Value first;
  Value second;
};
// One pair of a list of pairs that adjusts only the first glyph's advance.
Second After(std::uint16_t glyph, int advance) {
  return {.glyph = glyph, .first = {.xAdvance = advance}, .second = {}};
}

// A subtable of pair adjustments that is a list of pairs: for each first glyph,
// the second glyphs it pairs with.
Bytes ListOfPairs(const std::map<std::uint16_t, std::vector<Second>>& pairs, std::uint16_t format1 = kXAdvance,
                  std::uint16_t format2 = 0, bool coverageAsRanges = false) {
  std::vector<std::uint16_t> firsts;
  firsts.reserve(pairs.size());
  for (const auto& [first, seconds] : pairs) {
    firsts.push_back(first);
  }
  Bytes out;
  Put16(out, 1);
  Put16(out, 0);  // The coverage's offset, set below.
  Put16(out, format1);
  Put16(out, format2);
  Put16(out, static_cast<std::uint32_t>(pairs.size()));
  const std::size_t offsets = out.size();
  out.resize(out.size() + (2 * pairs.size()), 0);
  std::size_t number = 0;
  for (const auto& [first, seconds] : pairs) {
    Set16(out, offsets + (2 * number), static_cast<std::uint32_t>(out.size()));
    Put16(out, static_cast<std::uint32_t>(seconds.size()));
    for (const Second& second : seconds) {
      Put16(out, second.glyph);
      PutValue(out, format1, second.first);
      PutValue(out, format2, second.second);
    }
    ++number;
  }
  Set16(out, 2, static_cast<std::uint32_t>(out.size()));
  Append(out, Coverage(firsts, coverageAsRanges));
  return out;
}

// A subtable of pair adjustments that is a table of classes: the glyphs it
// covers, the classes of first glyphs and of second glyphs, and the first
// glyph's advance for each pair of a first class and a second class.
Bytes TableOfClasses(const std::vector<std::uint16_t>& covered, const std::map<std::uint16_t, std::uint16_t>& class1,
                     const std::map<std::uint16_t, std::uint16_t>& class2,
                     const std::vector<std::vector<int>>& advances, bool classesAsLists = false) {
  Bytes out;
  Put16(out, 2);
  Put16(out, 0);  // The offsets of the coverage
  Put16(out, kXAdvance);
  Put16(out, 0);
  Put16(out, 0);  // and of the two tables of classes, set below.
  Put16(out, 0);
  Put16(out, static_cast<std::uint32_t>(advances.size()));
  Put16(out, static_cast<std::uint32_t>(advances.empty() ? 0 : advances[0].size()));
  for (const std::vector<int>& row : advances) {
    for (const int advance : row) {
      Put16(out, static_cast<std::uint16_t>(advance));
    }
  }
  Set16(out, 2, static_cast<std::uint32_t>(out.size()));
  Append(out, Coverage(covered));
  Set16(out, 8, static_cast<std::uint32_t>(out.size()));
  Append(out, Classes(class1, classesAsLists));
  Set16(out, 10, static_cast<std::uint32_t>(out.size()));
  Append(out, Classes(class2, classesAsLists));
  return out;
}

// A GPOS table of `scripts` and `lookups`: its extensions are of type 9.
Bytes Gpos(const std::vector<Script>& scripts, const std::vector<Lookup>& lookups) {
  return bn::test::LayoutTable(scripts, lookups, 9);
}

// A GPOS table whose one script kerns by all of `lookups`.
Bytes KernedBy(const std::vector<Lookup>& lookups) {
  std::vector<std::uint16_t> all;
  all.reserve(lookups.size());
  for (std::size_t i = 0; i < lookups.size(); ++i) {
    all.push_back(static_cast<std::uint16_t>(i));
  }
  return Gpos({{.tag = "DFLT", .features = {{.tag = "kern", .lookups = all}}, .otherLanguage = {}}}, lookups);
}

// A GDEF table that puts glyphs in classes: 1 a base glyph, 2 a ligature,
// 3 a mark.
Bytes Gdef(const std::map<std::uint16_t, std::uint16_t>& classOf) {
  Bytes out;
  Put32(out, 0x00010000U);
  Put16(out, 12);
  Put16(out, 0);
  Put16(out, 0);
  Put16(out, 0);
  Append(out, Classes(classOf));
  return out;
}

using Pairs = std::vector<KernedPair>;
const std::vector<std::uint16_t> kGlyphs = {10, 11, 12, 13, 20, 21, 22, 30};

TEST(FontKerning, ReadsAListOfPairs) {
  const Bytes gpos = KernedBy({{.subtables = {ListOfPairs({
                                    {10, {After(20, -50), After(21, 30), After(99, -5)}},
                                    {11, {After(20, -10)}},
                                    {98, {After(20, -70)}},
                                })}}});
  const FontKerning kerning = ReadKerning(gpos, {}, kGlyphs);
  // Sorted by the first glyph and then the second, with no pair that has a
  // glyph that was not requested, in either position.
  EXPECT_EQ(kerning.pairs, (Pairs{{10, 20, -50}, {10, 21, 30}, {11, 20, -10}}));
  EXPECT_EQ(kerning.lookupsLeftOut, 0U);
  EXPECT_EQ(kerning.otherAdjustments, 0U);
  EXPECT_FALSE(kerning.damaged);

  // The same with the glyphs it covers written as ranges.
  const Bytes ranges =
      KernedBy({{.subtables = {ListOfPairs({{10, {After(20, -50)}}, {11, {After(20, -10)}}, {13, {After(21, 4)}}},
                                           kXAdvance, 0, true)}}});
  EXPECT_EQ(ReadKerning(ranges, {}, kGlyphs).pairs, (Pairs{{10, 20, -50}, {11, 20, -10}, {13, 21, 4}}));
}

TEST(FontKerning, ReadsATableOfClasses) {
  // 10 and 11 kern alike, 12 differently, and 13 is covered but in no class. As
  // second glyphs, 20 is in one class, 21 in another, and 22 in none.
  for (const bool asLists : {false, true}) {
    const Bytes gpos =
        KernedBy({{.subtables = {TableOfClasses({10, 11, 12, 13}, {{10, 1}, {11, 1}, {12, 2}}, {{20, 1}, {21, 2}},
                                                {
                                                    {0, 7, 0},     // No class, as 13 is.
                                                    {0, -40, 15},  // Class 1.
                                                    {-3, 0, -25},  // Class 2.
                                                },
                                                asLists)}}});
    const FontKerning kerning = ReadKerning(gpos, {}, kGlyphs);
    EXPECT_EQ(kerning.pairs, (Pairs{
                                 {10, 20, -40},
                                 {10, 21, 15},
                                 {11, 20, -40},
                                 {11, 21, 15},
                                 // 12 kerns with every second glyph that is in no class: itself and the rest.
                                 {12, 10, -3},
                                 {12, 11, -3},
                                 {12, 12, -3},
                                 {12, 13, -3},
                                 {12, 21, -25},
                                 {12, 22, -3},
                                 {12, 30, -3},
                                 {13, 20, 7},
                             }))
        << asLists;
    EXPECT_FALSE(kerning.damaged);
  }
}

TEST(FontKerning, TriesALookupsSubtablesInOrder) {
  const Bytes list = ListOfPairs({{10, {After(20, -50), After(21, 0)}}});
  const Bytes table =
      TableOfClasses({10, 11}, {{10, 1}, {11, 1}}, {{20, 1}, {21, 1}, {22, 2}}, {{0, 0, 0}, {0, -9, -8}});
  // The list first: a pair that it lists is kerned as the list specifies, even
  // by nothing, and a pair that it does not list passes on to the table.
  EXPECT_EQ(ReadKerning(KernedBy({{.subtables = {list, table}}}), {}, kGlyphs).pairs,
            (Pairs{{10, 20, -50}, {10, 22, -8}, {11, 20, -9}, {11, 21, -9}, {11, 22, -8}}));
  // The table first: it answers for every pair whose first glyph it covers, and
  // the code never reaches the list for those pairs.
  EXPECT_EQ(ReadKerning(KernedBy({{.subtables = {table, list}}}), {}, kGlyphs).pairs,
            (Pairs{{10, 20, -9}, {10, 21, -9}, {10, 22, -8}, {11, 20, -9}, {11, 21, -9}, {11, 22, -8}}));
  // A table that does not cover the first glyph has no value for its pairs.
  const Bytes other = TableOfClasses({11}, {{11, 1}}, {{20, 1}}, {{0, 0}, {0, -9}});
  EXPECT_EQ(ReadKerning(KernedBy({{.subtables = {other, list}}}), {}, kGlyphs).pairs,
            (Pairs{{10, 20, -50}, {11, 20, -9}}));
}

TEST(FontKerning, AddsUpTheValuesSeveralLookupsGiveForAPair) {
  const Bytes gpos = KernedBy({
      {.subtables = {ListOfPairs({{10, {After(20, -50), After(21, 12)}}})}},
      {.subtables = {ListOfPairs({{10, {After(20, -20), After(21, -12)}}, {11, {After(20, 5)}}})}},
  });
  // A pair that two lookups move by equal amounts in opposite directions is not
  // kerned.
  EXPECT_EQ(ReadKerning(gpos, {}, kGlyphs).pairs, (Pairs{{10, 20, -70}, {11, 20, 5}}));
}

TEST(FontKerning, ReadsTheKerningOfEveryScriptsDefaultLanguageAndNoOtherFeature) {
  const std::vector<Lookup> lookups = {
      {.subtables = {ListOfPairs({{10, {After(20, -1)}}})}},
      {.subtables = {ListOfPairs({{11, {After(20, -2)}}})}},
      {.subtables = {ListOfPairs({{12, {After(20, -3)}}})}},
      {.subtables = {ListOfPairs({{13, {After(20, -4)}}})}},
  };
  const Bytes gpos = Gpos(
      {
          {.tag = "DFLT",
           .features = {{.tag = "mark", .lookups = {2}}, {.tag = "kern", .lookups = {0}}},
           .otherLanguage = {}},
          {.tag = "grek", .features = {{.tag = "kern", .lookups = {1, 0}}}, .otherLanguage = {}},
          {.tag = "latn", .features = {}, .otherLanguage = {}},  // No default language.
          {.tag = "cyrl", .features = {{.tag = "kerm", .lookups = {3}}}, .otherLanguage = {}},
      },
      lookups);
  const FontKerning kerning = ReadKerning(gpos, {}, kGlyphs);
  // Lookup 0 once, though two scripts name it; lookup 1; and neither of the
  // lookups that only other features name.
  EXPECT_EQ(kerning.pairs, (Pairs{{10, 20, -1}, {11, 20, -2}}));
  EXPECT_FALSE(kerning.damaged);

  // A feature that names a lookup that does not exist gets nothing from it.
  const Bytes beyond =
      Gpos({{.tag = "DFLT", .features = {{.tag = "kern", .lookups = {0, 9}}}, .otherLanguage = {}}}, lookups);
  EXPECT_EQ(ReadKerning(beyond, {}, kGlyphs).pairs, (Pairs{{10, 20, -1}}));
}

TEST(FontKerning, ReadsOnlyTheDefaultLanguageOfAScript) {
  const std::vector<Lookup> lookups = {
      {.subtables = {ListOfPairs({{10, {After(20, -1)}}})}},
      {.subtables = {ListOfPairs({{11, {After(20, -2)}}})}},
      {.subtables = {ListOfPairs({{12, {After(20, -3)}}})}},
  };
  // One script has a default language and another language besides. The other
  // script has only the other language, so the code reads nothing from it.
  const Bytes gpos = Gpos(
      {
          {.tag = "latn",
           .features = {{.tag = "kern", .lookups = {0}}},
           .otherLanguage = {{.tag = "kern", .lookups = {1}}}},
          {.tag = "cyrl", .features = {}, .otherLanguage = {{.tag = "kern", .lookups = {2}}}},
      },
      lookups);
  const FontKerning kerning = ReadKerning(gpos, {}, kGlyphs);
  EXPECT_EQ(kerning.pairs, (Pairs{{10, 20, -1}}));
  EXPECT_FALSE(kerning.damaged);
}

TEST(FontKerning, TriesTheNextSubtableForAClassThatHasNoRowOrColumn) {
  // The table has values for two classes of first glyphs and two of second
  // glyphs (0 and 1 of each), and its tables of classes name more: 11 is in a
  // class of first glyphs that has no row, and 21 is in a class of second
  // glyphs that has no column.
  const Bytes gpos =
      KernedBy({{.subtables = {TableOfClasses({10, 11, 12}, {{10, 1}, {11, 2}, {12, 7}}, {{20, 1}, {21, 2}, {22, 9}},
                                              {{0, 0}, {0, -40}}),
                               // A later subtable may answer for them.
                               ListOfPairs({{11, {After(20, 6)}}, {10, {After(21, 7), After(20, 8)}}})}}});
  const FontKerning kerning = ReadKerning(gpos, {}, kGlyphs);
  EXPECT_EQ(kerning.pairs, (Pairs{{10, 20, -40}, {10, 21, 7}, {11, 20, 6}}));
  EXPECT_FALSE(kerning.damaged);
}

TEST(FontKerning, ReadsNoPairsForAGlyphThatAListOfPairsCoversButHasNoPairsFor) {
  // A list that covers 10 and 11 but states that only one glyph has pairs.
  Bytes list = ListOfPairs({{10, {After(20, -50)}}, {11, {After(20, -10)}}});
  ASSERT_EQ(list[8], 0);
  ASSERT_EQ(list[9], 2);
  list[9] = 1;
  const FontKerning kerning = ReadKerning(KernedBy({{.subtables = {list}}}), {}, kGlyphs);
  EXPECT_EQ(kerning.pairs, (Pairs{{10, 20, -50}}));
}

TEST(FontKerning, ReadsALookupWrittenAsAnExtension) {
  const Bytes gpos = KernedBy({{.subtables = {ListOfPairs({{10, {After(20, -50)}}}),
                                              TableOfClasses({11}, {{11, 1}}, {{21, 1}}, {{0, 0}, {0, 33}})},
                                .extension = true}});
  const FontKerning kerning = ReadKerning(gpos, {}, kGlyphs);
  EXPECT_EQ(kerning.pairs, (Pairs{{10, 20, -50}, {11, 21, 33}}));
  EXPECT_EQ(kerning.lookupsLeftOut, 0U);
}

TEST(FontKerning, LeavesOutAndCountsALookupThatIsNotAPairAdjustment) {
  // The code does not read the subtables of a lookup of another type, whatever
  // they contain.
  const Bytes gpos = KernedBy({
      {.type = 8, .subtables = {ListOfPairs({{10, {After(20, -99)}}})}},
      {.subtables = {ListOfPairs({{10, {After(21, -50)}}})}},
      {.type = 1, .subtables = {ListOfPairs({{10, {After(22, -98)}}})}, .extension = true},
  });
  const FontKerning kerning = ReadKerning(gpos, {}, kGlyphs);
  EXPECT_EQ(kerning.pairs, (Pairs{{10, 21, -50}}));
  EXPECT_EQ(kerning.lookupsLeftOut, 2U);
}

TEST(FontKerning, KernsNoPairWithAGlyphThatItsLookupSkips) {
  // 30 is a mark, 12 a ligature and 13 a base glyph.
  const Bytes gdef = Gdef({{10, 1}, {12, 2}, {13, 1}, {30, 3}});
  const std::map<std::uint16_t, std::vector<Second>> pairs = {
      {10, {After(20, -1), After(30, -2)}},
      {12, {After(20, -3)}},
      {30, {After(20, -4)}},
  };
  const auto with = [&](std::uint16_t flag) {
    return ReadKerning(KernedBy({{.flag = flag, .subtables = {ListOfPairs(pairs)}}}), gdef, kGlyphs).pairs;
  };
  EXPECT_EQ(with(0), (Pairs{{10, 20, -1}, {10, 30, -2}, {12, 20, -3}, {30, 20, -4}}));
  // Marks skipped: no pair has a mark as its first glyph or as its second.
  EXPECT_EQ(with(0x0008), (Pairs{{10, 20, -1}, {12, 20, -3}}));
  // Skipping some marks, by a set of them or by their kind, skips all of them.
  EXPECT_EQ(with(0x0010), (Pairs{{10, 20, -1}, {12, 20, -3}}));
  EXPECT_EQ(with(0x0200), (Pairs{{10, 20, -1}, {12, 20, -3}}));
  // Skipping ligatures, and skipping base glyphs.
  EXPECT_EQ(with(0x0004), (Pairs{{10, 20, -1}, {10, 30, -2}, {30, 20, -4}}));
  EXPECT_EQ(with(0x0002), (Pairs{{12, 20, -3}, {30, 20, -4}}));
  // With no GDEF, the code cannot determine which glyphs are marks.
  EXPECT_EQ(ReadKerning(KernedBy({{.flag = 0x0008, .subtables = {ListOfPairs(pairs)}}}), {}, kGlyphs).pairs,
            (Pairs{{10, 20, -1}, {10, 30, -2}, {12, 20, -3}, {30, 20, -4}}));

  // The same for a table of classes.
  const Bytes table = TableOfClasses({10, 30}, {{10, 1}, {30, 1}}, {{20, 1}, {30, 1}}, {{0, 0}, {0, -6}});
  EXPECT_EQ(ReadKerning(KernedBy({{.flag = 0, .subtables = {table}}}), gdef, kGlyphs).pairs,
            (Pairs{{10, 20, -6}, {10, 30, -6}, {30, 20, -6}, {30, 30, -6}}));
  EXPECT_EQ(ReadKerning(KernedBy({{.flag = 0x0008, .subtables = {table}}}), gdef, kGlyphs).pairs,
            (Pairs{{10, 20, -6}}));
}

TEST(FontKerning, ReadsTheFirstGlyphsAdvanceAndCountsWhatElseAPairAdjusts) {
  // A record with everything in it: the advance is the third number.
  const std::uint16_t all = kXPlacement | kYPlacement | kXAdvance | kYAdvance;
  const Bytes gpos =
      KernedBy({{.subtables = {ListOfPairs(
                     {
                         {10,
                          {
                              {.glyph = 20,
                               .first = {.xPlacement = 0, .yPlacement = 9, .xAdvance = -31, .yAdvance = 8},
                               .second = {}},
                              {.glyph = 21,
                               .first = {.xPlacement = 7, .yPlacement = 0, .xAdvance = -32, .yAdvance = 0},
                               .second = {}},
                              {.glyph = 22, .first = {.xAdvance = -33}, .second = {.xPlacement = -4}},
                          }},
                         {11, {{.glyph = 20, .first = {.xAdvance = -34}, .second = {.xAdvance = 2}}}},
                         // Moved, with its advance unchanged: no kerning here.
                         {12, {{.glyph = 20, .first = {.xPlacement = 5}, .second = {}}}},
                     },
                     all, all)}}});
  const FontKerning kerning = ReadKerning(gpos, {}, kGlyphs);
  EXPECT_EQ(kerning.pairs, (Pairs{{10, 20, -31}, {10, 21, -32}, {10, 22, -33}, {11, 20, -34}}));
  // Vertical adjustments are not counted. Horizontal placements of either glyph
  // are, and so is the second glyph's advance.
  EXPECT_EQ(kerning.otherAdjustments, 4U);

  // A record that holds a vertical placement followed by the advance.
  const Bytes two = KernedBy(
      {{.subtables = {ListOfPairs({{10, {{.glyph = 20, .first = {.yPlacement = 60, .xAdvance = -35}, .second = {}}}}},
                                  kYPlacement | kXAdvance, 0)}}});
  EXPECT_EQ(ReadKerning(two, {}, kGlyphs).pairs, (Pairs{{10, 20, -35}}));
  // And one with no advance in it at all.
  const Bytes none =
      KernedBy({{.subtables = {ListOfPairs({{10, {{.glyph = 20, .first = {.xPlacement = 60}, .second = {}}}}},
                                           kXPlacement, 0)}}});
  EXPECT_TRUE(ReadKerning(none, {}, kGlyphs).pairs.empty());
}

TEST(FontKerning, ReadsNoPairsWithoutATableOrWithoutGlyphs) {
  EXPECT_TRUE(ReadKerning({}, {}, kGlyphs).pairs.empty());
  EXPECT_FALSE(ReadKerning({}, {}, kGlyphs).damaged);
  const Bytes gpos = KernedBy({{.subtables = {ListOfPairs({{10, {After(20, -50)}}})}}});
  EXPECT_TRUE(ReadKerning(gpos, {}, {}).pairs.empty());
  // A table with no scripts, and one with no lookups for its feature.
  EXPECT_TRUE(ReadKerning(Gpos({}, {}), {}, kGlyphs).pairs.empty());
  EXPECT_TRUE(
      ReadKerning(Gpos({{.tag = "DFLT", .features = {{.tag = "kern", .lookups = {}}}, .otherLanguage = {}}}, {}), {},
                  kGlyphs)
          .pairs.empty());
}

// A table with a little of everything in it.
Bytes MixedGpos() {
  return Gpos(
      {
          {.tag = "DFLT", .features = {{.tag = "kern", .lookups = {0, 1}}}, .otherLanguage = {}},
          {.tag = "latn", .features = {{.tag = "kern", .lookups = {2}}}, .otherLanguage = {}},
      },
      {
          {.flag = 0x0008,
           .subtables = {ListOfPairs({{10, {After(20, -50), After(21, 30)}}, {11, {After(20, -10)}}}),
                         TableOfClasses({10, 11, 12}, {{10, 1}, {11, 1}, {12, 2}}, {{20, 1}, {21, 2}},
                                        {{0, 0, 0}, {0, -40, 15}, {-3, 0, -25}})}},
          {.subtables = {ListOfPairs({{12, {After(22, 8)}}}, kXPlacement | kXAdvance, kXAdvance, true)},
           .extension = true},
          {.subtables = {TableOfClasses({13}, {{13, 1}}, {{30, 1}}, {{0, 0}, {0, 21}}, true)}},
      });
}

TEST(FontKerning, ReadsNothingFromOutsideATableThatIsCutShort) {
  const Bytes good = MixedGpos();
  const Bytes gdef = Gdef({{30, 3}});
  const FontKerning whole = ReadKerning(good, gdef, kGlyphs);
  ASSERT_FALSE(whole.damaged);
  ASSERT_GT(whole.pairs.size(), 8U);
  std::size_t damaged = 0;
  for (std::size_t length = 0; length < good.size(); ++length) {
    // Copied into memory of exactly its own size, so that AddressSanitizer
    // reports any read past the cut.
    const Bytes cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length));
    const FontKerning kerning = ReadKerning(cut, gdef, kGlyphs);
    damaged += kerning.damaged ? 1U : 0U;
    // Whatever pairs the code read from the rest contain only requested glyphs.
    for (const KernedPair& pair : kerning.pairs) {
      ASSERT_TRUE(std::ranges::find(kGlyphs, pair.first) != kGlyphs.end()) << length;
      ASSERT_TRUE(std::ranges::find(kGlyphs, pair.second) != kGlyphs.end()) << length;
    }
  }
  // The code reports every cut table as damaged except the shortest, which do
  // not contain even one script.
  EXPECT_GT(damaged, good.size() - 12);
  for (std::size_t length = 0; length < gdef.size(); ++length) {
    const Bytes cut(gdef.begin(), gdef.begin() + static_cast<std::ptrdiff_t>(length));
    static_cast<void>(ReadKerning(good, cut, kGlyphs));
  }
}

TEST(FontKerning, ReadsNothingFromOutsideATableWithAnyByteChanged) {
  const Bytes good = MixedGpos();
  const Bytes gdef = Gdef({{30, 3}});
  for (std::size_t at = 0; at < good.size(); ++at) {
    for (const std::uint8_t change : {std::uint8_t{0x01}, std::uint8_t{0x80}, std::uint8_t{0xFF}}) {
      Bytes spoiled = good;
      spoiled[at] ^= change;
      const FontKerning kerning = ReadKerning(spoiled, gdef, kGlyphs);
      ASSERT_LE(kerning.pairs.size(), kGlyphs.size() * kGlyphs.size()) << at;
    }
  }
}

// ---- A font's pairs converted to a face's ----

std::vector<std::vector<std::int32_t>> AsNumbers(const std::vector<FacePair>& pairs) {
  std::vector<std::vector<std::int32_t>> numbers;
  numbers.reserve(pairs.size());
  for (const FacePair& pair : pairs) {
    numbers.push_back({static_cast<std::int32_t>(pair.first), static_cast<std::int32_t>(pair.second), pair.quarters});
  }
  return numbers;
}

TEST(FacePairs, RoundsAPairToTheNearestQuarterOfAPixelWithHalvesAwayFromZero) {
  // The face's glyphs 1 to 4 are drawn from the font's glyphs 10 to 13. At 25
  // pixels to an em of 1,000 units, a quarter of a pixel is 10 units: 14 units
  // round to one quarter, 15 to two, and 4 to none, and negative values round
  // the same way.
  const std::vector<std::uint32_t> drawnFrom = {0, 10, 11, 12, 13};
  FontKerning kerning;
  kerning.pairs = {{10, 11, 14}, {10, 12, 15}, {10, 13, 4},  {11, 10, -14}, {11, 12, -15},
                   {11, 13, -4}, {12, 10, 5},  {12, 11, -5}, {13, 13, -160}};
  using Numbers = std::vector<std::vector<std::int32_t>>;
  EXPECT_EQ(AsNumbers(bn::font_tool::FacePairsOf(kerning, drawnFrom, 25, 1000)),
            (Numbers{{1, 2, 1}, {1, 3, 2}, {2, 1, -1}, {2, 3, -2}, {3, 1, 1}, {3, 2, -1}, {4, 4, -16}}));
  // At twice the size, twice as far; and with an em of 2,000 units.
  EXPECT_EQ(AsNumbers(bn::font_tool::FacePairsOf(kerning, drawnFrom, 50, 1000))[0],
            (std::vector<std::int32_t>{1, 2, 3}));
  EXPECT_EQ(AsNumbers(bn::font_tool::FacePairsOf(kerning, drawnFrom, 25, 2000)),
            (Numbers{{1, 2, 1}, {1, 3, 1}, {2, 1, -1}, {2, 3, -1}, {4, 4, -8}}));
  // A font that does not state how many units it has to the em kerns nothing.
  EXPECT_TRUE(bn::font_tool::FacePairsOf(kerning, drawnFrom, 25, 0).empty());
}

TEST(FacePairs, KernsEveryGlyphOfAFaceThatIsDrawnFromAGlyphOfTheFont) {
  // The font draws two characters with its glyph 10 and three with its glyph
  // 11: the face's glyphs 1 and 4, and its glyphs 2, 3 and 6. The face's glyph
  // 5 is drawn from a glyph that the font kerns with nothing. Its glyph 0,
  // which it draws for a character it lacks, is the font's glyph 0.
  const std::vector<std::uint32_t> drawnFrom = {0, 10, 11, 11, 10, 12, 11};
  FontKerning kerning;
  kerning.pairs = {{0, 10, -99}, {10, 0, -99}, {10, 11, -40}, {11, 11, 20}, {13, 10, -40}, {10, 13, -40}};
  using Numbers = std::vector<std::vector<std::int32_t>>;
  EXPECT_EQ(AsNumbers(bn::font_tool::FacePairsOf(kerning, drawnFrom, 25, 1000)), (Numbers{{1, 2, -4},
                                                                                          {1, 3, -4},
                                                                                          {1, 6, -4},
                                                                                          {4, 2, -4},
                                                                                          {4, 3, -4},
                                                                                          {4, 6, -4},
                                                                                          {2, 2, 2},
                                                                                          {2, 3, 2},
                                                                                          {2, 6, 2},
                                                                                          {3, 2, 2},
                                                                                          {3, 3, 2},
                                                                                          {3, 6, 2},
                                                                                          {6, 2, 2},
                                                                                          {6, 3, 2},
                                                                                          {6, 6, 2}}));
  // These pairs make two classes of first glyphs and one of second glyphs.
  const KerningClasses classes =
      MakeKerningClasses(drawnFrom.size(), bn::font_tool::FacePairsOf(kerning, drawnFrom, 25, 1000));
  EXPECT_EQ(classes.firstOf, (std::vector<std::uint8_t>{0, 1, 2, 2, 1, 0, 2}));
  EXPECT_EQ(classes.secondOf, (std::vector<std::uint8_t>{0, 0, 1, 1, 0, 0, 1}));
  EXPECT_EQ(classes.table, (std::vector<std::int8_t>{-4, 2}));
}

// ---- Classes ----

// The amount by which `classes` kerns glyph `first` followed by glyph `second`.
int Kerned(const KerningClasses& classes, std::size_t first, std::size_t second) {
  const std::size_t row = classes.firstOf[first];
  const std::size_t column = classes.secondOf[second];
  if (row == 0 || column == 0) {
    return 0;
  }
  return classes.table[((row - 1) * classes.seconds) + (column - 1)];
}

TEST(KerningClasses, PutsGlyphsThatKernAlikeInOneClass) {
  // 1 and 2 kern alike with the glyphs that follow them, and 3 differently; 5
  // and 6 are kerned differently after them.
  const std::vector<FacePair> pairs = {{1, 5, -4}, {2, 5, -4}, {1, 6, 2}, {2, 6, 2}, {3, 5, -8}};
  const KerningClasses classes = MakeKerningClasses(8, pairs);
  ASSERT_TRUE(classes.fits);
  EXPECT_EQ(classes.pairs, 5U);
  EXPECT_EQ(classes.firsts, 2U);
  EXPECT_EQ(classes.seconds, 2U);
  // Classes are numbered from 1 in glyph order, and 0 marks a glyph that does
  // not kern.
  EXPECT_EQ(classes.firstOf, (std::vector<std::uint8_t>{0, 1, 1, 2, 0, 0, 0, 0}));
  EXPECT_EQ(classes.secondOf, (std::vector<std::uint8_t>{0, 0, 0, 0, 0, 1, 2, 0}));
  // A row for each class of first glyphs, with a value in it for each class of
  // second glyphs.
  EXPECT_EQ(classes.table, (std::vector<std::int8_t>{-4, 2, -8, 0}));
  EXPECT_EQ(classes.clipped, 0U);
}

TEST(KerningClasses, KernsEveryPairAsSpecifiedAndNoOther) {
  // Pairs generated by a rule that makes glyphs kern alike in groups, and a few
  // pairs that break the groups.
  const std::size_t glyphs = 60;
  std::map<std::pair<std::size_t, std::size_t>, int> given;
  for (std::size_t first = 1; first < 40; ++first) {
    for (std::size_t second = 20; second < glyphs; ++second) {
      const int quarters = static_cast<int>(((first % 5) * 7) + ((second % 4) * 3)) - 20;
      if ((first % 5) != 0 && (second % 4) != 1 && quarters != 0) {
        given[{first, second}] = quarters;
      }
    }
  }
  given[{7, 33}] = 99;
  given[{12, 21}] = -77;
  given.erase({3, 22});
  std::vector<FacePair> pairs;
  pairs.reserve(given.size());
  for (const auto& [pair, quarters] : given) {
    pairs.push_back({static_cast<std::uint32_t>(pair.first), static_cast<std::uint32_t>(pair.second), quarters});
  }
  const KerningClasses classes = MakeKerningClasses(glyphs, pairs);
  ASSERT_TRUE(classes.fits);
  EXPECT_EQ(classes.pairs, given.size());
  ASSERT_EQ(classes.firstOf.size(), glyphs);
  ASSERT_EQ(classes.secondOf.size(), glyphs);
  ASSERT_EQ(classes.table.size(), classes.firsts * classes.seconds);
  for (std::size_t first = 0; first < glyphs; ++first) {
    ASSERT_LE(classes.firstOf[first], classes.firsts);
    ASSERT_LE(classes.secondOf[first], classes.seconds);
    for (std::size_t second = 0; second < glyphs; ++second) {
      const auto found = given.find({first, second});
      ASSERT_EQ(Kerned(classes, first, second), found == given.end() ? 0 : found->second) << first << " " << second;
    }
  }
  // Far fewer classes than glyphs: four ways of kerning as a first glyph and
  // three as a second, plus the three glyphs of each kind that the exceptions
  // to the rule set apart from their groups.
  EXPECT_EQ(classes.firsts, 7U);
  EXPECT_EQ(classes.seconds, 6U);
}

TEST(KerningClasses, KernsADuplicatePairAsItsLastEntryAndIgnoresAPairKernedByZero) {
  const std::vector<FacePair> pairs = {{1, 2, -4}, {1, 3, 6}, {1, 2, -9}, {1, 3, 0}, {2, 2, 0}};
  const KerningClasses classes = MakeKerningClasses(4, pairs);
  ASSERT_TRUE(classes.fits);
  EXPECT_EQ(classes.pairs, 1U);
  EXPECT_EQ(classes.firsts, 1U);
  EXPECT_EQ(classes.seconds, 1U);
  EXPECT_EQ(Kerned(classes, 1, 2), -9);
  EXPECT_EQ(Kerned(classes, 1, 3), 0);
  // A glyph that the face does not have is in no pair.
  const std::vector<FacePair> beyond = {{1, 4, -4}, {4, 1, -4}, {9, 9, 3}, {1, 2, 5}};
  const KerningClasses kept = MakeKerningClasses(4, beyond);
  EXPECT_EQ(kept.pairs, 1U);
  EXPECT_EQ(Kerned(kept, 1, 2), 5);
}

TEST(KerningClasses, HasNoTableForAFaceThatDoesNotKern) {
  const KerningClasses classes = MakeKerningClasses(5, {});
  EXPECT_TRUE(classes.fits);
  EXPECT_EQ(classes.pairs, 0U);
  EXPECT_EQ(classes.firsts, 0U);
  EXPECT_EQ(classes.seconds, 0U);
  EXPECT_TRUE(classes.table.empty());
  EXPECT_EQ(classes.firstOf, (std::vector<std::uint8_t>(5, 0)));
  EXPECT_TRUE(MakeKerningClasses(0, {}).fits);
}

TEST(KerningClasses, ClampsAndCountsAPairKernedByMoreThanASignedByteHolds) {
  const std::vector<FacePair> pairs = {{1, 2, 127}, {1, 3, 128}, {2, 2, -128}, {2, 3, -129}, {3, 3, 4000}};
  const KerningClasses classes = MakeKerningClasses(4, pairs);
  ASSERT_TRUE(classes.fits);
  EXPECT_EQ(Kerned(classes, 1, 2), 127);
  EXPECT_EQ(Kerned(classes, 1, 3), 127);
  EXPECT_EQ(Kerned(classes, 2, 2), -128);
  EXPECT_EQ(Kerned(classes, 2, 3), -128);
  EXPECT_EQ(Kerned(classes, 3, 3), 127);
  EXPECT_EQ(classes.clipped, 3U);
}

TEST(KerningClasses, DoesNotFitWithMoreClassesThanAByteCounts) {
  // Each glyph kerns with the next by its own amount, so there are as many
  // classes of first glyphs as glyphs that kern.
  const auto chain = [](std::uint32_t links) {
    std::vector<FacePair> pairs;
    pairs.reserve(links);
    for (std::uint32_t first = 0; first < links; ++first) {
      pairs.push_back({first, first + 1, static_cast<std::int32_t>(first % 100) + 1});
      // And each second glyph is distinguished by the glyph that kerns with it.
    }
    return pairs;
  };
  const KerningClasses most = MakeKerningClasses(300, chain(255));
  EXPECT_TRUE(most.fits);
  EXPECT_EQ(most.firsts, 255U);
  EXPECT_EQ(most.seconds, 255U);
  EXPECT_EQ(most.table.size(), 255U * 255U);
  EXPECT_EQ(Kerned(most, 254, 255), 55);

  const KerningClasses over = MakeKerningClasses(300, chain(256));
  EXPECT_FALSE(over.fits);
  EXPECT_EQ(over.firsts, 256U);
  EXPECT_EQ(over.seconds, 256U);
  EXPECT_EQ(over.pairs, 256U);
  EXPECT_TRUE(over.table.empty());
  EXPECT_TRUE(over.firstOf.empty());
}

FontKerning SharedClasses() {
  // Glyphs 10 and 12 have the same row. Glyphs 20 and 30 have the same
  // column. Glyph 11 differs only at some sizes. Include aliases, a
  // glyph that never kerns and an adjustment wider than a signed short.
  FontKerning font;
  font.pairs = {{10, 20, -15},   {10, 30, -15},    {10, 50, 70000}, {11, 20, -14},   {11, 30, -14},
                {11, 50, 70000}, {12, 20, -15},    {12, 30, -15},   {12, 50, 70000}, {30, 11, 5},
                {30, 12, 4},     {50, 20, -70000}, {50, 30, -70000}};
  return font;
}

TEST(KerningIndex, MatchesTheFullPairListAsGlyphsArriveInADifferentOrder) {
  const auto font = SharedClasses();
  const KerningIndex index(font);
  const std::vector<std::uint32_t> glyphs = {0, 30, 11, 11, 40, 50, 12, 20, 10, 30};
  for (std::size_t count = 0; count <= glyphs.size(); ++count) {
    SCOPED_TRACE(count);
    const auto selected = std::span(glyphs).first(count);
    for (const std::uint16_t size : {std::uint16_t{6}, std::uint16_t{25}, std::uint16_t{96}}) {
      SCOPED_TRACE(size);
      const auto reference = MakeKerningClasses(count, bn::font_tool::FacePairsOf(font, selected, size, 1000));
      const auto actual = index.ClassesFor(selected, size, 1000);
      EXPECT_EQ(actual.firstOf, reference.firstOf);
      EXPECT_EQ(actual.secondOf, reference.secondOf);
      EXPECT_EQ(actual.table, reference.table);
      EXPECT_EQ(actual.pairs, reference.pairs);
      EXPECT_EQ(actual.clipped, reference.clipped);
    }
  }
  EXPECT_EQ(index.ClassesFor(glyphs, 25, 0).pairs, 0U);
  EXPECT_EQ(KerningIndex{}.ClassesFor(glyphs, 25, 1000).pairs, 0U);
}

// Compares `actual`, which a KerningTable prepared, with the classes that the
// image builder makes from the pairs of `font`.
void ExpectTheBuildersClasses(const KerningTable::Classes& actual, const FontKerning& font,
                              std::span<const std::uint32_t> glyphs, std::uint16_t size) {
  const auto expected = MakeKerningClasses(glyphs.size(), bn::font_tool::FacePairsOf(font, glyphs, size, 1000));
  EXPECT_TRUE(std::ranges::equal(actual.firstOf, expected.firstOf));
  EXPECT_TRUE(std::ranges::equal(actual.secondOf, expected.secondOf));
  EXPECT_EQ(actual.firsts, expected.firsts);
  EXPECT_EQ(actual.seconds, expected.seconds);
  ASSERT_EQ(actual.table.size(), expected.table.size());
  for (std::size_t i = 0; i < actual.table.size(); ++i) {
    EXPECT_EQ(static_cast<std::int8_t>(actual.table[i]), expected.table[i]);
  }
}

TEST(KerningTable, MatchesTheBuilderAcrossSizesIncludingAliasesRoundingAndClipping) {
  const auto font = SharedClasses();
  const std::vector<std::uint32_t> glyphs = {0, 30, 11, 11, 40, 50, 12, 20, 10, 30};
  const auto image = KerningIndex(font).Image(73, glyphs, 1000);
  KerningTable table;
  ASSERT_TRUE(table.Open(image, 73, glyphs));
  std::vector<std::uint8_t> work(KerningTable::WorkBytes(glyphs.size()));
  KerningTable::Classes result;
  for (std::uint16_t size = 1; size <= KerningTable::kLargestSize; ++size) {
    SCOPED_TRACE(size);
    ASSERT_TRUE(table.Prepare(glyphs, size, work, result));
    ExpectTheBuildersClasses(result, font, glyphs, size);
  }
  const auto before = work;
  EXPECT_FALSE(table.Prepare(glyphs, 31, std::span(work).first(work.size() - 1), result));
  EXPECT_TRUE(result.table.empty());
  EXPECT_FALSE(table.Prepare(glyphs, 0, work, result));
  EXPECT_FALSE(table.Prepare(glyphs, 97, work, result));
  EXPECT_EQ(before, work);
}

TEST(KerningTable, MatchesTheBuilderForAnySelectionOfGlyphsThatKernInGroups) {
  // Divide glyphs 1 to 120 into groups of five or six. Group 0 does not kern.
  // Groups 1 and 2, 3 and 4, and so on have the same adjustments, but each has
  // one unit more against every fifth group of the other side. That unit often
  // rounds away, so Prepare() merges groups in most selections.
  const auto rowOf = [](std::uint32_t glyph) { return glyph > 120 ? 0 : (glyph * 7) % 25; };
  const auto columnOf = [](std::uint32_t glyph) { return glyph > 120 ? 0 : (glyph * 11) % 21; };
  FontKerning font;
  for (std::uint16_t first = 1; first <= 120; ++first) {
    for (std::uint16_t second = 1; second <= 120; ++second) {
      const auto row = rowOf(first);
      const auto column = columnOf(second);
      const auto rows = (row + 1) / 2;
      const auto columns = (column + 1) / 2;
      const auto extra = (row + column) % 5 == 0 ? 1 : 0;
      const auto units = static_cast<std::int32_t>((rows * 5 + columns * 3) % 23 * 4) - 60 + extra;
      if (row != 0 && column != 0 && (rows + columns) % 3 != 0 && units != 0) {
        font.pairs.push_back({first, second, units});
      }
    }
  }
  std::vector<std::uint32_t> face(131);
  std::ranges::iota(face, 0U);
  const auto image = KerningIndex(font).Image(5, face, 1000);
  KerningTable table;
  ASSERT_TRUE(table.Open(image, 5, face));
  std::mt19937 random(7);  // NOLINT(bugprone-random-generator-seed)
  const auto below = [&random](std::size_t end) { return static_cast<std::size_t>(random()) % end; };
  std::vector<std::uint8_t> work(KerningTable::WorkBytes(KerningTable::kMostGlyphs));
  int sharedRows = 0;
  int sharedColumns = 0;
  for (int turn = 0; turn < 60; ++turn) {
    SCOPED_TRACE(turn);
    std::vector<std::uint32_t> glyphs(1 + below(KerningTable::kMostGlyphs));
    for (std::size_t i = 1; i < glyphs.size(); ++i) {
      glyphs[i] = static_cast<std::uint32_t>(below(face.size()));
    }
    const auto size = static_cast<std::uint16_t>(1 + below(KerningTable::kLargestSize));
    KerningTable::Classes result;
    ASSERT_TRUE(table.Prepare(glyphs, size, work, result));
    ExpectTheBuildersClasses(result, font, glyphs, size);
    const auto groups = [&glyphs](const auto& groupOf) {
      std::set<std::uint32_t> found;
      for (const auto glyph : glyphs) {
        found.insert(groupOf(glyph));
      }
      found.erase(0);
      return found.size();
    };
    sharedRows += groups(rowOf) > result.firsts ? 1 : 0;
    sharedColumns += groups(columnOf) > result.seconds ? 1 : 0;
  }
  // Check that Prepare() merged groups in most selections.
  EXPECT_GT(sharedRows, 30);
  EXPECT_GT(sharedColumns, 30);
}

TEST(KerningTable, UsesTheFullFacesLimitEvenWhenOnlyOnePairIsNeeded) {
  FontKerning font;
  std::vector<std::uint32_t> glyphs = {0};
  for (std::uint16_t i = 1; i <= 256; ++i) {
    glyphs.push_back(i);
    font.pairs.push_back({i, i, i == 256 ? 2 : 20});
  }
  // The last adjustment rounds to zero at 31 px. At 96 px the 256th
  // class makes the entire face lose its kerning.
  const auto image = KerningIndex(font).Image(1, glyphs, 1000);
  KerningTable table;
  ASSERT_TRUE(table.Open(image, 1, glyphs));
  std::vector<std::uint8_t> work(KerningTable::WorkBytes(64));
  KerningTable::Classes result;
  ASSERT_TRUE(table.Prepare(std::span(glyphs).first(2), 31, work, result));
  ASSERT_EQ(result.table.size(), 1U);
  EXPECT_EQ(result.table[0], 2U);
  ASSERT_TRUE(table.Prepare(std::span(glyphs).first(2), 96, work, result));
  EXPECT_TRUE(result.table.empty());
  ASSERT_TRUE(table.Prepare(std::span(glyphs).first(64), 31, work, result));
  EXPECT_EQ(result.firsts, 63U);
  EXPECT_EQ(result.table.size(), 63U * 63U);
  EXPECT_FALSE(table.Prepare(std::span(glyphs).first(65), 31, work, result));
}

TEST(KerningTable, ChecksTheFontCoverageChecksumAndRowBoundsBeforeBorrowingTheImage) {
  FontKerning font;
  font.pairs = {{10, 20, -15}, {20, 10, 8}};
  const std::vector<std::uint32_t> glyphs = {0, 10, 20};
  const auto image = KerningIndex(font).Image(17, glyphs, 1000);
  KerningTable table;
  ASSERT_TRUE(table.Open(image, 17, glyphs));
  EXPECT_FALSE(table.Open(image, 18, glyphs));
  EXPECT_FALSE(table.IsOpen());
  EXPECT_FALSE(table.Open(image, 17, std::span(glyphs).first(2)));
  for (std::size_t n = 0; n < image.size(); ++n) {
    EXPECT_FALSE(table.Open(std::span(image).first(n), 17, glyphs));
  }
  auto changed = image;
  changed[20] ^= 1U;
  EXPECT_FALSE(table.Open(changed, 17, glyphs));
  // Keep the checksum correct while damaging a glyph, class, row or column.
  for (const std::size_t offset : {36U, 38U, 44U, 46U, 52U, 56U, 60U, 64U}) {
    changed = image;
    bn::core::StoreLe16(changed, offset, 0xFFFF);
    bn::core::StoreLe32(changed, changed.size() - 4, bn::core::Crc32(std::span(changed).first(changed.size() - 4)));
    EXPECT_FALSE(table.Open(changed, 17, glyphs)) << offset;
  }
  const auto empty = KerningIndex{}.Image(17, glyphs, 1000);
  ASSERT_TRUE(table.Open(empty, 17, glyphs));
  std::vector<std::uint8_t> work(KerningTable::WorkBytes(glyphs.size()));
  KerningTable::Classes result;
  ASSERT_TRUE(table.Prepare(glyphs, 31, work, result));
  EXPECT_TRUE(result.table.empty());
  EXPECT_EQ(result.firsts, 0U);
}

TEST(KerningIndex, CountsTheClassesOfEachKindInTheFontsUnits) {
  EXPECT_TRUE(KerningIndex{}.FitsAtEverySize());
  for (const std::uint16_t classes : {std::uint16_t{255}, std::uint16_t{256}}) {
    SCOPED_TRACE(classes);
    FontKerning firsts;   // Many glyphs, each kerned by its own amount before glyph 1.
    FontKerning seconds;  // Glyph 1 before as many.
    FontKerning alike;    // As many glyphs that all kern alike with glyphs 1 and 2.
    for (std::uint16_t i = 0; i < classes; ++i) {
      const auto glyph = static_cast<std::uint16_t>(i + 10);
      firsts.pairs.push_back({.first = glyph, .second = 1, .units = i + 1});
      seconds.pairs.push_back({.first = 1, .second = glyph, .units = i + 1});
      alike.pairs.push_back({.first = glyph, .second = 1, .units = -40});
      alike.pairs.push_back({.first = glyph, .second = 2, .units = -20});
    }
    EXPECT_EQ(KerningIndex(firsts).FitsAtEverySize(), classes == 255);
    EXPECT_EQ(KerningIndex(seconds).FitsAtEverySize(), classes == 255);
    EXPECT_TRUE(KerningIndex(alike).FitsAtEverySize());
  }
}

}  // namespace
