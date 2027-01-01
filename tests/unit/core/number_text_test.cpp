#include "core/number_text.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>

namespace {

using bn::core::DecimalText;
using bn::core::HexText;

TEST(NumberText, WritesADecimalNumberAsTheStandardLibraryDoes) {
  EXPECT_EQ(DecimalText(0U).View(), "0");
  // Each power of ten, where the number of digits changes, and its neighbors.
  for (std::uint64_t power = 1; power <= 1'000'000'000'000'000'000U; power *= 10) {
    for (const std::uint64_t value : {power - 1, power, power + 1}) {
      EXPECT_EQ(DecimalText(value).View(), std::to_string(value));
    }
  }
}

TEST(NumberText, HoldsTheLargestNumberOfEachType) {
  EXPECT_EQ(DecimalText(std::numeric_limits<std::uint8_t>::max()).View(), "255");
  EXPECT_EQ(DecimalText(std::numeric_limits<std::uint16_t>::max()).View(), "65535");
  EXPECT_EQ(DecimalText(std::numeric_limits<std::uint32_t>::max()).View(), "4294967295");
  EXPECT_EQ(DecimalText(std::numeric_limits<std::uint64_t>::max()).View(), "18446744073709551615");
}

TEST(NumberText, WritesTheLowestHexadecimalDigitsWithTheirZeros) {
  for (const unsigned value : {0U, 0x1U, 0xABCU, 0x01234567U, 0x89ABCDEFU, 0xFFFFFFFFU}) {
    std::array<char, 9> expected{};
    std::snprintf(expected.data(), expected.size(), "%08x", value);
    EXPECT_EQ(HexText<8>(value).View(), expected.data());
    std::snprintf(expected.data(), expected.size(), "%04x", value & 0xFFFFU);
    EXPECT_EQ(HexText<4>(value).View(), expected.data());
  }
}

}  // namespace
