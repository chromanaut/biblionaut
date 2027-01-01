#include "layout/hyphenator.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "dice.h"
#include "hyphen_patterns.h"
#include "made_up_patterns.h"

namespace {

using bn::layout::Hyphenator;
using bn::layout::HyphenStatus;
using bn::layout::HyphenStatusName;
using bn::test::BrokenByTable;
using bn::test::Dice;
using bn::test::MadeUpPattern;
using bn::test::MadeUpWord;
using bn::test::OtherForm;
using bn::test::PlacesByHand;
using bn::test::PlacesByTable;
using bn::test::PlainHyphenTable;
using bn::test::ShownBroken;

using Table = std::vector<std::uint8_t>;
using Patterns = std::vector<std::string>;

// TeX's English patterns that occur in Liang's example word, "hyphenation".
const Patterns kHyphenation = {"hy3ph", "he2n", "hena4", "hen5at", "1na", "n2at", "1tio", "2io", "o2n"};

// Patterns that allow a break before each of the letters a to e.
const Patterns kBeforeEach = {"1a", "1b", "1c", "1d", "1e"};

// Offsets and sizes in a table (docs/hyphenation.md, The table's format).
constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kLanguageBytes = 15;
constexpr std::size_t kListedCount = 8;
constexpr std::size_t kEdgeCount = 10;
constexpr std::size_t kListedBytes = 4;

TEST(Hyphenator, BreaksAWordWhereItsPatternsAllow) {
  const Table table = PlainHyphenTable(kHyphenation, 2, 3);
  EXPECT_EQ(BrokenByTable(table, "hyphenation"), "hy-phen-ation");
  EXPECT_EQ(BrokenByTable(table, "hyphen"), "hy-phen");
  EXPECT_EQ(BrokenByTable(table, "queue"), "queue");
  EXPECT_EQ(BrokenByTable(table, ""), "");
}

TEST(Hyphenator, WritesEachPlaceAsTheNumberOfBytesBeforeIt) {
  const Table table = PlainHyphenTable(kHyphenation, 2, 3);
  Hyphenator hyphenator;
  ASSERT_EQ(hyphenator.Open(table), HyphenStatus::kOk);
  EXPECT_EQ(PlacesByTable(hyphenator, "hyphenation"), (std::vector<std::size_t>{2, 6}));
  EXPECT_EQ(hyphenator.LeftMin(), 2);
  EXPECT_EQ(hyphenator.RightMin(), 3);
}

TEST(Hyphenator, LetsTheLargestNumberAtAPlaceDecide) {
  // a1b allows a break, and the longer a2bc forbids it.
  const Table table = PlainHyphenTable({"a1b", "a2bc", "x3y", "x4yz", "x5yzz"}, 1, 1);
  EXPECT_EQ(BrokenByTable(table, "ddabdd"), "dda-bdd");
  EXPECT_EQ(BrokenByTable(table, "ddabcd"), "ddabcd");
  // x3y allows a break, x4yz forbids it, and x5yzz allows it again.
  EXPECT_EQ(BrokenByTable(table, "dxyd"), "dx-yd");
  EXPECT_EQ(BrokenByTable(table, "dxyzd"), "dxyzd");
  EXPECT_EQ(BrokenByTable(table, "dxyzzd"), "dx-yzzd");
}

TEST(Hyphenator, MarksTheEndsOfAWord) {
  const Table table = PlainHyphenTable({".ab1", "1cd."}, 1, 1);
  EXPECT_EQ(BrokenByTable(table, "abeecd"), "ab-ee-cd");
  // Those patterns do not match in the middle of a word.
  EXPECT_EQ(BrokenByTable(table, "eabecde"), "eabecde");
  // This pattern matches only a whole word.
  const Table whole = PlainHyphenTable({".a1b1c."}, 1, 1);
  EXPECT_EQ(BrokenByTable(whole, "abc"), "a-b-c");
  EXPECT_EQ(BrokenByTable(whole, "abcd"), "abcd");
  EXPECT_EQ(BrokenByTable(whole, "dabc"), "dabc");
}

TEST(Hyphenator, LeavesTheFewestLettersTheTableRequiresOnEachSide) {
  EXPECT_EQ(BrokenByTable(PlainHyphenTable(kBeforeEach, 1, 1), "abcde"), "a-b-c-d-e");
  EXPECT_EQ(BrokenByTable(PlainHyphenTable(kBeforeEach, 2, 3), "abcde"), "ab-cde");
  EXPECT_EQ(BrokenByTable(PlainHyphenTable(kBeforeEach, 3, 1), "abcde"), "abc-d-e");
  // These words are too short for the fewest letters on both sides.
  EXPECT_EQ(BrokenByTable(PlainHyphenTable(kBeforeEach, 2, 3), "abcd"), "abcd");
  EXPECT_EQ(BrokenByTable(PlainHyphenTable(kBeforeEach, 40, 40), "abcdeabcdeabcde"), "abcdeabcdeabcde");
}

TEST(Hyphenator, TreatsUppercaseLettersAsLowercase) {
  const Table table = PlainHyphenTable(kHyphenation, 2, 3);
  EXPECT_EQ(BrokenByTable(table, "Hyphenation"), "Hy-phen-ation");
  EXPECT_EQ(BrokenByTable(table, "HYPHENATION"), "HY-PHEN-ATION");
}

TEST(Hyphenator, DividesAWordAtACharacterThatIsNotALetter) {
  const Table table = PlainHyphenTable(kBeforeEach, 1, 1);
  EXPECT_EQ(BrokenByTable(table, "abc3cde"), "a-b-c3c-d-e");
  EXPECT_EQ(BrokenByTable(table, "ab'cd"), "a-b'c-d");
  EXPECT_EQ(BrokenByTable(table, "ab--cd"), "a-b--c-d");
  EXPECT_EQ(BrokenByTable(table, "3ab"), "3a-b");
  EXPECT_EQ(BrokenByTable(table, "ab3"), "a-b3");
  EXPECT_EQ(BrokenByTable(table, "333"), "333");
  // No pattern contains z, but it is a letter, so it does not divide the word.
  EXPECT_EQ(BrokenByTable(table, "abzcd"), "a-bz-c-d");

  // Each side must have enough letters by itself.
  const Table wider = PlainHyphenTable(kBeforeEach, 2, 2);
  EXPECT_EQ(BrokenByTable(wider, "abc3abcd"), "abc3ab-cd");
}

TEST(Hyphenator, ReadsLettersOfMoreThanOneByte) {
  // The table counts an e with an acute accent, the euro sign, and an emoji as
  // letters. They have two, three, and four bytes.
  const std::vector<OtherForm> others = {{0xE9, 'e'}, {0x20AC, 'c'}, {0x1F600, 'd'}};
  const Table table = PlainHyphenTable(kBeforeEach, 1, 1, others);
  Hyphenator hyphenator;
  ASSERT_EQ(hyphenator.Open(table), HyphenStatus::kOk);

  const std::string word = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80z";
  EXPECT_EQ(PlacesByTable(hyphenator, word), (std::vector<std::size_t>{1, 3, 6}));
  EXPECT_EQ(ShownBroken(word, PlacesByTable(hyphenator, word)), "a-\xC3\xA9-\xE2\x82\xAC-\xF0\x9F\x98\x80z");
  // A multibyte character that is not a letter also divides the word.
  EXPECT_EQ(BrokenByTable(table,
                          "ab\xC3\xA8"
                          "cd"),
            "a-b\xC3\xA8"
            "c-d");
}

TEST(Hyphenator, TreatsBytesThatAreNotUtf8AsNonLetters) {
  const std::vector<OtherForm> others = {{0xE9, 'e'}};
  const Table table = PlainHyphenTable(kBeforeEach, 1, 1, others);
  Hyphenator hyphenator;
  ASSERT_EQ(hyphenator.Open(table), HyphenStatus::kOk);
  const auto places = [&](std::string_view word) { return PlacesByTable(hyphenator, word); };

  // A byte that never begins a character, and a continuation byte.
  EXPECT_EQ(places("ab\xFF"
                   "cd"),
            (std::vector<std::size_t>{1, 4}));
  EXPECT_EQ(places("ab\x80"
                   "cd"),
            (std::vector<std::size_t>{1, 4}));
  // A character that the end of the word truncates, and one that a letter
  // truncates.
  EXPECT_EQ(places("ab\xC3"), (std::vector<std::size_t>{1}));
  EXPECT_EQ(places("ab\xC3"
                   "cd"),
            (std::vector<std::size_t>{1, 4}));
  // Overlong encodings: the letter e in two bytes, and e with an acute accent
  // in three.
  EXPECT_EQ(places("ab\xC1\xA5"
                   "cd"),
            (std::vector<std::size_t>{1, 5}));
  EXPECT_EQ(places("ab\xE0\x83\xA9"
                   "cd"),
            (std::vector<std::size_t>{1, 6}));
  // Half of a surrogate pair, and a code point past the last one.
  EXPECT_EQ(places("ab\xED\xA0\x80"
                   "cd"),
            (std::vector<std::size_t>{1, 6}));
  EXPECT_EQ(places("ab\xF4\x90\x80\x80"
                   "cd"),
            (std::vector<std::size_t>{1, 7}));
}

TEST(Hyphenator, ReturnsNoPlacesInAWordOfMoreThanSixtyThreeCharacters) {
  const Table table = PlainHyphenTable(kBeforeEach, 1, 1);
  Hyphenator hyphenator;
  ASSERT_EQ(hyphenator.Open(table), HyphenStatus::kOk);
  const std::string longest(Hyphenator::kMaxLetters, 'a');
  EXPECT_EQ(PlacesByTable(hyphenator, longest).size(), Hyphenator::kMaxLetters - 1);
  EXPECT_TRUE(PlacesByTable(hyphenator, longest + "a").empty());
  EXPECT_EQ(hyphenator.LastWork(), 0U);
  // The limit counts characters, not bytes.
  std::string accented;
  for (std::size_t i = 0; i < Hyphenator::kMaxLetters; ++i) {
    accented += "\xC3\xA9";
  }
  const Table withAccent = PlainHyphenTable(kBeforeEach, 1, 1, {{0xE9, 'e'}});
  ASSERT_EQ(hyphenator.Open(withAccent), HyphenStatus::kOk);
  const std::vector<std::size_t> places = PlacesByTable(hyphenator, accented);
  ASSERT_EQ(places.size(), Hyphenator::kMaxLetters - 1);
  EXPECT_EQ(places.front(), 2U);
  EXPECT_EQ(places.back(), 124U);
}

TEST(Hyphenator, WritesTheFirstPlacesWhenThereIsRoomForFewer) {
  const Table table = PlainHyphenTable(kBeforeEach, 1, 1);
  Hyphenator hyphenator;
  ASSERT_EQ(hyphenator.Open(table), HyphenStatus::kOk);
  std::array<std::uint8_t, 2> two{};
  EXPECT_EQ(hyphenator.Find("abcde", two), 2U);
  EXPECT_EQ(two[0], 1);
  EXPECT_EQ(two[1], 2);
  EXPECT_EQ(hyphenator.Find("abcde", std::span<std::uint8_t>()), 0U);
}

TEST(Hyphenator, ReturnsNoPlacesWithoutATable) {
  Hyphenator hyphenator;
  EXPECT_EQ(hyphenator.Status(), HyphenStatus::kNotOpen);
  EXPECT_TRUE(PlacesByTable(hyphenator, "hyphenation").empty());
  EXPECT_EQ(hyphenator.MostWorkFor(10), 0U);

  // A table without patterns opens, but allows no breaks.
  const Table empty = PlainHyphenTable({}, 2, 3);
  ASSERT_EQ(hyphenator.Open(empty), HyphenStatus::kOk);
  EXPECT_TRUE(PlacesByTable(hyphenator, "hyphenation").empty());
}

TEST(Hyphenator, RejectsBytesThatAreNotATable) {
  const Table good = PlainHyphenTable(kHyphenation, 2, 3);
  Hyphenator hyphenator;
  ASSERT_EQ(hyphenator.Open(good), HyphenStatus::kOk);

  // Every shorter length, and one byte too many.
  for (std::size_t length = 0; length < good.size(); ++length) {
    ASSERT_EQ(hyphenator.Open(std::span(good).first(length)), HyphenStatus::kBadTable) << length;
    ASSERT_TRUE(PlacesByTable(hyphenator, "hyphenation").empty());
  }
  Table longer = good;
  longer.push_back(0);
  EXPECT_EQ(hyphenator.Open(longer), HyphenStatus::kBadTable);

  const auto with = [&](std::size_t at, std::uint8_t byte) {
    Table table = good;
    table[at] = byte;
    return hyphenator.Open(table);
  };
  EXPECT_EQ(with(0, 'X'), HyphenStatus::kBadTable);  // The signature is wrong.
  EXPECT_EQ(with(15, 1), HyphenStatus::kBadTable);   // The length of the language tag is wrong.
  EXPECT_EQ(with(15, 33), HyphenStatus::kBadTable);  // The language tag is over its limit.
  EXPECT_EQ(with(5, 0), HyphenStatus::kBadTable);    // No letters before a break.
  EXPECT_EQ(with(6, 0), HyphenStatus::kBadTable);    // No letters after a break.
  EXPECT_EQ(with(7, 0), HyphenStatus::kBadTable);    // The longest pattern has no letters.
  EXPECT_EQ(with(7, 66), HyphenStatus::kBadTable);   // The longest pattern is over its limit.
  EXPECT_EQ(with(14, 0), HyphenStatus::kBadTable);   // States without edges.
  // The sizes of the parts do not add up to the table's size.
  EXPECT_EQ(with(kListedCount, 51), HyphenStatus::kBadTable);
  EXPECT_EQ(with(kEdgeCount, 1), HyphenStatus::kBadTable);
  EXPECT_EQ(with(12, 1), HyphenStatus::kBadTable);
  EXPECT_EQ(with(7, 65), HyphenStatus::kOk);  // The limit for the longest pattern.

  // Invalid letter lists: out of order, a character twice, the two reserved
  // letter numbers, and a character past the last code point.
  const std::size_t listedAt = kHeaderBytes + good[kLanguageBytes];
  const std::size_t second = listedAt + kListedBytes;
  EXPECT_EQ(with(second, 0x7F), HyphenStatus::kBadTable);
  EXPECT_EQ(with(second, good[listedAt]), HyphenStatus::kBadTable);
  EXPECT_EQ(with(second + 3, 0), HyphenStatus::kBadTable);
  EXPECT_EQ(with(second + 3, 0xFF), HyphenStatus::kBadTable);
  const std::size_t last = listedAt + (51 * kListedBytes);
  EXPECT_EQ(with(last + 2, 0x11), HyphenStatus::kBadTable);
  EXPECT_EQ(with(last + 2, 0x10), HyphenStatus::kOk);

  // After a failure, no table is open.
  EXPECT_EQ(with(0, 'X'), HyphenStatus::kBadTable);
  EXPECT_EQ(hyphenator.Status(), HyphenStatus::kBadTable);
  EXPECT_TRUE(PlacesByTable(hyphenator, "hyphenation").empty());
}

TEST(Hyphenator, RejectsATableOfAnotherVersionAndReportsWhy) {
  Table table = PlainHyphenTable(kHyphenation, 2, 3);
  Hyphenator hyphenator;
  for (const std::uint8_t version : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{3}, std::uint8_t{0xFF}}) {
    table[4] = version;
    EXPECT_EQ(hyphenator.Open(table), HyphenStatus::kOtherVersion) << int{version};
    EXPECT_EQ(hyphenator.Language(), "");
    EXPECT_TRUE(PlacesByTable(hyphenator, "hyphenation").empty());
  }
  // Version 1 of the format has no language tag.
  table = PlainHyphenTable(kHyphenation, 2, 3, {}, "");
  table[4] = 1;
  EXPECT_EQ(hyphenator.Open(table), HyphenStatus::kOtherVersion);
}

