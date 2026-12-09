#include "layout/list_marker.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <string>
#include <utility>

#include "epub/style_values.h"

namespace {

using bn::epub::StyleMarker;
using bn::layout::kMostMarkerBytes;
using bn::layout::MarkerText;

std::string Text(StyleMarker marker, std::uint32_t number) {
  std::array<char, kMostMarkerBytes> room{};
  return std::string(MarkerText(std::to_underlying(marker), number, room));
}

TEST(ListMarker, WritesADiscACircleAndASquareAsTheirCharactersForAnyNumber) {
  for (const std::uint32_t number : {0U, 1U, 4000U}) {
    EXPECT_EQ(Text(StyleMarker::kDisc, number), "\xE2\x80\xA2");
    EXPECT_EQ(Text(StyleMarker::kCircle, number), "\xE2\x97\xA6");
    EXPECT_EQ(Text(StyleMarker::kSquare, number), "\xE2\x96\xAA");
  }
}

TEST(ListMarker, WritesANumberInDigitsFollowedByAPeriod) {
  EXPECT_EQ(Text(StyleMarker::kDecimal, 0), "0.");
  EXPECT_EQ(Text(StyleMarker::kDecimal, 7), "7.");
  EXPECT_EQ(Text(StyleMarker::kDecimal, 1250), "1250.");
  EXPECT_EQ(Text(StyleMarker::kDecimal, UINT32_MAX), "4294967295.");
  // With a leading zero, a number has at least two figures.
  EXPECT_EQ(Text(StyleMarker::kDecimalLeadingZero, 0), "00.");
  EXPECT_EQ(Text(StyleMarker::kDecimalLeadingZero, 7), "07.");
  EXPECT_EQ(Text(StyleMarker::kDecimalLeadingZero, 10), "10.");
  EXPECT_EQ(Text(StyleMarker::kDecimalLeadingZero, 123), "123.");
}

TEST(ListMarker, WritesLettersFromAToZAndThenTwoAndThreeLetters) {
  const std::array<std::pair<std::uint32_t, const char*>, 9> cases = {{{1, "a."},
                                                                       {2, "b."},
                                                                       {26, "z."},
                                                                       {27, "aa."},
                                                                       {52, "az."},
                                                                       {53, "ba."},
                                                                       {702, "zz."},
                                                                       {703, "aaa."},
                                                                       {UINT32_MAX, "mwlqkwu."}}};
  for (const auto& [number, text] : cases) {
    EXPECT_EQ(Text(StyleMarker::kLowerAlpha, number), text) << number;
  }
  EXPECT_EQ(Text(StyleMarker::kUpperAlpha, 28), "AB.");
  // No letter stands for 0, so MarkerText() writes it in figures.
  EXPECT_EQ(Text(StyleMarker::kLowerAlpha, 0), "0.");
  EXPECT_EQ(Text(StyleMarker::kUpperAlpha, 0), "0.");
}

TEST(ListMarker, WritesRomanNumeralsFrom1To3999AndOtherNumbersInDigits) {
  const std::array<std::pair<std::uint32_t, const char*>, 14> cases = {{{1, "i."},
                                                                        {3, "iii."},
                                                                        {4, "iv."},
                                                                        {9, "ix."},
                                                                        {14, "xiv."},
                                                                        {40, "xl."},
                                                                        {49, "xlix."},
                                                                        {90, "xc."},
                                                                        {400, "cd."},
                                                                        {900, "cm."},
                                                                        {1994, "mcmxciv."},
                                                                        {2024, "mmxxiv."},
                                                                        {3888, "mmmdccclxxxviii."},
                                                                        {3999, "mmmcmxcix."}}};
  for (const auto& [number, text] : cases) {
    EXPECT_EQ(Text(StyleMarker::kLowerRoman, number), text) << number;
  }
  EXPECT_EQ(Text(StyleMarker::kUpperRoman, 1994), "MCMXCIV.");
  EXPECT_EQ(Text(StyleMarker::kUpperRoman, 3888), "MMMDCCCLXXXVIII.");
  EXPECT_EQ(Text(StyleMarker::kLowerRoman, 0), "0.");
  EXPECT_EQ(Text(StyleMarker::kLowerRoman, 4000), "4000.");
  EXPECT_EQ(Text(StyleMarker::kUpperRoman, UINT32_MAX), "4294967295.");
}

TEST(ListMarker, WritesNoTextForNoneOrForANumberThatIsNoMarker) {
  EXPECT_EQ(Text(StyleMarker::kNone, 3), "");
  std::array<char, kMostMarkerBytes> room{};
  for (std::uint32_t marker = std::to_underlying(StyleMarker::kUpperRoman) + 1U; marker < 256; ++marker) {
    EXPECT_TRUE(MarkerText(static_cast<std::uint8_t>(marker), 3, room).empty()) << marker;
  }
}

TEST(ListMarker, NeverWritesMoreThanTheMostMarkerBytes) {
  // The longest texts that the styles write: 3888 in roman numerals, and the
  // largest number in figures.
  EXPECT_LE(Text(StyleMarker::kLowerRoman, 3888).size(), kMostMarkerBytes);
  EXPECT_LE(Text(StyleMarker::kDecimalLeadingZero, UINT32_MAX).size(), kMostMarkerBytes);
}

}  // namespace
