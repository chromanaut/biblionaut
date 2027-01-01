#include "draw/face_plan.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <span>
#include <vector>

#include "core/checksum.h"
#include "core/endian.h"
#include "draw/kerning_table.h"

namespace {

using bn::core::Crc32;
using bn::draw::FacePlan;
using bn::draw::KerningTable;

constexpr std::array<std::uint8_t, 1> kFont = {'F'};

void Append(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
  bytes.resize(bytes.size() + 4);
  bn::core::StoreLe32(bytes, bytes.size() - 4, value);
}

// Returns the image of a plan for `characters`, which must be in ascending
// order. The plan has no ligatures and no kerning.
std::vector<std::uint8_t> PlanOf(std::span<const std::uint32_t> characters) {
  const auto count = static_cast<std::uint32_t>(characters.size());
  std::vector<std::uint8_t> bytes;
  for (const auto value : {FacePlan::kMagic, Crc32(kFont), count, count + 1U, 0U}) {
    Append(bytes, value);
  }
  for (const auto character : characters) {
    Append(bytes, character);
  }
  std::vector<std::uint8_t> glyphs;
  for (std::uint32_t glyph = 0; glyph <= count; ++glyph) {
    Append(glyphs, glyph);
  }
  bytes.insert(bytes.end(), glyphs.begin(), glyphs.end());
  // An empty kerning index: after the checksums, the member counts, the row and
  // column counts, the units per em, the size mask, and one row start.
  std::vector<std::uint8_t> kerning;
  for (const auto value : {KerningTable::kMagic, Crc32(kFont), Crc32(glyphs), 0U, 0U, 1000U, 0U, 0U, 0U, 0U}) {
    Append(kerning, value);
  }
  Append(kerning, Crc32(kerning));
  bytes.insert(bytes.end(), kerning.begin(), kerning.end());
  Append(bytes, Crc32(bytes));
  return bytes;
}

// Looks up every character below `end`, and expects its position in
// `characters`, counted from 1, or 0 if it is not there.
void ExpectFindsEach(std::span<const std::uint32_t> characters, std::uint32_t end) {
  const auto image = PlanOf(characters);
  FacePlan plan;
  ASSERT_TRUE(plan.Bind(kFont, image));
  for (std::uint32_t code = 0; code < end; ++code) {
    const auto found = std::ranges::find(characters, code);
    const auto place = static_cast<std::size_t>(found - characters.begin());
    EXPECT_EQ(plan.Index(code), found == characters.end() ? 0 : place + 1) << code;
  }
  EXPECT_EQ(plan.Index(FacePlan::kUnencoded), 0U);
}

// Returns the characters from `first` through `last`.
std::vector<std::uint32_t> Characters(std::uint32_t first, std::uint32_t last) {
  std::vector<std::uint32_t> characters(last - first + 1);
  std::ranges::iota(characters, first);
  return characters;
}

TEST(FacePlan, FindsEveryCharacterWhateverTheFontListsBeforeTheSpace) {
  auto characters = Characters(' ', '~');
  characters.insert(characters.end(), {0xA0, 0xE9, 0x100});
  ExpectFindsEach(characters, 0x120);
  characters.insert(characters.begin(), {0x00, 0x0D});
  ExpectFindsEach(characters, 0x120);
}

TEST(FacePlan, FindsEveryCharacterOfAFontWithoutAllOfAscii) {
  auto characters = Characters(' ', '~');
  std::erase(characters, std::uint32_t{'q'});
  ExpectFindsEach(characters, 0x80);
  std::erase(characters, std::uint32_t{' '});
  ExpectFindsEach(characters, 0x80);
  ExpectFindsEach(Characters('a', 'z'), 0x80);
  ExpectFindsEach({}, 0x80);
}

}  // namespace