TEST(Hyphenator, ReturnsTheLanguageTagWhereItLiesInTheTable) {
  Hyphenator hyphenator;
  EXPECT_EQ(hyphenator.Language(), "") << "no table open";
  const Table table = PlainHyphenTable(kHyphenation, 2, 3, {}, "de-1996");
  ASSERT_EQ(hyphenator.Open(table), HyphenStatus::kOk);
  EXPECT_EQ(hyphenator.Language(), "de-1996");
  EXPECT_EQ(static_cast<const void*>(hyphenator.Language().data()), static_cast<const void*>(table.data() + 16));
  EXPECT_EQ(BrokenByTable(table, "hyphenation"), "hy-phen-ation");

  // A table without a language, and one with a tag of the maximum length. The
  // tag may contain any bytes, because the code only compares it.
  const Table none = PlainHyphenTable(kHyphenation, 2, 3, {}, "");
  ASSERT_EQ(hyphenator.Open(none), HyphenStatus::kOk);
  EXPECT_EQ(hyphenator.Language(), "");
  std::string anyBytes(Hyphenator::kMaxLanguageBytes, '\0');
  for (std::size_t i = 0; i < anyBytes.size(); ++i) {
    anyBytes[i] = static_cast<char>(0xFF - (i * 7));
  }
  const Table longest = PlainHyphenTable(kHyphenation, 2, 3, {}, anyBytes);
  ASSERT_EQ(hyphenator.Open(longest), HyphenStatus::kOk);
  EXPECT_EQ(hyphenator.Language(), anyBytes);
  EXPECT_EQ(BrokenByTable(longest, "hyphenation"), "hy-phen-ation");
  const Table tooLong = PlainHyphenTable(kHyphenation, 2, 3, {}, anyBytes + "x");
  EXPECT_EQ(hyphenator.Open(tooLong), HyphenStatus::kBadTable);
  EXPECT_EQ(hyphenator.Language(), "") << "a rejected table leaves no language";
}

