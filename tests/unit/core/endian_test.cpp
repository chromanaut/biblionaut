#include "core/endian.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace {

constexpr std::array<std::uint8_t, 10> kBytes = {0xEE, 0x81, 0x92, 0xA3, 0xB4, 0xC5, 0xD6, 0xE7, 0xF8, 0xEE};

TEST(Endian, LoadsTheLowestByteFirstOrTheHighestFirst) {
  EXPECT_EQ(bn::core::LoadLe16(kBytes, 1), 0x9281U);
  EXPECT_EQ(bn::core::LoadLe32(kBytes, 1), 0xB4A39281U);
  EXPECT_EQ(bn::core::LoadLe64(kBytes, 1), 0xF8E7D6C5B4A39281U);
  EXPECT_EQ(bn::core::LoadBe16(kBytes, 1), 0x8192U);
  EXPECT_EQ(bn::core::LoadBe32(kBytes, 1), 0x8192A3B4U);
}

TEST(Endian, LoadsTheSameFromASpanOfTheIntegersSize) {
  const std::span<const std::uint8_t> bytes(kBytes);
  EXPECT_EQ(bn::core::LoadLe16(bytes.subspan<1, 2>()), bn::core::LoadLe16(bytes, 1));
  EXPECT_EQ(bn::core::LoadLe32(bytes.subspan<1, 4>()), bn::core::LoadLe32(bytes, 1));
  EXPECT_EQ(bn::core::LoadLe64(bytes.subspan<1, 8>()), bn::core::LoadLe64(bytes, 1));
  EXPECT_EQ(bn::core::LoadBe16(bytes.subspan<1, 2>()), bn::core::LoadBe16(bytes, 1));
  EXPECT_EQ(bn::core::LoadBe32(bytes.subspan<1, 4>()), bn::core::LoadBe32(bytes, 1));
}

TEST(Endian, StoresOnlyTheIntegersOwnBytes) {
  std::array<std::uint8_t, 10> out{};
  const auto stored = [&out](std::size_t size) {
    return std::equal(out.begin() + 1, out.begin() + 1 + static_cast<std::ptrdiff_t>(size), kBytes.begin() + 1) &&
           out[0] == 0 &&
           std::all_of(out.begin() + 1 + static_cast<std::ptrdiff_t>(size), out.end(),
                       [](std::uint8_t byte) { return byte == 0; });
  };
  bn::core::StoreLe16(out, 1, 0x9281);
  EXPECT_TRUE(stored(2));
  bn::core::StoreLe32(out, 1, 0xB4A39281U);
  EXPECT_TRUE(stored(4));
  bn::core::StoreLe64(out, 1, 0xF8E7D6C5B4A39281U);
  EXPECT_TRUE(stored(8));
}

}  // namespace
