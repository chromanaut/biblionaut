#include "core/flags.h"

#include <gtest/gtest.h>

#include <concepts>
#include <cstdint>

namespace {

using bn::core::Has;
using bn::core::With;
using bn::core::Without;

TEST(Flags, SetsClearsAndFindsAFlagAndLeavesTheOthers) {
  constexpr std::uint8_t kFlags = 0x81;
  EXPECT_TRUE(Has(kFlags, 0x80));
  EXPECT_FALSE(Has(kFlags, 0x40));
  EXPECT_EQ(With(kFlags, 0x40), 0xC1);
  EXPECT_EQ(With(kFlags, 0x80), kFlags);
  EXPECT_EQ(Without(kFlags, 0x80), 0x01);
  EXPECT_EQ(Without(kFlags, 0x40), kFlags);
}

TEST(Flags, FindsAnyOfSeveralBits) {
  EXPECT_TRUE(Has(std::uint16_t{0x0100}, 0x0101));
  EXPECT_FALSE(Has(std::uint16_t{0x0010}, 0x0101));
}

TEST(Flags, GivesTheTypeThatTheFlagsAreKeptIn) {
  static_assert(std::same_as<decltype(With(std::uint8_t{0}, 1)), std::uint8_t>);
  static_assert(std::same_as<decltype(Without(std::uint16_t{0}, 1)), std::uint16_t>);
  EXPECT_EQ(With(std::uint16_t{0x8000}, 0x0001), 0x8001);
}

}  // namespace