TEST(Hyphenator, RejectsALetterListLongerThanTheMostItAllows) {
  // Returns a table that contains only a letter list.
  const auto listOf = [](std::size_t entries) {
    Table table = {'B',
                   'N',
                   'H',
                   'Y',
                   2,
                   2,
                   3,
                   1,
                   static_cast<std::uint8_t>(entries & 0xFFU),
                   static_cast<std::uint8_t>(entries >> 8U),
                   0,
                   0,
                   0,
                   0,
                   1,
                   0};
    for (std::size_t i = 0; i < entries; ++i) {
      table.push_back(static_cast<std::uint8_t>(i & 0xFFU));
      table.push_back(static_cast<std::uint8_t>(i >> 8U));
      table.push_back(0);
      table.push_back(1);
    }
    return table;
  };
  Hyphenator hyphenator;
  EXPECT_EQ(hyphenator.Open(listOf(Hyphenator::kMaxListed + 1)), HyphenStatus::kBadTable);
  EXPECT_EQ(hyphenator.Open(listOf(Hyphenator::kMaxListed)), HyphenStatus::kOk);
}

TEST(Hyphenator, HasANameForEachStatus) {
  EXPECT_EQ(std::string(HyphenStatusName(HyphenStatus::kOk)), "ok");
  EXPECT_EQ(std::string(HyphenStatusName(HyphenStatus::kNotOpen)), "not open");
  EXPECT_EQ(std::string(HyphenStatusName(HyphenStatus::kBadTable)), "bad table");
  EXPECT_EQ(std::string(HyphenStatusName(HyphenStatus::kOtherVersion)), "unsupported version");
}

