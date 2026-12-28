#include "epub/character_set.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <set>
#include <vector>

namespace {

using bn::epub::CharacterSet;
using bn::epub::kCharacterRowBits;
using bn::epub::kCharacterRowBytes;
using bn::epub::kCharacterSetBytes;
using bn::epub::kCharacterSetRows;

struct SetFixture {
  std::array<std::uint8_t, kCharacterSetBytes> memory{};
  CharacterSet set{memory};
};

// Returns the characters the set holds, read from its bytes in the form
// that a segment's page of characters holds them.
std::set<std::uint32_t> FromBytes(const CharacterSet& set) {
  std::set<std::uint32_t> characters;
  const std::span<const std::uint8_t> bytes = set.Bytes();
  for (std::size_t at = 0; at < bytes.size(); at += kCharacterRowBytes) {
    const std::uint32_t row = bytes[at] | (std::uint32_t{bytes[at + 1]} << 8U);
    for (std::uint32_t i = 0; i < 256; ++i) {
      if (((std::uint32_t{bytes[at + 2 + (i / 8)]} >> (i % 8)) & 1U) != 0) {
        characters.insert((row << 8U) + i);
      }
    }
  }
  return characters;
}

TEST(CharacterSet, KeepsCharactersByRowsInTheOrderOfTheirNumbers) {
  SetFixture f;
  const std::vector<std::uint32_t> given = {0x4E2D, 'b', 0x1D400, 'a', 0x00E9, 0x10FFFF, 'a', 0x0100, 0x4E00};
  for (const std::uint32_t character : given) {
    f.set.Add(character);
  }
  EXPECT_EQ(FromBytes(f.set), (std::set<std::uint32_t>{'a', 'b', 0x00E9, 0x0100, 0x4E00, 0x4E2D, 0x1D400, 0x10FFFF}));
  ASSERT_EQ(f.set.Rows(), 5U);
  EXPECT_EQ(f.set.RowNumber(0), 0x00U);
  EXPECT_EQ(f.set.RowNumber(1), 0x01U);
  EXPECT_EQ(f.set.RowNumber(2), 0x4EU);
  EXPECT_EQ(f.set.RowNumber(3), 0x1D4U);
  EXPECT_EQ(f.set.RowNumber(4), 0x10FFU);
  EXPECT_EQ(f.set.Count(), 8U);
  EXPECT_TRUE(f.set.Whole());
  EXPECT_TRUE(f.set.Has(0x00E9));
  EXPECT_FALSE(f.set.Has('c'));
  EXPECT_FALSE(f.set.Has(0x4E01));
}

TEST(CharacterSet, KeepsNoCharacterPastU10FFFFOrInARowItHasNoRoomFor) {
  SetFixture f;
  f.set.Add(0x110000);
  EXPECT_EQ(f.set.Rows(), 0U);
  EXPECT_TRUE(f.set.Whole()) << "a number past U+10FFFF is not a character";
  // Adds a character in each of as many rows as there is room for, from the
  // last row down, and then one more.
  for (std::uint32_t row = 0; row < kCharacterSetRows; ++row) {
    f.set.Add((0x200U - row) << 8U);
  }
  EXPECT_EQ(f.set.Rows(), kCharacterSetRows);
  EXPECT_TRUE(f.set.Whole());
  f.set.Add(0x41);
  EXPECT_EQ(f.set.Rows(), kCharacterSetRows);
  EXPECT_FALSE(f.set.Has(0x41));
  EXPECT_FALSE(f.set.Whole());
  // The set still keeps a character of a row that it has.
  f.set.Add((0x200U << 8U) + 1);
  EXPECT_TRUE(f.set.Has((0x200U << 8U) + 1));
  for (std::size_t i = 1; i < f.set.Rows(); ++i) {
    EXPECT_LT(f.set.RowNumber(i - 1), f.set.RowNumber(i));
  }
  f.set.Clear();
  EXPECT_EQ(f.set.Rows(), 0U);
  EXPECT_TRUE(f.set.Whole());
}

TEST(CharacterSet, AddsToTheRightRowWhicheverRowWasAddedToLastAndWhereverItHasMoved) {
  SetFixture f;
  // Each character is in the row of the one before it, except the first of
  // each row. A row that the set inserts before rows it already has moves
  // those rows, among them the row last added to.
  for (const std::uint32_t character :
       {0x4E2DU, 0x4E2EU, 0x61U, 0x62U, 0x4E2FU, 0x101U, 0x102U, 0x63U, 0x4E30U, 0x1D400U, 0x1D401U, 0x103U}) {
    f.set.Add(character);
  }
  EXPECT_EQ(FromBytes(f.set), (std::set<std::uint32_t>{0x61, 0x62, 0x63, 0x101, 0x102, 0x103, 0x4E2D, 0x4E2E, 0x4E2F,
                                                       0x4E30, 0x1D400, 0x1D401}));
  EXPECT_EQ(f.set.Rows(), 4U);
  // Removes a character from the row last added to, then adds one to it again.
  f.set.Remove(0x103);
  EXPECT_FALSE(f.set.Has(0x103));
  f.set.Add(0x104);
  EXPECT_TRUE(f.set.Has(0x104));

  // A number that has no row, added after the set is cleared with no row
  // used since, or after a row was used: the set does not keep it, and
  // writes nothing.
  f.set.Clear();
  for (const std::uint32_t none : {0x110000U, 0x1100FFU, 0xFFFFFFFFU}) {
    f.set.Add(none);
  }
  EXPECT_EQ(f.set.Rows(), 0U);
  EXPECT_TRUE(f.set.Whole());
  f.set.Add(0x10FFFF);
  for (const std::uint32_t none : {0x110000U, 0x1100FFU, 0xFFFFFFFFU}) {
    f.set.Add(none);
  }
  EXPECT_EQ(FromBytes(f.set), (std::set<std::uint32_t>{0x10FFFF}));
}

TEST(CharacterSet, AddsToTheRightRowWhenRowsAreInsertedBeforeIt) {
  SetFixture f;
  // Characters in 110 rows, 86 of the Basic Multilingual Plane and 24
  // above it, drawn in an order that creates rows before those the set
  // already has and goes back and forth among them.
  std::set<std::uint32_t> given;
  std::uint32_t state = 1;
  std::size_t rowsBefore = 0;
  for (int i = 0; i < 4000; ++i) {
    state = (state * 1103515245U) + 12345U;
    const std::uint32_t pick = (state >> 16U) % 110U;
    const std::uint32_t row = pick < 86 ? 255U - (pick * 3U) : 0x100U + ((pick - 86U) * 0x60U);
    const std::uint32_t character = (row << 8U) | ((state >> 8U) & 0xFFU);
    f.set.Add(character);
    given.insert(character);
    if (f.set.Rows() != rowsBefore || i % 250 == 0) {
      ASSERT_EQ(FromBytes(f.set), given) << "after " << i + 1 << " characters";
      rowsBefore = f.set.Rows();
    }
  }
  EXPECT_EQ(FromBytes(f.set), given);
  EXPECT_EQ(f.set.Rows(), 110U);
  EXPECT_TRUE(f.set.Whole());
  for (std::size_t i = 1; i < f.set.Rows(); ++i) {
    EXPECT_LT(f.set.RowNumber(i - 1), f.set.RowNumber(i));
  }
  for (const std::uint32_t character : given) {
    EXPECT_TRUE(f.set.Has(character));
  }
  EXPECT_EQ(f.set.Count(), given.size());
}

TEST(CharacterSet, ForgetsWhereItsRowsWereWhenClearedOrRecreatedInTheSameMemory) {
  SetFixture f;
  for (const std::uint32_t character : {0x61U, 0x4E00U, 0x3042U}) {
    f.set.Add(character);
  }
  f.set.Clear();
  f.set.Add(0x4E01);
  f.set.Add(0x3043);
  f.set.Add(0x62);
  EXPECT_EQ(FromBytes(f.set), (std::set<std::uint32_t>{0x62, 0x3043, 0x4E01}));
  EXPECT_EQ(f.set.Rows(), 3U);

  // Another set in the same memory, as when a book's set is created in the
  // memory that held a chapter's set: the new set does not mistake the
  // places left there for its own.
  CharacterSet again(f.memory);
  again.Add(0x4E02);
  again.Add(0x0101);
  EXPECT_EQ(FromBytes(again), (std::set<std::uint32_t>{0x0101, 0x4E02}));

  // Memory with anything at all in it.
  std::array<std::uint8_t, kCharacterSetBytes> memory{};
  for (const std::uint8_t fill : {std::uint8_t{0x00}, std::uint8_t{0x01}, std::uint8_t{0xEE}}) {
    std::ranges::fill(memory, fill);
    CharacterSet set(memory);
    set.Add(0x4E00);
    set.Add(0x0102);
    EXPECT_EQ(FromBytes(set), (std::set<std::uint32_t>{0x0102, 0x4E00})) << "memory filled with " << int{fill};
  }
}

TEST(CharacterSet, AddsTheCharactersOfARowToThoseItHas) {
  SetFixture f;
  f.set.Add(0x0410);
  std::array<std::uint8_t, kCharacterRowBits> bits{};
  bits[0] = 0x03;   // U+0400 and U+0401.
  bits[31] = 0x80;  // U+04FF.
  f.set.AddRow(0x04, bits);
  f.set.AddRow(0x20, bits);
  f.set.AddRow(0x1100, bits);  // Past the last row: adds nothing.
  EXPECT_EQ(FromBytes(f.set), (std::set<std::uint32_t>{0x0400, 0x0401, 0x0410, 0x04FF, 0x2000, 0x2001, 0x20FF}));
  EXPECT_TRUE(f.set.Whole());
  f.set.MarkNotWhole();
  EXPECT_FALSE(f.set.Whole());
}

TEST(CharacterSet, VisitsSparseAndDenseWordsInOrderEvenWhileRemovingCharacters) {
  SetFixture f;
  const std::vector<std::uint32_t> characters = {0x10000, 0x10007, 0x10008, 0x1001F, 0x10040, 0x10041,
                                                 0x10042, 0x10043, 0x10044, 0x1005F, 0x100FF};
  for (const auto character : characters) {
    f.set.Add(character);
  }
  std::vector<std::uint32_t> seen;
  f.set.ForEachInRow(0, [&](std::uint32_t character) {
    seen.push_back(character);
    f.set.Remove(character);
  });
  EXPECT_EQ(seen, characters);
  EXPECT_EQ(f.set.Count(), 0U);
  f.set.ForEachInRow(0, [](std::uint32_t) { ADD_FAILURE(); });
  f.set.ForEachInRow(1, [](std::uint32_t) { ADD_FAILURE(); });
}

TEST(CharacterSet, RemovesACharacterAndKeepsItsRow) {
  SetFixture f;
  f.set.Add('x');
  f.set.Add('y');
  f.set.Remove('x');
  f.set.Remove(0x4E00);  // Not in the set: does nothing.
  EXPECT_FALSE(f.set.Has('x'));
  EXPECT_TRUE(f.set.Has('y'));
  f.set.Remove('y');
  EXPECT_EQ(f.set.Rows(), 1U);
  EXPECT_EQ(f.set.Count(), 0U);
}

TEST(CharacterSet, KeepsNothingInMemoryTooSmallForIt) {
  std::array<std::uint8_t, 10> memory{};
  CharacterSet set(memory);
  set.Add('a');
  EXPECT_EQ(set.Rows(), 0U);
  EXPECT_FALSE(set.Whole());
  // Room for the rows and not for their places.
  std::vector<std::uint8_t> rowsOnly(kCharacterSetBytes - 1);
  CharacterSet rowsAlone(rowsOnly);
  rowsAlone.Add('a');
  rowsAlone.Add(0x1D400);
  EXPECT_EQ(rowsAlone.Rows(), 0U);
  EXPECT_FALSE(rowsAlone.Whole());
}

}  // namespace
