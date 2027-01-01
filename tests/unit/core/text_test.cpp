#include "core/text.h"

#include <gtest/gtest.h>

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace {

TEST(Text, SortsEachByteIntoAsciisClassesAsTheCLocaleDoes) {
  for (int value = 0; value < 256; ++value) {
    const auto ch = static_cast<char>(value);
    EXPECT_EQ(bn::core::IsAsciiDigit(ch), std::isdigit(value) != 0) << value;
    EXPECT_EQ(bn::core::IsAsciiCapital(ch), std::isupper(value) != 0) << value;
    EXPECT_EQ(bn::core::IsAsciiSmall(ch), std::islower(value) != 0) << value;
    EXPECT_EQ(bn::core::IsAsciiLetter(ch), std::isalpha(value) != 0) << value;
    EXPECT_EQ(bn::core::IsAsciiHexDigit(ch), std::isxdigit(value) != 0) << value;
    EXPECT_EQ(bn::core::AsciiLower(ch), static_cast<char>(std::tolower(value))) << value;
    // The C locale's white space also has the vertical tab, which neither
    // HTML nor XML counts; and XML does not count the form feed.
    EXPECT_EQ(bn::core::IsAsciiSpace(ch), std::isspace(value) != 0 && ch != '\v') << value;
    EXPECT_EQ(bn::core::IsXmlSpace(ch), std::isspace(value) != 0 && ch != '\v' && ch != '\f') << value;
  }
}

TEST(Text, GivesTheValueOfAHexadecimalDigitOfEitherCaseAndOfNothingElse) {
  constexpr std::string_view kSmall = "0123456789abcdef";
  constexpr std::string_view kCapital = "0123456789ABCDEF";
  for (int value = 0; value < 256; ++value) {
    const auto ch = static_cast<char>(value);
    const std::size_t small = kSmall.find(ch);
    const std::size_t at = small != std::string_view::npos ? small : kCapital.find(ch);
    EXPECT_EQ(bn::core::AsciiHexValue(ch), at != std::string_view::npos ? static_cast<int>(at) : -1) << value;
  }
}

TEST(Text, ComparesTextButForTheCaseOfAsciiLetters) {
  EXPECT_TRUE(bn::core::SameButForCase("None", "none"));
  EXPECT_TRUE(bn::core::SameButForCase("currentColor", "CURRENTCOLOR"));
  EXPECT_FALSE(bn::core::SameButForCase("non", "none"));
  EXPECT_FALSE(bn::core::SameButForCase("nonee", "none"));
  EXPECT_FALSE(bn::core::SameButForCase("n0ne", "none"));
  // É and é differ in their second byte, which is beyond ASCII.
  EXPECT_FALSE(bn::core::SameButForCase("\xC3\x89", "\xC3\xA9"));
  EXPECT_TRUE(bn::core::EndsWithButForCase("Dune.EPUB", ".epub"));
  EXPECT_TRUE(bn::core::EndsWithButForCase(".epub", ".epub"));
  EXPECT_FALSE(bn::core::EndsWithButForCase("epub", ".epub"));
  EXPECT_FALSE(bn::core::EndsWithButForCase("Dune.epub.txt", ".epub"));
}

TEST(Text, TrimsAsciiWhiteSpaceFromBothEnds) {
  EXPECT_EQ(bn::core::TrimAsciiSpace("  a b \t\r\n\f"), "a b");
  EXPECT_EQ(bn::core::TrimAsciiSpace(""), "");
  EXPECT_EQ(bn::core::TrimAsciiSpace(" \n "), "");
  EXPECT_EQ(bn::core::TrimAsciiSpace("\v a"), "\v a");
}

TEST(Text, SplitsTextAtACountOfBytesAndHoldsTheCountToItsLength) {
  constexpr std::string_view kText = "abcdef";
  for (std::size_t count = 0; count <= kText.size() + 2; ++count) {
    const std::size_t held = count < kText.size() ? count : kText.size();
    EXPECT_EQ(bn::core::First(kText, count), kText.substr(0, held)) << count;
    EXPECT_EQ(bn::core::After(kText, count), kText.substr(held)) << count;
  }
  EXPECT_EQ(bn::core::First("", 3), "");
  EXPECT_EQ(bn::core::After("", 3), "");
}

// Published FNV-1a test vectors. Files on the card depend on these values.
TEST(Text, MatchesThePublishedFnv1aHashes) {
  EXPECT_EQ(bn::core::TextHash(""), 0xCBF29CE484222325U);
  EXPECT_EQ(bn::core::TextHash("a"), 0xAF63DC4C8601EC8CU);
  EXPECT_EQ(bn::core::TextHash("foobar"), 0x85944171F73967E8U);
}

TEST(Text, IgnoresAsciiCaseInAHashOnlyWhenAsked) {
  EXPECT_NE(bn::core::TextHash("FooBar"), bn::core::TextHash("foobar"));
  EXPECT_EQ(bn::core::TextHash("FooBar", true), bn::core::TextHash("foobar"));
  EXPECT_NE(bn::core::TextHash("\xC3\x89", true), bn::core::TextHash("\xC3\xA9", true)) << "non-ASCII letters";
  EXPECT_NE(bn::core::TextHash("@[", true), bn::core::TextHash("`{", true)) << "not letters";
}

TEST(Text, TakesAPartOfTextAndViewsTextAsBytes) {
  EXPECT_EQ(bn::core::Part("abcdef", 1, 4), "bcd");
  EXPECT_EQ(bn::core::Part("abc", 3, 3), "");
  constexpr std::string_view kText =
      "\x01\xFF"
      "a";
  const std::span<const std::uint8_t> bytes = bn::core::BytesOf(kText);
  EXPECT_EQ(bytes.size(), 3U);
  EXPECT_EQ(bytes[1], 0xFF);
  EXPECT_EQ(bn::core::TextOf(bytes), kText);
}

}  // namespace