TEST(Hyphenator, AgreesWithLayingEveryPatternOverEveryPlace) {
  Dice dice(11);
  std::size_t placesInAll = 0;
  for (int round = 0; round < 300; ++round) {
    // A small alphabet makes patterns occur often in the words, and overlap.
    const std::uint32_t letters = dice.Between(2, 5);
    Patterns patterns;
    const std::size_t count = dice.Between(0, 60);
    patterns.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
      patterns.push_back(MadeUpPattern(dice, letters));
    }
    const auto leftMin = static_cast<std::uint8_t>(dice.Between(1, 3));
    const auto rightMin = static_cast<std::uint8_t>(dice.Between(1, 3));
    const Table table = PlainHyphenTable(patterns, leftMin, rightMin);
    Hyphenator hyphenator;
    ASSERT_EQ(hyphenator.Open(table), HyphenStatus::kOk) << "round " << round;

    for (int n = 0; n < 60; ++n) {
      const std::string word = MadeUpWord(dice, dice.Between(1, 40), letters);
      const std::vector<std::size_t> places = PlacesByTable(hyphenator, word);
      ASSERT_EQ(places, PlacesByHand(patterns, word, leftMin, rightMin)) << "round " << round << ", " << word;
      ASSERT_LE(hyphenator.LastWork(), hyphenator.MostWorkFor(word.size())) << "round " << round << ", " << word;
      placesInAll += places.size();
    }
  }
  EXPECT_GT(placesInAll, 10000U);
}

