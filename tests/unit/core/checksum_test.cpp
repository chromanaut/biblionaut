#include "core/checksum.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <random>
#include <span>
#include <string_view>
#include <vector>

#include "core/endian.h"

namespace {

std::span<const std::uint8_t> Bytes(std::string_view text) {
  return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

TEST(Crc32, MatchesTheStandardCheckValue) { EXPECT_EQ(bn::core::Crc32(Bytes("123456789")), 0xCBF43926u); }

TEST(Crc32, OfNothingIsZero) { EXPECT_EQ(bn::core::Crc32({}), 0u); }

TEST(Crc32, MatchesKnownValues) {
  EXPECT_EQ(bn::core::Crc32(Bytes("a")), 0xE8B7BE43u);
  EXPECT_EQ(bn::core::Crc32(Bytes("The quick brown fox jumps over the lazy dog")), 0x414FA339u);
  const std::array<std::uint8_t, 4> zeros{};
  EXPECT_EQ(bn::core::Crc32(zeros), 0x2144DF1Cu);
}

TEST(Crc32, CanBeComputedInPieces) {
  const std::string_view text = "The quick brown fox jumps over the lazy dog";
  for (std::size_t split = 0; split <= text.size(); ++split) {
    const std::uint32_t first = bn::core::Crc32(Bytes(text.substr(0, split)));
    EXPECT_EQ(bn::core::Crc32(Bytes(text.substr(split)), first), 0x414FA339u) << "split at " << split;
  }
}

// Computes the checksum one bit at a time, as its definition does: slowly, but
// too simply to contain a mistake of its own.
std::uint32_t BitAtATime(std::span<const std::uint8_t> data, std::uint32_t crc = 0) {
  crc = ~crc;
  for (const std::uint8_t byte : data) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 1U) != 0 ? (crc >> 1U) ^ 0xEDB88320U : crc >> 1U;
    }
  }
  return ~crc;
}

TEST(Crc32, MatchesTheBitwiseDefinitionAtAnyOffsetAndLength) {
  // Checks every length from zero to the end of the buffer, starting at each of
  // eight offsets in turn, both from a fresh start and continuing a checksum
  // already begun. However Crc32 reads the bytes, one at a time or several
  // together, the result must match BitAtATime's wherever the bytes lie and
  // however many there are.
  // NOLINTNEXTLINE(bugprone-random-generator-seed): the same input every run, so that a failure can be found again.
  std::mt19937 random(1988);
  alignas(8) std::array<std::uint8_t, 96> bytes{};
  for (std::uint8_t& byte : bytes) {
    byte = static_cast<std::uint8_t>(random());
  }
  for (std::size_t start = 0; start < 8; ++start) {
    for (std::size_t length = 0; start + length <= bytes.size(); ++length) {
      const std::span<const std::uint8_t> piece = std::span(bytes).subspan(start, length);
      ASSERT_EQ(bn::core::Crc32(piece), BitAtATime(piece)) << length << " bytes from " << start;
      ASSERT_EQ(bn::core::Crc32(piece, 0x12345678U), BitAtATime(piece, 0x12345678U))
          << length << " bytes from " << start;
    }
  }
}

TEST(Crc32, OfALongBufferIsTheSameInPiecesOfAnySize) {
  // NOLINTNEXTLINE(bugprone-random-generator-seed): the same input every run, so that a failure can be found again.
  std::mt19937 random(1989);
  std::vector<std::uint8_t> bytes(100003);
  for (std::uint8_t& byte : bytes) {
    byte = static_cast<std::uint8_t>(random());
  }
  const std::uint32_t whole = bn::core::Crc32(bytes);
  EXPECT_EQ(whole, BitAtATime(bytes));
  for (const std::size_t piece : {std::size_t{1}, std::size_t{2}, std::size_t{3}, std::size_t{5}, std::size_t{7},
                                  std::size_t{64}, std::size_t{1000}, std::size_t{4096}}) {
    std::uint32_t crc = 0;
    for (std::size_t at = 0; at < bytes.size(); at += piece) {
      crc = bn::core::Crc32(std::span(bytes).subspan(at, std::min(piece, bytes.size() - at)), crc);
    }
    EXPECT_EQ(crc, whole) << "in pieces of " << piece;
  }
}

// A number from the generator, below `bound`, drawn in a statement of its own.
std::size_t Below(std::mt19937& random, std::size_t bound) { return static_cast<std::size_t>(random()) % bound; }

