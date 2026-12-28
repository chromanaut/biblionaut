#include "core/utf8.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace {

using bn::core::Character;
using bn::core::CharacterAt;

// Encodes a code point as UTF-8 by the plain rule, whatever it is, surrogates
// included.
std::string Written(std::uint32_t codePoint) {
  std::string out;
  if (codePoint < 0x80U) {
    out += static_cast<char>(codePoint);
  } else if (codePoint < 0x800) {
    out += static_cast<char>(0xC0U | (codePoint >> 6U));
    out += static_cast<char>(0x80U | (codePoint & 0x3FU));
  } else if (codePoint < 0x10000) {
    out += static_cast<char>(0xE0U | (codePoint >> 12U));
    out += static_cast<char>(0x80U | ((codePoint >> 6U) & 0x3FU));
    out += static_cast<char>(0x80U | (codePoint & 0x3FU));
  } else {
    out += static_cast<char>(0xF0U | (codePoint >> 18U));
    out += static_cast<char>(0x80U | ((codePoint >> 12U) & 0x3FU));
    out += static_cast<char>(0x80U | ((codePoint >> 6U) & 0x3FU));
    out += static_cast<char>(0x80U | (codePoint & 0x3FU));
  }
  return out;
}

TEST(Utf8, ReadsEveryCodePointThereIs) {
  for (std::uint32_t codePoint = 0; codePoint <= bn::core::kLargestCodePoint; ++codePoint) {
    if (codePoint >= 0xD800 && codePoint <= 0xDFFF) {
      continue;
    }
    const std::string text = Written(codePoint) + "z";
    const Character character = CharacterAt(text, 0);
    ASSERT_TRUE(character.good) << codePoint;
    ASSERT_EQ(character.codePoint, codePoint);
    ASSERT_EQ(character.bytes, text.size() - 1) << codePoint;
  }
}

TEST(Utf8, ReadsTheCharacterThatBeginsAtTheRequestedOffset) {
  const std::string_view text = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80z";  // a, é, the euro sign, a face, z.
  std::size_t at = 0;
  for (const std::uint32_t wanted : {0x61U, 0xE9U, 0x20ACU, 0x1F600U, 0x7AU}) {
    const Character character = CharacterAt(text, at);
    ASSERT_TRUE(character.good);
    EXPECT_EQ(character.codePoint, wanted);
    at += character.bytes;
  }
  EXPECT_EQ(at, text.size());
}

TEST(Utf8, ReadsAByteThatBeginsNoCharacterAsOneInvalidByte) {
  using namespace std::string_view_literals;
  for (const std::string_view bad : {
           "\x80z"sv,              // A continuation byte: it begins no character.
           "\xBFz"sv,              //
           "\xC0\xAFz"sv,          // A slash in an overlong form,
           "\xC1\xBFz"sv,          //
           "\xE0\x80\xAFz"sv,      // in three bytes,
           "\xE0\x9F\xBFz"sv,      // and the last such.
           "\xF0\x80\x80\xAFz"sv,  // In four.
           "\xF0\x8F\xBF\xBFz"sv,  //
           "\xED\xA0\x80z"sv,      // Half of a surrogate pair: the first surrogate,
           "\xED\xBF\xBFz"sv,      // and the last.
           "\xF4\x90\x80\x80z"sv,  // Past the last code point,
           "\xF5\x80\x80\x80z"sv,  // by a long way,
           "\xF8\x88\x80\x80\x80z"sv,
           "\xFEz"sv,
           "\xFFz"sv,
           "\xC3z"sv,          // Cut short by another character,
           "\xE2\x82z"sv,      //
           "\xF0\x9F\x98z"sv,  //
           "\xC3"sv,           // and by the end of the text.
           "\xE2\x82"sv,
           "\xF0\x9F\x98"sv,
       }) {
    const Character character = CharacterAt(bad, 0);
    EXPECT_FALSE(character.good) << static_cast<int>(static_cast<unsigned char>(bad[0]));
    EXPECT_EQ(character.bytes, 1U);
  }
}

TEST(Utf8, WorksAtCompileTimeToo) {
  static constexpr std::string_view kText = "\xC3\xA9";
  static constexpr Character kRead = CharacterAt(kText, 0);
  static_assert(kRead.good && kRead.codePoint == 0xE9 && kRead.bytes == 2);
  SUCCEED();
}

TEST(Utf8, WritesEveryCodePointByThePlainRule) {
  std::array<char, bn::core::kMostCharacterBytes> bytes{};
  for (std::uint32_t codePoint = 0; codePoint <= bn::core::kLargestCodePoint; ++codePoint) {
    const std::size_t count = bn::core::EncodeCharacter(codePoint, bytes);
    ASSERT_EQ(std::string_view(bytes.data(), count), Written(codePoint)) << codePoint;
  }
}

TEST(Utf8, TellsACharactersLengthFromItsFirstByte) {
  for (const std::uint32_t codePoint : {0x41U, 0xE9U, 0x20ACU, 0x1F600U}) {
    const std::string text = Written(codePoint);
    EXPECT_EQ(bn::core::CharacterBytes(text.front()), text.size()) << codePoint;
    EXPECT_FALSE(bn::core::ContinuesCharacter(text.front())) << codePoint;
    for (std::size_t at = 1; at < text.size(); ++at) {
      EXPECT_TRUE(bn::core::ContinuesCharacter(text[at])) << codePoint;
      EXPECT_EQ(bn::core::CharacterBytes(text[at]), 1U) << codePoint;
    }
  }
}

TEST(Utf8, CutsTextBeforeTheCharacterThatTheCutWouldSplit) {
  // One byte, two, three, and one: a, é, the euro sign and b.
  const std::string text = "a" + Written(0xE9) + Written(0x20AC) + "b";
  const std::array<std::size_t, 9> kept = {0, 1, 1, 3, 3, 3, 6, 7, 7};
  for (std::size_t most = 0; most < kept.size(); ++most) {
    EXPECT_EQ(bn::core::WholeCharacterBytes(text, most), kept[most]) << most;
  }
}

TEST(Utf8, CountsEveryCodePointButTheSurrogatesAsAScalarValue) {
  std::uint32_t values = 0;
  for (std::uint32_t codePoint = 0; codePoint <= bn::core::kLargestCodePoint + 2; ++codePoint) {
    values += bn::core::IsScalarValue(codePoint) ? 1 : 0;
  }
  // The 0x110000 code points, less the 2,048 surrogates.
  EXPECT_EQ(values, 1112064U);
  EXPECT_TRUE(bn::core::IsScalarValue(0xD7FF));
  EXPECT_FALSE(bn::core::IsScalarValue(0xD800));
  EXPECT_FALSE(bn::core::IsScalarValue(0xDFFF));
  EXPECT_TRUE(bn::core::IsScalarValue(0xE000));
  EXPECT_FALSE(bn::core::IsScalarValue(0xFFFFFFFF));
}

}  // namespace