// Returns the hyphenation points of `word`, which it finds by reading `table`
// one edge at a time. `word` contains only the letters a to z, which the table
// numbers 1 to 26. Open() must accept the table.
std::vector<std::size_t> PlacesByReadingTheTable(const Table& table, std::string_view word) {
  std::vector<std::uint8_t> letters;
  for (const char letter : word) {
    letters.push_back(static_cast<std::uint8_t>(letter - 'a' + 1));
  }
  return bn::test::PlacesByReadingTable(table, letters);
}

TEST(Hyphenator, ReadsItsFirstStateAsItReadsEveryOther) {
  // Open() caches the edges of the first state. The cache must give the same
  // result as a search through those edges, also in tables that bn-hyphen would
  // not write.
  Dice dice(29);
  Patterns patterns = kHyphenation;
  for (int i = 0; i < 60; ++i) {
    patterns.push_back(MadeUpPattern(dice, 5));
  }
  const Table good = PlainHyphenTable(patterns, 1, 1);
  const std::size_t edges =
      kHeaderBytes + good[kLanguageBytes] + ((std::size_t{good[8]} | (std::size_t{good[9]} << 8U)) * kListedBytes);
  const std::size_t edgeCount = std::size_t{good[10]} | (std::size_t{good[11]} << 8U);
  // The number of edges in the first state.
  std::size_t first = 1;
  while ((good[edges + ((first - 1) * 5) + 4] & 0x80U) == 0) {
    ++first;
  }
  ASSERT_GE(first, 5U);
  ASSERT_GT(edgeCount, first + 8);

  std::vector<Table> tables = {good};
  // Two edges of the first state have the same letter.
  for (std::size_t one = 0; one < first; ++one) {
    for (std::size_t other = 0; other < first; ++other) {
      if (one != other) {
        Table spoiled = good;
        spoiled[edges + (other * 5)] = good[edges + (one * 5)];
        tables.push_back(spoiled);
      }
    }
  }
  // The header allows fewer or more edges than the first state has, with and
  // without a mark on the state's last edge.
  for (int widest = 1; widest <= 40; ++widest) {
    Table spoiled = good;
    spoiled[14] = static_cast<std::uint8_t>(widest);
    tables.push_back(spoiled);
    spoiled[edges + ((first - 1) * 5) + 4] &= 0x7FU;
    tables.push_back(spoiled);
  }
  // Damage random bytes of the edges, mostly in the first state.
  for (int round = 0; round < 3000; ++round) {
    Table spoiled = good;
    const std::uint32_t changes = dice.Between(1, 3);
    for (std::uint32_t change = 0; change < changes; ++change) {
      const std::size_t at = edges + (dice.Below(2) == 0 ? dice.Below(static_cast<std::uint32_t>(first * 5))
                                                         : dice.Below(static_cast<std::uint32_t>(edgeCount * 5)));
      spoiled[at] = dice.Below(2) == 0 ? static_cast<std::uint8_t>(dice.Below(8))
                                       : static_cast<std::uint8_t>(spoiled[at] ^ (1U << dice.Below(8)));
    }
    if (dice.Below(4) == 0) {
      spoiled[14] = static_cast<std::uint8_t>(dice.Between(1, 60));
    }
    tables.push_back(spoiled);
  }

  std::size_t placesInAll = 0;
  std::size_t otherThanTheGoodTables = 0;
  for (std::size_t which = 0; which < tables.size(); ++which) {
    Hyphenator hyphenator;
    ASSERT_EQ(hyphenator.Open(tables[which]), HyphenStatus::kOk) << "table " << which;
    Hyphenator untouched;
    ASSERT_EQ(untouched.Open(good), HyphenStatus::kOk);
    for (int n = 0; n < 30; ++n) {
      const std::string word = n == 0 ? "hyphenation" : MadeUpWord(dice, dice.Between(1, 30), 5);
      const std::vector<std::size_t> places = PlacesByTable(hyphenator, word);
      ASSERT_EQ(places, PlacesByReadingTheTable(tables[which], word)) << "table " << which << ", " << word;
      ASSERT_LE(hyphenator.LastWork(), hyphenator.MostWorkFor(word.size())) << "table " << which << ", " << word;
      placesInAll += places.size();
      otherThanTheGoodTables += places != PlacesByTable(untouched, word) ? 1 : 0;
    }
  }
  EXPECT_GT(placesInAll, 10000U);
  // The damage must change some hyphenation points, or the test proves nothing.
  EXPECT_GT(otherThanTheGoodTables, 1000U);
}

