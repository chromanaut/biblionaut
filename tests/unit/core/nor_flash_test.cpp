#include "core/nor_flash.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

using bn::core::MemoryNorFlash;

constexpr std::size_t kSector = MemoryNorFlash::kSectorBytes;

TEST(MemoryNorFlash, StoresWhatIsWrittenOverErasedBytes) {
  std::vector<std::uint8_t> memory(2 * kSector, 0xFF);
  MemoryNorFlash flash(memory);
  const std::array<std::uint8_t, 4> bytes = {0x12, 0x00, 0xFF, 0x80};
  ASSERT_TRUE(flash.Write(kSector - 2, bytes));
  EXPECT_EQ(flash.Bytes()[kSector - 2], 0x12);
  EXPECT_EQ(flash.Bytes()[kSector - 1], 0x00);
  EXPECT_EQ(flash.Bytes()[kSector], 0xFF);
  EXPECT_EQ(flash.Bytes()[kSector + 1], 0x80);
  EXPECT_EQ(flash.Writes(), 1U);
  EXPECT_EQ(flash.BytesWritten(), 4U);
}

TEST(MemoryNorFlash, ClearsMoreBitsOfAWrittenByte) {
  std::vector<std::uint8_t> memory(kSector, 0xFF);
  MemoryNorFlash flash(memory);
  ASSERT_TRUE(flash.Write(7, std::array<std::uint8_t, 1>{0xF0}));
  ASSERT_TRUE(flash.Write(7, std::array<std::uint8_t, 1>{0x30}));
  EXPECT_EQ(flash.Bytes()[7], 0x30);
  ASSERT_TRUE(flash.Write(7, std::array<std::uint8_t, 1>{0x00}));
  EXPECT_EQ(flash.Bytes()[7], 0x00);
  EXPECT_EQ(flash.Refused(), 0U);
}

TEST(MemoryNorFlash, RefusesAWriteThatNeedsABitSetAgain) {
  std::vector<std::uint8_t> memory(kSector, 0xFF);
  MemoryNorFlash flash(memory);
  ASSERT_TRUE(flash.Write(0, std::array<std::uint8_t, 2>{0xFF, 0xF0}));
  // Writing the second byte would have to set a bit, so the flash writes
  // neither byte.
  EXPECT_FALSE(flash.Write(0, std::array<std::uint8_t, 2>{0x00, 0xF1}));
  EXPECT_EQ(flash.Bytes()[0], 0xFF);
  EXPECT_EQ(flash.Bytes()[1], 0xF0);
  EXPECT_EQ(flash.Refused(), 1U);
  EXPECT_EQ(flash.Writes(), 1U);
}

TEST(MemoryNorFlash, WritesNothingOutsideItself) {
  std::vector<std::uint8_t> memory(kSector + 100, 0xFF);
  MemoryNorFlash flash(memory);
  // The 100 bytes after the last whole sector are not part of the flash.
  EXPECT_EQ(flash.Bytes().size(), kSector);
  EXPECT_FALSE(flash.Write(kSector - 1, std::array<std::uint8_t, 2>{0, 0}));
  EXPECT_FALSE(flash.Write(kSector + 1, std::array<std::uint8_t, 1>{0}));
  EXPECT_TRUE(flash.Write(kSector, {}));
  EXPECT_FALSE(flash.Erase(1));
  EXPECT_EQ(memory[kSector - 1], 0xFF);
  EXPECT_EQ(memory[kSector], 0xFF);
}

TEST(MemoryNorFlash, ErasesOneSector) {
  std::vector<std::uint8_t> memory(3 * kSector, 0x00);
  MemoryNorFlash flash(memory);
  ASSERT_TRUE(flash.Erase(1));
  EXPECT_EQ(flash.Bytes()[kSector - 1], 0x00);
  EXPECT_EQ(flash.Bytes()[kSector], 0xFF);
  EXPECT_EQ(flash.Bytes()[2 * kSector - 1], 0xFF);
  EXPECT_EQ(flash.Bytes()[2 * kSector], 0x00);
  EXPECT_EQ(flash.Erases(), 1U);
}

TEST(MemoryNorFlash, LosesPowerPartwayThroughAWrite) {
  std::vector<std::uint8_t> memory(kSector, 0xFF);
  MemoryNorFlash flash(memory);
  // The flash writes three whole bytes, and in the fourth only the bits outside
  // 0x0F.
  flash.CutPowerAfter(3, 0x0F);
  ASSERT_TRUE(flash.Write(0, std::array<std::uint8_t, 2>{0x11, 0x22}));
  EXPECT_FALSE(flash.Write(2, std::array<std::uint8_t, 4>{0x33, 0x00, 0x55, 0x66}));
  EXPECT_TRUE(flash.PowerIsOff());
  EXPECT_EQ(flash.Bytes()[2], 0x33);
  EXPECT_EQ(flash.Bytes()[3], 0x0F);
  EXPECT_EQ(flash.Bytes()[4], 0xFF);
  // Every write and erase fails until the power is back.
  EXPECT_FALSE(flash.Write(8, std::array<std::uint8_t, 1>{0}));
  EXPECT_FALSE(flash.Erase(0));
  EXPECT_EQ(flash.Bytes()[8], 0xFF);
  flash.PowerOn();
  EXPECT_TRUE(flash.Write(8, std::array<std::uint8_t, 1>{0}));
  EXPECT_TRUE(flash.Write(3, std::array<std::uint8_t, 1>{0x00}));
  EXPECT_EQ(flash.Bytes()[3], 0x00);
}

}  // namespace
