#include "layout/font_coverage.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "byte_map_fakes.h"
#include "draw/font.h"
#include "epub/character_set.h"
#include "font_image.h"

namespace {

using bn::epub::CharacterSet;
using bn::layout::CharactersFound;
using bn::layout::FontCoverage;
using bn::test::Block;
using bn::test::EmptyFace;
using bn::test::FontImageBytes;
using bn::test::ImageFace;

// An image of two faces: the serif's regular face has a, b and e acute, and the
// sans's regular face has c and a Chinese character.
std::vector<std::uint8_t> TwoFaces() {
  ImageFace serif = EmptyFace(0, 0);
  ImageFace sans = EmptyFace(1, 0);
  for (const std::uint32_t character : {std::uint32_t{'a'}, std::uint32_t{'b'}, std::uint32_t{0x00E9}}) {
    serif.glyphs[character] = Block(40, 8, 10);
  }
  for (const std::uint32_t character : {std::uint32_t{'c'}, std::uint32_t{0x4E2D}}) {
    sans.glyphs[character] = Block(40, 8, 10);
  }
  return FontImageBytes({serif, sans});
}

std::set<std::uint32_t> Listed(const CharacterSet& set) {
  std::set<std::uint32_t> characters;
  for (std::size_t row = 0; row < set.Rows(); ++row) {
    for (std::uint32_t i = 0; i < 256; ++i) {
      if (((std::uint32_t{set.RowBits(row)[i / 8]} >> (i % 8)) & 1U) != 0) {
        characters.insert((set.RowNumber(row) << 8U) + i);
      }
    }
  }
  return characters;
}

struct CoverageFixture {
  CoverageFixture() {
    // Characters that a page draws, of which no face has d or U+4E00. Also a
    // line's end, a Latin-1 control character and a soft hyphen, which are
    // never drawn, and an empty row, whose one character the fixture removes.
    for (const std::uint32_t character :
         {std::uint32_t{'a'}, std::uint32_t{'c'}, std::uint32_t{'d'}, std::uint32_t{0x00E9}, std::uint32_t{0x4E00},
          std::uint32_t{'\n'}, std::uint32_t{0x0085}, std::uint32_t{0x00AD}, std::uint32_t{0x2000}}) {
      set.Add(character);
    }
    set.Remove(0x2000);
  }
  std::array<std::uint8_t, bn::epub::kCharacterSetBytes> memory{};
  CharacterSet set{memory};
  FontCoverage coverage;
};

TEST(FontCoverage, CountsTheCharactersAPageDrawsThatNoFaceHas) {
  CoverageFixture f;
  const std::vector<std::uint8_t> image = TwoFaces();
  bn::draw::FontImage fonts;
  ASSERT_EQ(fonts.Open(image), bn::draw::FontStatus::kOk);
  f.coverage.Begin(f.set, fonts);
  std::size_t steps = 0;
  while (f.coverage.Step()) {
    ++steps;
  }
  EXPECT_EQ(f.coverage.Counted(), 5U);
  EXPECT_EQ(f.coverage.Lacking(), 2U);
  EXPECT_FALSE(f.coverage.FacesUnread());
  EXPECT_EQ(Listed(f.set), (std::set<std::uint32_t>{'d', 0x4E00}));
  // Each step works on one row, apart from a step that moves on to a face. The
  // steps remove the characters that do not count from the set's three rows
  // (Latin-1, U+4E00 and the empty one), look at each row in each of the two
  // faces, and move on to each face.
  EXPECT_EQ(steps, (3U * 3U) + 2U);
  EXPECT_FALSE(f.coverage.Step()) << "the work is over";
}

TEST(FontCoverage, HoldsOneFaceAtATimeOfAnImageReadThroughAMap) {
  CoverageFixture f;
  const std::vector<std::uint8_t> image = TwoFaces();
  bn::test::CopyingByteMap map(image);
  bn::draw::FontImage fonts;
  ASSERT_EQ(fonts.Open(map), bn::draw::FontStatus::kOk);
  f.coverage.Begin(f.set, fonts);
  while (f.coverage.Step()) {
    EXPECT_LE(fonts.Held(), 1U);
  }
  EXPECT_EQ(fonts.Held(), 0U) << "releases the last face";
  EXPECT_EQ(f.coverage.Lacking(), 2U);
  EXPECT_FALSE(f.coverage.FacesUnread());
}

TEST(FontCoverage, ReportsWhenAFaceCouldNotBeRead) {
  CoverageFixture f;
  const std::vector<std::uint8_t> image = TwoFaces();
  // Room for the image's header and records, but not for any face's glyphs.
  bn::test::CopyingByteMap map(image, 200);
  bn::draw::FontImage fonts;
  ASSERT_EQ(fonts.Open(map), bn::draw::FontStatus::kOk);
  f.coverage.Begin(f.set, fonts);
  while (f.coverage.Step()) {
  }
  EXPECT_TRUE(f.coverage.FacesUnread());
  EXPECT_EQ(f.coverage.Lacking(), f.coverage.Counted()) << "found no character in any face";
}

TEST(FontCoverage, CountsEveryCharacterAsLackingWithoutAnImage) {
  CoverageFixture f;
  bn::draw::FontImage fonts;  // Not open: no faces.
  f.coverage.Begin(f.set, fonts);
  while (f.coverage.Step()) {
  }
  EXPECT_EQ(f.coverage.Counted(), 5U);
  EXPECT_EQ(f.coverage.Lacking(), 5U);
}

TEST(FontCoverage, CountsNoControlCharacterOrCharacterThatIsNeverDrawn) {
  EXPECT_TRUE(FontCoverage::Counts(' '));
  EXPECT_TRUE(FontCoverage::Counts('~'));
  EXPECT_TRUE(FontCoverage::Counts(0x00A0));
  EXPECT_TRUE(FontCoverage::Counts(0x1D400));
  EXPECT_FALSE(FontCoverage::Counts('\n'));
  EXPECT_FALSE(FontCoverage::Counts('\t'));
  EXPECT_FALSE(FontCoverage::Counts(0x7F));
  EXPECT_FALSE(FontCoverage::Counts(0x9F));
  EXPECT_FALSE(FontCoverage::Counts(0x00AD));
  EXPECT_FALSE(FontCoverage::Counts(0x200B));
  EXPECT_FALSE(FontCoverage::Counts(0xFEFF));
}

TEST(FontCoverage, SummarizesABooksCharactersAsTheImportCheckReportsThem) {
  std::array<char, bn::layout::kMostCharactersSaid> room{};
  const auto found = [](std::uint32_t count, std::size_t rows, bool fonts, std::uint32_t counted,
                        std::uint32_t lacking) {
    return CharactersFound{.count = count,
                           .rows = rows,
                           .whole = true,
                           .fonts = fonts,
                           .counted = counted,
                           .lacking = lacking,
                           .facesUnread = false};
  };
  EXPECT_EQ(bn::layout::SayCharacters(found(158, 9, false, 0, 0), room), "characters: 158 in 9 rows.");
  EXPECT_EQ(bn::layout::SayCharacters(found(1, 1, false, 0, 0), room), "characters: 1 in 1 row.");
  EXPECT_EQ(bn::layout::SayCharacters(found(158, 9, true, 150, 2), room),
            "characters: 158 in 9 rows; 150 drawn, 2 of them in no face of the fonts.");
  EXPECT_EQ(bn::layout::SayCharacters({.count = 4382,
                                       .rows = 120,
                                       .whole = false,
                                       .fonts = true,
                                       .counted = 4380,
                                       .lacking = 4380,
                                       .facesUnread = true},
                                      room),
            "characters: 4382 in 120 rows, and more with no room; 4380 drawn, 4380 of them in no face of the fonts, "
            "whose faces were not all read.");
}

}  // namespace