TEST(Hyphenator, KeepsNothingOfAPreviousTableWhenItOpensAnother) {
  // The first state of `manyTable` has an edge for every letter that the words
  // use. `fewTable` has only one edge, so every cached edge of `manyTable` but
  // the first would be past the end of its edges.
  Dice dice(41);
  Patterns many = kHyphenation;
  for (int i = 0; i < 80; ++i) {
    many.push_back(MadeUpPattern(dice, 5));
  }
  const Patterns few = {"1b"};
  const Table manyTable = PlainHyphenTable(many, 1, 1);
  // The vector has exactly the table's size, so AddressSanitizer reports a read
  // past its end.
  const Table fewTable = PlainHyphenTable(few, 1, 1);
  ASSERT_LT(fewTable.size(), manyTable.size());

  Hyphenator hyphenator;
  EXPECT_TRUE(hyphenator.Table().empty());
  ASSERT_EQ(hyphenator.Open(manyTable), HyphenStatus::kOk);
  EXPECT_EQ(hyphenator.Table().data(), manyTable.data());
  EXPECT_EQ(hyphenator.Table().size(), manyTable.size());
  EXPECT_EQ(PlacesByTable(hyphenator, "hyphenation"), PlacesByHand(many, "hyphenation", 1, 1));
  ASSERT_EQ(hyphenator.Open(fewTable), HyphenStatus::kOk);
  EXPECT_EQ(hyphenator.Table().data(), fewTable.data());
  EXPECT_EQ(hyphenator.Table().size(), fewTable.size());
  for (int n = 0; n < 200; ++n) {
    const std::string word = MadeUpWord(dice, dice.Between(1, 30), 5);
    ASSERT_EQ(PlacesByTable(hyphenator, word), PlacesByHand(few, word, 1, 1)) << word;
  }
  ASSERT_EQ(hyphenator.Open(manyTable), HyphenStatus::kOk);
  for (int n = 0; n < 200; ++n) {
    const std::string word = MadeUpWord(dice, dice.Between(1, 30), 5);
    ASSERT_EQ(PlacesByTable(hyphenator, word), PlacesByHand(many, word, 1, 1)) << word;
  }
  Table refused = manyTable;
  refused[0] ^= 0xFFU;
  ASSERT_EQ(hyphenator.Open(refused), HyphenStatus::kBadTable);
  EXPECT_TRUE(hyphenator.Table().empty());
  EXPECT_TRUE(PlacesByTable(hyphenator, "hyphenation").empty());
}