TEST(Crc32Change, GivesTheChecksumOfTheChangedRunFromTheChangeAlone) {
  // Runs of many lengths, each changed in many places, by one byte, by a few
  // and by all of them; and a change that leaves a byte as it was, which
  // `difference` holds as 0.
  // NOLINTNEXTLINE(bugprone-random-generator-seed): the same input every run, so that a failure can be found again.
  std::mt19937 random(1990);
  for (const std::size_t length :
       {std::size_t{1}, std::size_t{2}, std::size_t{7}, std::size_t{88}, std::size_t{4096}, std::size_t{180'220}}) {
    std::vector<std::uint8_t> bytes(length);
    for (std::uint8_t& byte : bytes) {
      byte = static_cast<std::uint8_t>(random());
    }
    for (int change = 0; change < 40; ++change) {
      const std::size_t count = change == 0 ? length : 1 + Below(random, std::min<std::size_t>(length, 100));
      const std::size_t at = change == 0 ? 0 : Below(random, length - count + 1);
      std::vector<std::uint8_t> difference(count);
      for (std::uint8_t& byte : difference) {
        byte = static_cast<std::uint8_t>(random());
      }
      difference[count / 2] = 0;
      const std::uint32_t was = bn::core::Crc32(bytes);
      for (std::size_t i = 0; i < count; ++i) {
        bytes[at + i] ^= difference[i];
      }
      ASSERT_EQ(bn::core::Crc32Change(was, difference, length - at - count), bn::core::Crc32(bytes))
          << count << " bytes changed from " << at << " of " << length;
    }
  }
}

TEST(Crc32Change, LeavesTheChecksumAsItIsWhenNothingChanges) {
  const std::array<std::uint8_t, 3> none{};
  EXPECT_EQ(bn::core::Crc32Change(0x414FA339U, {}, 10), 0x414FA339U);
  EXPECT_EQ(bn::core::Crc32Change(0x414FA339U, none, 10), 0x414FA339U);
}

TEST(Crc32Change, TakesOneChangeAfterAnother) {
  const std::span<const std::uint8_t> before = Bytes("The quick brown fox jumps over the lazy dog");
  const std::span<const std::uint8_t> after = Bytes("The quick brown cat jumps over the lazy cow");
  std::array<std::uint8_t, 3> fox{};
  std::array<std::uint8_t, 3> dog{};
  for (std::size_t i = 0; i < 3; ++i) {
    fox[i] = static_cast<std::uint8_t>(before[16 + i] ^ after[16 + i]);
    dog[i] = static_cast<std::uint8_t>(before[40 + i] ^ after[40 + i]);
  }
  const std::uint32_t once = bn::core::Crc32Change(bn::core::Crc32(before), fox, before.size() - 19);
  EXPECT_EQ(bn::core::Crc32Change(once, dog, 0), bn::core::Crc32(after));
}

TEST(Endian, StoresLeastSignificantByteFirst) {
  std::array<std::uint8_t, 2> two{};
  bn::core::StoreLe16(two, 0xA1B2);
  EXPECT_EQ(two, (std::array<std::uint8_t, 2>{0xB2, 0xA1}));

  std::array<std::uint8_t, 4> four{};
  bn::core::StoreLe32(four, 0xA1B2C3D4);
  EXPECT_EQ(four, (std::array<std::uint8_t, 4>{0xD4, 0xC3, 0xB2, 0xA1}));
}

TEST(Endian, LoadsWhatItStored) {
  const std::array<std::uint8_t, 2> two{0xFE, 0xFF};
  EXPECT_EQ(bn::core::LoadLe16(two), 0xFFFEu);

  const std::array<std::uint8_t, 4> four{0x78, 0x56, 0x34, 0xF2};
  EXPECT_EQ(bn::core::LoadLe32(four), 0xF2345678u);
}

TEST(Endian, WorksAtCompileTime) {
  constexpr std::array<std::uint8_t, 4> kBytes{0x01, 0x02, 0x03, 0x04};
  static_assert(bn::core::LoadLe32(kBytes) == 0x04030201u);
  static_assert(bn::core::LoadLe16(std::span(kBytes).first<2>()) == 0x0201u);
}

TEST(Endian, ReadsAndWritesIntegersAtAnOffsetIntoABuffer) {
  std::array<std::uint8_t, 8> bytes{};
  bn::core::StoreLe16(bytes, 1, 0x1234);
  bn::core::StoreLe32(bytes, 3, 0x89ABCDEF);
  EXPECT_EQ(bytes, (std::array<std::uint8_t, 8>{0, 0x34, 0x12, 0xEF, 0xCD, 0xAB, 0x89, 0}));
  EXPECT_EQ(bn::core::LoadLe16(bytes, 1), 0x1234);
  EXPECT_EQ(bn::core::LoadLe32(bytes, 3), 0x89ABCDEFU);
}

}  // namespace
