#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "hyphenation/built_in.h"
#include "layout/hyphenator.h"

namespace {

using bn::layout::Hyphenator;
using bn::layout::HyphenStatus;

// The built-in table for American English, which is the only built-in table.
const bn::hyphenation::Patterns& AmericanEnglish() {
  EXPECT_EQ(bn::hyphenation::BuiltIn().size(), 1U);
  return bn::hyphenation::BuiltIn().front();
}

// Returns `word` with a - at every place where the table allows a break.
std::string Broken(Hyphenator& hyphenator, std::string_view word) {
  std::array<std::uint8_t, Hyphenator::kMaxLetters> places{};
  const std::size_t count = hyphenator.Find(word, places);
  std::string shown;
  std::size_t next = 0;
  for (std::size_t at = 0; at < word.size(); ++at) {
    if (next < count && places[next] == at) {
      shown += '-';
      ++next;
    }
    shown += word[at];
  }
  return shown;
}

TEST(AmericanEnglish, MatchesTheTableBnHyphenWritesByteForByte) {
  // The build packs the patterns into a file and then writes that file's bytes
  // out for the compiler, so the compiled table is the packed file.
  std::ifstream file(BN_AMERICAN_ENGLISH_TABLE, std::ios::binary);
  ASSERT_TRUE(file) << BN_AMERICAN_ENGLISH_TABLE;
  const std::vector<std::uint8_t> packed((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  const std::span<const std::uint8_t> table = AmericanEnglish().table;
  EXPECT_GT(packed.size(), 30000U);
  EXPECT_EQ(std::vector<std::uint8_t>(table.begin(), table.end()), packed);
  // The first eight hex digits of the packed table's SHA-256.
  EXPECT_EQ(AmericanEnglish().id, 0x867B4F82U);
}

TEST(AmericanEnglish, BreaksWordsAsTeXDoes) {
  Hyphenator hyphenator;
  ASSERT_EQ(hyphenator.Open(AmericanEnglish().table), HyphenStatus::kOk);
  EXPECT_EQ(Broken(hyphenator, "hyphenation"), "hy-phen-ation");
  EXPECT_EQ(Broken(hyphenator, "typography"), "ty-pog-ra-phy");
  EXPECT_EQ(Broken(hyphenator, "Typography"), "Ty-pog-ra-phy");
  EXPECT_EQ(Broken(hyphenator, "supercalifragilisticexpialidocious"), "su-per-cal-ifrag-ilis-tic-ex-pi-ali-do-cious");
  // Three of the words that the patterns' file lists with their breaks written
  // out. No pattern changes those breaks.
  EXPECT_EQ(Broken(hyphenator, "associate"), "as-so-ciate");
  EXPECT_EQ(Broken(hyphenator, "table"), "ta-ble");
  EXPECT_EQ(Broken(hyphenator, "present"), "present");
}

TEST(AmericanEnglish, NamesAmericanEnglishAsItsLanguage) {
  Hyphenator hyphenator;
  ASSERT_EQ(hyphenator.Open(AmericanEnglish().table), HyphenStatus::kOk);
  EXPECT_EQ(hyphenator.Language(), "en-US");
}

TEST(AmericanEnglish, LeavesTwoLettersBeforeABreakAndThreeAfterOne) {
  Hyphenator hyphenator;
  ASSERT_EQ(hyphenator.Open(AmericanEnglish().table), HyphenStatus::kOk);
  EXPECT_EQ(hyphenator.LeftMin(), 2U);
  EXPECT_EQ(hyphenator.RightMin(), 3U);
}

TEST(AmericanEnglish, IncludesItsCopyrightNotice) {
  const std::string_view notice = AmericanEnglish().notice;
  EXPECT_NE(notice.find("Copyright (C) 1990, 2004, 2005 Gerard D.C. Kuiken"), std::string_view::npos);
  EXPECT_NE(notice.find("provided the copyright notice and this notice are preserved"), std::string_view::npos);
}

}  // namespace