TEST(Hyphenator, DoesNoMoreWorkThanItsStatedBound) {
  // The most expensive input: a word of only the letter a, and a pattern for
  // each number of a's up to the longest pattern, with a number at every
  // position. The search from every start then goes as deep as it can.
  Patterns patterns;
  std::string run;
  for (std::size_t length = 1; length <= Hyphenator::kMaxDeepest; ++length) {
    run += "1a";
    patterns.push_back(run + "1");
  }
  const Table table = PlainHyphenTable(patterns, 1, 1);
  Hyphenator hyphenator;
  ASSERT_EQ(hyphenator.Open(table), HyphenStatus::kOk);

  for (const std::size_t letters : {std::size_t{1}, std::size_t{8}, Hyphenator::kMaxLetters}) {
    const std::string word(letters, 'a');
    EXPECT_EQ(PlacesByTable(hyphenator, word).size(), letters - 1);
    EXPECT_LE(hyphenator.LastWork(), hyphenator.MostWorkFor(letters)) << letters;
    if (letters < Hyphenator::kMaxLetters) {
      EXPECT_LT(hyphenator.MostWorkFor(letters), hyphenator.MostWorkFor(letters + 1));
    }
  }
  // Find() does no work for a longer word, so the bound stops growing.
  EXPECT_EQ(hyphenator.MostWorkFor(Hyphenator::kMaxLetters), hyphenator.MostWorkFor(1000));
}

