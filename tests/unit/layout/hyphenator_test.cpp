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

#include "hyphen_patterns.h"

namespace {

using bn::layout::Hyphenator;
using bn::layout::HyphenStatus;
using bn::layout::HyphenStatusName;
using bn::test::BrokenByTable;
using bn::test::OtherForm;
using bn::test::PlacesByHand;
using bn::test::PlacesByTable;
using bn::test::PlainHyphenTable;
using bn::test::ShownBroken;

using Table = std::vector<std::uint8_t>;
using Patterns = std::vector<std::string>;

// The patterns of TeX's English set that occur in Liang's own example word.
const Patterns kHyphenation = {"hy3ph", "he2n", "hena4", "hen5at", "1na", "n2at", "1tio", "2io", "o2n"};

// A break before every letter there is a pattern for.
const Patterns kBeforeEach = {"1a", "1b", "1c", "1d", "1e"};

// The positions and sizes of a table's parts, as the header describes them.
constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kLanguageBytes = 15;
constexpr std::size_t kListedCount = 8;
constexpr std::size_t kEdgeCount = 10;
constexpr std::size_t kListedBytes = 4;

// A generator that produces the same numbers on every machine, which the
// standard library's distributions do not promise.
class Dice {
 public:
  explicit Dice(std::uint32_t seed) : state_(seed) {}

  // A number from 0 up to, and not including, `below`.
  std::uint32_t Below(std::uint32_t below) {
    state_ = (state_ * 1664525U) + 1013904223U;
    return (state_ >> 8U) % below;
  }
  std::uint32_t Between(std::uint32_t low, std::uint32_t high) { return low + Below(high - low + 1); }