TEST(Hyphenator, StaysWithinItsBoundsOnACorruptedTable) {
  // Changes each byte of a valid table in several ways.
  Dice dice(3);
  Patterns patterns = kHyphenation;
  patterns.reserve(patterns.size() + 40);
  for (int i = 0; i < 40; ++i) {
    patterns.push_back(MadeUpPattern(dice, 4));
  }
  const Table good = PlainHyphenTable(patterns, 1, 1);
  const std::vector<std::string> words = {"hyphenation", "abcdabcdabcdabcd", "a", std::string(63, 'b'), "dcbadcba"};

  std::size_t opened = 0;
  for (std::size_t at = 0; at < good.size(); ++at) {
    for (const std::uint8_t change : {std::uint8_t{0x01}, std::uint8_t{0x80}, std::uint8_t{0xFF}}) {
      // The vector has exactly the table's size, so AddressSanitizer reports a
      // read past its end.
      std::vector<std::uint8_t> spoiled = good;
      spoiled[at] ^= change;
      Hyphenator hyphenator;
      if (hyphenator.Open(spoiled) != HyphenStatus::kOk) {
        continue;
      }
      ++opened;
      for (const std::string& word : words) {
        const std::vector<std::size_t> places = PlacesByTable(hyphenator, word);
        ASSERT_LE(hyphenator.LastWork(), hyphenator.MostWorkFor(word.size())) << "byte " << at;
        ASSERT_TRUE(std::ranges::is_sorted(places)) << "byte " << at;
        for (const std::size_t place : places) {
          ASSERT_GT(place, 0U) << "byte " << at;
          ASSERT_LT(place, word.size()) << "byte " << at;
        }
      }
    }
  }
  // Many of the damaged tables must open, or the test proves little.
  EXPECT_GT(opened, good.size());
}

TEST(Hyphenator, StaysWithinItsBoundsOnATableOfArbitraryBytes) {
  // A valid header and letter list, followed by random bytes.
  Dice dice(17);
  for (int round = 0; round < 400; ++round) {
    const std::size_t listed = dice.Below(8);
    const std::size_t edges = dice.Between(1, 60);
    const std::size_t values = dice.Below(80);
    Table table = {'B',
                   'N',
                   'H',
                   'Y',
                   2,
                   static_cast<std::uint8_t>(dice.Between(1, 3)),
                   static_cast<std::uint8_t>(dice.Between(1, 3)),
                   static_cast<std::uint8_t>(dice.Between(1, 65)),
                   static_cast<std::uint8_t>(listed),
                   0,
                   static_cast<std::uint8_t>(edges),
                   0,
                   static_cast<std::uint8_t>(values),
                   0,
                   static_cast<std::uint8_t>(dice.Between(1, 255)),
                   0};
    // Up to seven characters from a, each with a random letter number.
    for (std::size_t i = 0; i < listed; ++i) {
      table.push_back(static_cast<std::uint8_t>('a' + i));
      table.push_back(0);
      table.push_back(0);
      table.push_back(static_cast<std::uint8_t>(dice.Between(1, 4)));
    }
    const std::size_t rest = (edges * 5) + values;
    for (std::size_t i = 0; i < rest; ++i) {
      // Mostly small numbers, so that many edges lead to edges that exist.
      table.push_back(static_cast<std::uint8_t>(dice.Below(3) == 0 ? dice.Below(256) : dice.Below(6)));
    }
    Hyphenator hyphenator;
    ASSERT_EQ(hyphenator.Open(table), HyphenStatus::kOk) << "round " << round;
    for (int n = 0; n < 20; ++n) {
      const std::string word = MadeUpWord(dice, dice.Between(1, 63), 8);
      const std::vector<std::size_t> places = PlacesByTable(hyphenator, word);
      ASSERT_LE(hyphenator.LastWork(), hyphenator.MostWorkFor(word.size())) << "round " << round;
      for (const std::size_t place : places) {
        ASSERT_GT(place, 0U);
        ASSERT_LT(place, word.size());
      }
    }
  }
}

}  // namespace