 private:
  std::uint32_t state_;
};

// A word of `length` letters from the first `letters` of the alphabet.
std::string MadeUpWord(Dice& dice, std::size_t length, std::uint32_t letters) {
  std::string word;
  for (std::size_t i = 0; i < length; ++i) {
    word += static_cast<char>('a' + dice.Below(letters));
  }
  return word;
}

// A pattern of up to six of those letters, with a number at some positions, and
// sometimes a word's end at either end of it.
std::string MadeUpPattern(Dice& dice, std::uint32_t letters) {
  std::string pattern;
  if (dice.Below(6) == 0) {
    pattern += '.';
  }
  const std::size_t length = dice.Between(1, 6);
  for (std::size_t i = 0; i <= length; ++i) {
    if (dice.Below(3) == 0) {
      pattern += static_cast<char>('0' + dice.Below(10));
    }
    if (i < length) {
      pattern += static_cast<char>('a' + dice.Below(letters));
    }
  }
  if (dice.Below(6) == 0) {
    pattern += '.';
  }
  return pattern;
}

TEST(Hyphenator, BreaksAWordWhereItsPatternsAllow) {
  const Table table = PlainHyphenTable(kHyphenation, 2, 3);
  EXPECT_EQ(BrokenByTable(table, "hyphenation"), "hy-phen-ation");
  // The same patterns say nothing of these.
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
  // One pattern allows a break between a and b, and a longer one, which has
  // a c after them, forbids it again.
  const Table table = PlainHyphenTable({"a1b", "a2bc", "x3y", "x4yz", "x5yzz"}, 1, 1);
  EXPECT_EQ(BrokenByTable(table, "ddabdd"), "dda-bdd");
  EXPECT_EQ(BrokenByTable(table, "ddabcd"), "ddabcd");
  // And a longer one still allows it.
  EXPECT_EQ(BrokenByTable(table, "dxyd"), "dx-yd");
  EXPECT_EQ(BrokenByTable(table, "dxyzd"), "dxyzd");
  EXPECT_EQ(BrokenByTable(table, "dxyzzd"), "dx-yzzd");
}

TEST(Hyphenator, MarksTheEndsOfAWord) {
  const Table table = PlainHyphenTable({".ab1", "1cd."}, 1, 1);
  EXPECT_EQ(BrokenByTable(table, "abeecd"), "ab-ee-cd");
  // The same letters in the middle of a word do not match those patterns.
  EXPECT_EQ(BrokenByTable(table, "eabecde"), "eabecde");
  // A pattern that is a whole word.
  const Table whole = PlainHyphenTable({".a1b1c."}, 1, 1);
  EXPECT_EQ(BrokenByTable(whole, "abc"), "a-b-c");
  EXPECT_EQ(BrokenByTable(whole, "abcd"), "abcd");
  EXPECT_EQ(BrokenByTable(whole, "dabc"), "dabc");
}

TEST(Hyphenator, LeavesTheFewestLettersTheTableRequiresOnEachSide) {
  EXPECT_EQ(BrokenByTable(PlainHyphenTable(kBeforeEach, 1, 1), "abcde"), "a-b-c-d-e");
  EXPECT_EQ(BrokenByTable(PlainHyphenTable(kBeforeEach, 2, 3), "abcde"), "ab-cde");
  EXPECT_EQ(BrokenByTable(PlainHyphenTable(kBeforeEach, 3, 1), "abcde"), "abc-d-e");
  // A word with too few letters for both sides has no place at all.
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
  // The hyphenator treats each side as a word of its own, and puts no break
  // next to the character between them.
  EXPECT_EQ(BrokenByTable(table, "abc3cde"), "a-b-c3c-d-e");
  EXPECT_EQ(BrokenByTable(table, "ab'cd"), "a-b'c-d");
  EXPECT_EQ(BrokenByTable(table, "ab--cd"), "a-b--c-d");
  EXPECT_EQ(BrokenByTable(table, "3ab"), "3a-b");
  EXPECT_EQ(BrokenByTable(table, "ab3"), "a-b3");
  EXPECT_EQ(BrokenByTable(table, "333"), "333");
  // A letter that no pattern names is still a letter of the word.
  EXPECT_EQ(BrokenByTable(table, "abzcd"), "a-bz-c-d");

  // Each side must have enough letters by itself.
  const Table wider = PlainHyphenTable(kBeforeEach, 2, 2);
  EXPECT_EQ(BrokenByTable(wider, "abc3abcd"), "abc3ab-cd");
}

TEST(Hyphenator, ReadsLettersOfMoreThanOneByte) {
  // Here e with an acute accent, the euro sign and a face stand for letters, of
  // two, three and four bytes.
  const std::vector<OtherForm> others = {{0xE9, 'e'}, {0x20AC, 'c'}, {0x1F600, 'd'}};
  const Table table = PlainHyphenTable(kBeforeEach, 1, 1, others);
  Hyphenator hyphenator;
  ASSERT_EQ(hyphenator.Open(table), HyphenStatus::kOk);

  const std::string word = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80z";
  EXPECT_EQ(PlacesByTable(hyphenator, word), (std::vector<std::size_t>{1, 3, 6}));
  EXPECT_EQ(ShownBroken(word, PlacesByTable(hyphenator, word)), "a-\xC3\xA9-\xE2\x82\xAC-\xF0\x9F\x98\x80z");
  // A multibyte character that is not a letter divides the word like any other.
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
  // A character truncated by the end of the word, and one truncated by a
  // letter.
  EXPECT_EQ(places("ab\xC3"), (std::vector<std::size_t>{1}));
  EXPECT_EQ(places("ab\xC3"
                   "cd"),
            (std::vector<std::size_t>{1, 4}));
  // The letter e in an overlong two-byte form, and e with an acute accent in an
  // overlong three-byte form: neither counts as that letter.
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
  // The limit counts characters, not bytes: here sixty-three characters of two
  // bytes each.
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

  // A table with no patterns in it opens, and breaks nothing.
  const Table empty = PlainHyphenTable({}, 2, 3);
  ASSERT_EQ(hyphenator.Open(empty), HyphenStatus::kOk);
  EXPECT_TRUE(PlacesByTable(hyphenator, "hyphenation").empty());
}

TEST(Hyphenator, RejectsBytesThatAreNotATable) {
  const Table good = PlainHyphenTable(kHyphenation, 2, 3);
  Hyphenator hyphenator;
  ASSERT_EQ(hyphenator.Open(good), HyphenStatus::kOk);

  // Truncated anywhere, or with one byte too many.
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
  EXPECT_EQ(with(0, 'X'), HyphenStatus::kBadTable);            // Not its four letters.
  EXPECT_EQ(with(15, 1), HyphenStatus::kBadTable);             // A language tag with the wrong length,
  EXPECT_EQ(with(15, 33), HyphenStatus::kBadTable);            // or longer than the limit.
  EXPECT_EQ(with(5, 0), HyphenStatus::kBadTable);              // No letter before a break,
  EXPECT_EQ(with(6, 0), HyphenStatus::kBadTable);              // or none after.
  EXPECT_EQ(with(7, 0), HyphenStatus::kBadTable);              // Patterns of no letters,
  EXPECT_EQ(with(7, 66), HyphenStatus::kBadTable);             // or of more than a word can have.
  EXPECT_EQ(with(14, 0), HyphenStatus::kBadTable);             // States with no edges.
  EXPECT_EQ(with(kListedCount, 51), HyphenStatus::kBadTable);  // Counts that do not add up to its size.
  EXPECT_EQ(with(kEdgeCount, 1), HyphenStatus::kBadTable);
  EXPECT_EQ(with(12, 1), HyphenStatus::kBadTable);
  EXPECT_EQ(with(7, 65), HyphenStatus::kOk);  // The longest a pattern may be.

  // A letter list that is out of order, lists a character twice, names the end
  // of a word or no letter, or lists a character past the last code point.
  const std::size_t listedAt = kHeaderBytes + good[kLanguageBytes];
  const std::size_t second = listedAt + kListedBytes;
  EXPECT_EQ(with(second, 0x7F), HyphenStatus::kBadTable);
  EXPECT_EQ(with(second, good[listedAt]), HyphenStatus::kBadTable);
  EXPECT_EQ(with(second + 3, 0), HyphenStatus::kBadTable);
  EXPECT_EQ(with(second + 3, 0xFF), HyphenStatus::kBadTable);
  const std::size_t last = listedAt + (51 * kListedBytes);
  EXPECT_EQ(with(last + 2, 0x11), HyphenStatus::kBadTable);
  EXPECT_EQ(with(last + 2, 0x10), HyphenStatus::kOk);

  // A table that was rejected leaves no table open.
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
  // A table in the first version's layout, which has no language tag.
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

  // A table that names no language, and one whose tag has the most bytes
  // allowed, of any values: the hyphenator only ever compares a tag.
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
  // A table that holds only a letter list: first with one entry more than the
  // most allowed, and then with the most.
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
    // Few letters, so that patterns occur often in the words and overlap each
    // other.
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

// Returns the places where `table` allows `word` to be broken, found by reading
// the table one edge at a time. `word` holds only lowercase letters, which are
// the letters 1 to 26, and the table is one that opens.
std::vector<std::size_t> PlacesByReadingTheTable(const Table& table, std::string_view word) {
  std::vector<std::uint8_t> letters;
  for (const char letter : word) {
    letters.push_back(static_cast<std::uint8_t>(letter - 'a' + 1));
  }
  return bn::test::PlacesByReadingTable(table, letters);
}

TEST(Hyphenator, ReadsItsFirstStateAsItReadsEveryOther) {
  // Every start in a word begins at the first state, which is why Open() caches
  // what that state holds. The cache must produce the same result as walking
  // the state's edges, in a table whose first state is not what bn-hyphen would
  // write as much as in one whose first state is. The tables have two edges on
  // one letter, no edge marked last, or more edges than the table states a
  // state has, or bytes changed anywhere among the edges.
  Dice dice(29);
  Patterns patterns = kHyphenation;
  for (int i = 0; i < 60; ++i) {
    patterns.push_back(MadeUpPattern(dice, 5));
  }
  const Table good = PlainHyphenTable(patterns, 1, 1);
  const std::size_t edges =
      kHeaderBytes + good[kLanguageBytes] + ((std::size_t{good[8]} | (std::size_t{good[9]} << 8U)) * kListedBytes);
  const std::size_t edgeCount = std::size_t{good[10]} | (std::size_t{good[11]} << 8U);
  // How many edges the first state has.
  std::size_t first = 1;
  while ((good[edges + ((first - 1) * 5) + 4] & 0x80U) == 0) {
    ++first;
  }
  ASSERT_GE(first, 5U);
  ASSERT_GT(edgeCount, first + 8);

  std::vector<Table> tables = {good};
  // Two edges of the first state on one letter.
  for (std::size_t one = 0; one < first; ++one) {
    for (std::size_t other = 0; other < first; ++other) {
      if (one != other) {
        Table spoiled = good;
        spoiled[edges + (other * 5)] = good[edges + (one * 5)];
        tables.push_back(spoiled);
      }
    }
  }
  // No edge of the first state marked last, and a header that states more or
  // fewer edges for a state than it has.
  for (int widest = 1; widest <= 40; ++widest) {
    Table spoiled = good;
    spoiled[14] = static_cast<std::uint8_t>(widest);
    tables.push_back(spoiled);
    spoiled[edges + ((first - 1) * 5) + 4] &= 0x7FU;
    tables.push_back(spoiled);
  }
  // And bytes changed anywhere among the edges, most often in the first
  // state's.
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
  // The changes affect where words are broken.
  EXPECT_GT(otherThanTheGoodTables, 1000U);
}

TEST(Hyphenator, KeepsNothingOfAPreviousTableWhenItOpensAnother) {
  // What Open() caches from a table belongs to that table alone. The test opens
  // a table with an edge from its first state for every letter, then one with
  // an edge for a single letter, which has far fewer edges than the first
  // table's cached edges would point at, and then the first table again.
  Dice dice(41);
  Patterns many = kHyphenation;
  for (int i = 0; i < 80; ++i) {
    many.push_back(MadeUpPattern(dice, 5));
  }
  const Patterns few = {"1b"};
  const Table manyTable = PlainHyphenTable(many, 1, 1);
  // On the heap and exactly as long as the table, so that a read past its
  // end is caught.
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
  // And a rejected table keeps none of the table before it either.
  Table refused = manyTable;
  refused[0] ^= 0xFFU;
  ASSERT_EQ(hyphenator.Open(refused), HyphenStatus::kBadTable);
  EXPECT_TRUE(hyphenator.Table().empty());
  EXPECT_TRUE(PlacesByTable(hyphenator, "hyphenation").empty());
}

TEST(Hyphenator, DoesNoMoreWorkThanItsStatedBound) {
  // Patterns built to make a word cost the most: every run of the letter a, up
  // to the longest pattern a table allows, each with a number at every
  // position, and a word made only of that letter. Every start in the word then
  // goes as deep as the patterns do.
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
    // The bound grows with the word, up to the longest word that the hyphenator
    // looks at.
    if (letters < Hyphenator::kMaxLetters) {
      EXPECT_LT(hyphenator.MostWorkFor(letters), hyphenator.MostWorkFor(letters + 1));
    }
  }
  // The bound is the same for every word that is too long for the hyphenator to
  // look at.
  EXPECT_EQ(hyphenator.MostWorkFor(Hyphenator::kMaxLetters), hyphenator.MostWorkFor(1000));
}

TEST(Hyphenator, StaysWithinItsBoundsOnACorruptedTable) {
  // A good table with one byte changed, for every byte and several changes.
  // Whether or not the table still opens, the hyphenator answers for a word
  // within the work that the table states, and reads nothing outside the table.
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
      // On the heap and exactly as long as the table, so that a read past
      // its end is caught.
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
        ASSERT_TRUE(std::is_sorted(places.begin(), places.end())) << "byte " << at;
        for (const std::size_t place : places) {
          ASSERT_GT(place, 0U) << "byte " << at;
          ASSERT_LT(place, word.size()) << "byte " << at;
        }
      }
    }
  }
  // Most changes leave a table that still opens, and the test checks those.
  EXPECT_GT(opened, good.size());
}

TEST(Hyphenator, StaysWithinItsBoundsOnATableOfArbitraryBytes) {
  // A header whose sizes match the table, followed by any bytes at all.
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
    // The letters a to h, in order, each naming an arbitrary letter.
    for (std::size_t i = 0; i < listed; ++i) {
      table.push_back(static_cast<std::uint8_t>('a' + i));
      table.push_back(0);
      table.push_back(0);
      table.push_back(static_cast<std::uint8_t>(dice.Between(1, 4)));
    }
    const std::size_t rest = (edges * 5) + values;
    for (std::size_t i = 0; i < rest; ++i) {
      // Mostly small numbers, so that edges lead to edges that exist.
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
