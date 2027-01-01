#include "draw/font.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "byte_map_fakes.h"
#include "core/byte_map.h"
#include "font_image.h"
#include "outline_image.h"

namespace {

using bn::draw::Face;
using bn::draw::FaceRole;
using bn::draw::FontImage;
using bn::draw::FontStatus;
using bn::draw::Glyph;
using bn::draw::kBold;
using bn::draw::kItalic;
using bn::test::Block;
using bn::test::FontImageBytes;
using bn::test::ImageFace;
using bn::test::ImageFacePlaces;
using bn::test::ImageGlyph;
using bn::test::ImageLines;
using bn::test::PutLe16;
using bn::test::PutLe32;

// Returns a face with the letters a to e, a space, and é. Its kerning moves b
// one pixel closer after a, moves c half a pixel away after a, and moves b two
// pixels closer after d. Its three ligatures reuse the glyphs of characters: é
// replaces c, d, and e, a replaces c and d where no e follows, and the space
// replaces two e's.
ImageFace SmallFace(std::uint8_t role = 0, std::uint8_t style = 0, std::uint16_t size = 20) {
  ImageFace face = bn::test::EmptyFace(role, style, size);
  face.glyphs[' '] = bn::test::Blank(20);
  for (std::uint32_t letter = 'a'; letter <= 'e'; ++letter) {
    face.glyphs[letter] = Block(static_cast<std::uint16_t>(40 + letter - 'a'), 9, 10);
  }
  face.glyphs[0xE9] = Block(44, 9, 14, 2);
  face.kerning[{'a', 'b'}] = -4;
  face.kerning[{'a', 'c'}] = 2;
  face.kerning[{'d', 'b'}] = -8;
  face.ligatures = {{.letters = {'c', 'd', 'e'}, .glyph = 0xE9, .extra = -1},
                    {.letters = {'c', 'd'}, .glyph = 'a', .extra = -1},
                    {.letters = {'e', 'e'}, .glyph = ' ', .extra = -1}};
  return face;
}

// Calls every query of an open image, and reads every byte that the queries
// return. If `image` is exactly as long as its memory, the sanitizer catches a
// read outside it. Returns whether everything returned lies inside the image.
bool EverythingLiesInside(const FontImage& fonts, std::span<const std::uint8_t> image) {
  const auto inside = [&](const Glyph& glyph) {
    if (glyph.picture.size() != bn::draw::PictureBytes(glyph.width, glyph.height)) {
      return false;
    }
    if (!glyph.picture.empty() && (glyph.picture.data() < image.data() ||
                                   glyph.picture.data() + glyph.picture.size() > image.data() + image.size())) {
      return false;
    }
    std::uint32_t ink = 0;
    for (std::uint32_t y = 0; y < glyph.height; ++y) {
      for (std::uint32_t x = 0; x < glyph.width; ++x) {
        ink += glyph.Ink(x, y);
      }
    }
    return ink <= 3U * glyph.width * glyph.height;
  };
  for (std::size_t i = 0; i < fonts.Faces(); ++i) {
    const Face face = fonts.FaceAt(i);
    if (!face.Valid()) {
      return false;
    }
    static_cast<void>(face.Role());
    static_cast<void>(face.Style());
    static_cast<void>(face.Size());
    static_cast<void>(face.Ascent());
    static_cast<void>(face.Descent());
    static_cast<void>(face.LineHeight());
    static_cast<void>(face.XHeight());
    static_cast<void>(fonts.Lines(face));
    Glyph glyph;
    for (std::uint32_t codePoint = 0; codePoint < 0x200; ++codePoint) {
      if (face.Find(codePoint, glyph) && !inside(glyph)) {
        return false;
      }
      if (face.LastSteps() > Face::kMostSteps) {
        return false;
      }
    }
    std::vector<Glyph> first;
    for (std::uint32_t index = 0; index < face.Glyphs() && index < 64; ++index) {
      if (face.GlyphAt(index, glyph)) {
        if (!inside(glyph)) {
          return false;
        }
        first.push_back(glyph);
      }
    }
    if (face.Missing(glyph) && !inside(glyph)) {
      return false;
    }
    // Each pair reads one byte of the kerning table.
    static_cast<void>(face.KernFirsts());
    static_cast<void>(face.KernSeconds());
    int kerned = 0;
    for (const Glyph& one : first) {
      for (const Glyph& other : first) {
        kerned += face.Kern(one, other);
      }
    }
    static_cast<void>(kerned);
    // Try every sequence of two or three of the first ten glyphs.
    static_cast<void>(face.Ligatures());
    const std::size_t some = std::min<std::size_t>(first.size(), 10);
    for (std::size_t a = 0; a < some; ++a) {
      for (std::size_t b = 0; b < some; ++b) {
        for (std::size_t c = 0; c < some; ++c) {
          const std::array<Glyph, 3> three = {first[a], first[b], first[c]};
          Glyph ligature;
          const std::size_t stands = face.Ligature(three, ligature);
          if (stands > 3 || stands == 1 || (stands != 0 && !inside(ligature))) {
            return false;
          }
        }
      }
    }
  }
  return true;
}

TEST(FontImage, IsNotOpenUntilItIsOpened) {
  const FontImage fonts;
  EXPECT_EQ(fonts.Status(), FontStatus::kNotOpen);
  EXPECT_EQ(fonts.Faces(), 0U);
  EXPECT_FALSE(fonts.FaceAt(0).Valid());
  EXPECT_FALSE(fonts.Find(FaceRole::kSerif, 0, 20).Valid());
  EXPECT_STREQ(bn::draw::FontStatusName(FontStatus::kNotOpen), "not open");
  EXPECT_STREQ(bn::draw::FontStatusName(FontStatus::kOk), "ok");
  EXPECT_STREQ(bn::draw::FontStatusName(FontStatus::kBadImage), "bad image");
}

TEST(FontImage, ReturnsEachFaceWithItsNumbers) {
  ImageFace serif = SmallFace(0, 0, 20);
  serif.ascent = 17;
  serif.descent = 6;
  serif.lineHeight = 25;
  serif.xHeight = 11;
  const std::vector<std::uint8_t> image =
      FontImageBytes({serif, SmallFace(1, kBold | kItalic, 26), SmallFace(3, 0, 20)});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  ASSERT_EQ(fonts.Faces(), 3U);

  const Face first = fonts.FaceAt(0);
  ASSERT_TRUE(first.Valid());
  EXPECT_EQ(first.Role(), FaceRole::kSerif);
  EXPECT_EQ(first.Style(), 0);
  EXPECT_EQ(first.Size(), 20);
  EXPECT_EQ(first.Ascent(), 17);
  EXPECT_EQ(first.Descent(), 6);
  EXPECT_EQ(first.LineHeight(), 25);
  EXPECT_EQ(first.XHeight(), 11);
  EXPECT_EQ(first.Glyphs(), 8U);  // The missing glyph, a space, five letters, and é.

  const Face second = fonts.FaceAt(1);
  EXPECT_EQ(second.Role(), FaceRole::kSans);
  EXPECT_EQ(second.Style(), kBold | kItalic);
  EXPECT_EQ(second.Size(), 26);
  EXPECT_EQ(fonts.FaceAt(2).Role(), FaceRole::kFallback);
  EXPECT_FALSE(fonts.FaceAt(3).Valid());
}

TEST(FontCatalog, MatchesBitmapAndOutlineFamiliesIndependentlyOfRecordOrder) {
  const bn::test::ImageOutlines first;
  bn::test::ImageOutlines second;
  second.capHeight = 650;
  const auto bytes =
      bn::test::WithOutlines(FontImageBytes({SmallFace(), SmallFace(), SmallFace(0, kBold)}), {second, first});
  FontImage image;
  ASSERT_EQ(image.Open(bytes), FontStatus::kOk);
  constexpr std::array<std::uint8_t, 5> kFamilies{0, 1, 0, 1, 0};
  const bn::draw::FontCatalog catalog(image, kFamilies);
  constexpr bn::draw::FamilyId kOther{FaceRole::kSerif, 1};
  EXPECT_FALSE(catalog.Find({kOther, kBold}, 20).Valid());
  const auto regular = catalog.Nearest({kOther, kBold}, 20);
  ASSERT_TRUE(regular.Valid());
  EXPECT_EQ(regular.Style(), 0);
  EXPECT_EQ(catalog.NearestOutlines({kOther, kItalic}).CapHeight(), 650);
  EXPECT_EQ(catalog.FindOutlines({{FaceRole::kSerif}, 0}).CapHeight(), 700);
  EXPECT_FALSE(catalog.NearestOutlines({{FaceRole::kSerif, 2}, 0}).Valid());

  const bn::draw::FontCatalog shortTable(image, std::span(kFamilies).first(3));
  EXPECT_FALSE(shortTable.Find({kOther, 0}, 20).Valid());
  EXPECT_FALSE(shortTable.FindOutlines({kOther, 0}).Valid());
  std::array<std::uint16_t, 4> sizes{};
  EXPECT_EQ(shortTable.Sizes(kOther, sizes), 0U);
}

TEST(FontImage, FindsAFaceByItsRoleStyleAndSize) {
  const std::vector<std::uint8_t> image =
      FontImageBytes({SmallFace(0, 0, 20), SmallFace(0, kItalic, 20), SmallFace(0, 0, 26), SmallFace(1, 0, 20),
                      SmallFace(2, kBold, 20)});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);

  const Face italic = fonts.Find(FaceRole::kSerif, kItalic, 20);
  ASSERT_TRUE(italic.Valid());
  EXPECT_EQ(italic.Style(), kItalic);
  EXPECT_EQ(fonts.Find(FaceRole::kSerif, 0, 26).Size(), 26);
  EXPECT_EQ(fonts.Find(FaceRole::kMono, kBold, 20).Role(), FaceRole::kMono);
  EXPECT_FALSE(fonts.Find(FaceRole::kSerif, kBold, 20).Valid());
  EXPECT_FALSE(fonts.Find(FaceRole::kSerif, 0, 21).Valid());
  EXPECT_FALSE(fonts.Find(FaceRole::kFallback, 0, 20).Valid());
}

TEST(FontImage, ReturnsTheNearestStyleARoleHas) {
  // At size 20, the serif role has all four styles, the sans role has regular
  // and bold, and the monospace role has only italic. At size 26, the serif
  // role has every style except bold italic, and the sans role has only
  // regular.
  const std::vector<std::uint8_t> image =
      FontImageBytes({SmallFace(0, 0), SmallFace(0, kBold), SmallFace(0, kItalic), SmallFace(0, kBold | kItalic),
                      SmallFace(1, 0), SmallFace(1, kBold), SmallFace(2, kItalic), SmallFace(0, kItalic, 26),
                      SmallFace(0, kBold, 26), SmallFace(0, 0, 26), SmallFace(1, 0, 26)});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);

  EXPECT_EQ(fonts.Nearest(FaceRole::kSerif, kBold | kItalic, 20).Style(), kBold | kItalic);
  EXPECT_EQ(fonts.Nearest(FaceRole::kSerif, kItalic, 20).Style(), kItalic);
  // Without bold italic, bold is the nearest. Without italic, regular is the
  // nearest.
  EXPECT_EQ(fonts.Nearest(FaceRole::kSans, kBold | kItalic, 20).Style(), kBold);
  EXPECT_EQ(fonts.Nearest(FaceRole::kSans, kItalic, 20).Style(), 0);
  EXPECT_TRUE(fonts.Nearest(FaceRole::kSans, kItalic, 20).Valid());
  // Without bold italic and bold, italic is the nearest.
  EXPECT_EQ(fonts.Nearest(FaceRole::kMono, kBold | kItalic, 20).Style(), kItalic);
  // Bold is nearer to bold italic than italic is. Without either, regular is
  // the nearest.
  EXPECT_EQ(fonts.Nearest(FaceRole::kSerif, kBold | kItalic, 26).Style(), kBold);
  EXPECT_EQ(fonts.Nearest(FaceRole::kSerif, kBold | kItalic, 26).Size(), 26);
  EXPECT_TRUE(fonts.Nearest(FaceRole::kSans, kBold | kItalic, 26).Valid());
  EXPECT_EQ(fonts.Nearest(FaceRole::kSans, kBold | kItalic, 26).Style(), 0);
  EXPECT_TRUE(fonts.Nearest(FaceRole::kSans, kBold, 26).Valid());
  // Italic is not a substitute for bold.
  EXPECT_FALSE(fonts.Nearest(FaceRole::kMono, kBold, 20).Valid());
  EXPECT_FALSE(fonts.Nearest(FaceRole::kFallback, 0, 20).Valid());
  EXPECT_FALSE(fonts.Nearest(FaceRole::kSerif, 0, 30).Valid());
}

TEST(Face, FindsAGlyphByItsCodePoint) {
  const std::vector<std::uint8_t> image = FontImageBytes({SmallFace()});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  const Face face = fonts.FaceAt(0);

  Glyph glyph;
  ASSERT_TRUE(face.Find('c', glyph));
  EXPECT_EQ(glyph.advance, 42);
  EXPECT_EQ(glyph.width, 9);
  EXPECT_EQ(glyph.height, 10);
  EXPECT_EQ(glyph.left, 0);
  EXPECT_EQ(glyph.top, 10);
  EXPECT_EQ(glyph.index, 4U);  // After the missing glyph, the space, a, and b.
  EXPECT_EQ(glyph.picture.size(), bn::draw::PictureBytes(9, 10));

  ASSERT_TRUE(face.Find(0xE9, glyph));
  EXPECT_EQ(glyph.advance, 44);
  EXPECT_EQ(glyph.height, 14);

  ASSERT_TRUE(face.Find(' ', glyph));
  EXPECT_EQ(glyph.advance, 20);
  EXPECT_TRUE(glyph.picture.empty());

  for (const std::uint32_t lacking : {0U, 0x1FU, 0x21U, 0x60U, 0x66U, 0xE8U, 0xEAU, 0x10FFFFU, 0xFFFFFFFFU}) {
    EXPECT_FALSE(face.Find(lacking, glyph)) << lacking;
  }
}

TEST(Face, ReturnsAPicturesInkOnePixelAtATime) {
  ImageFace face;
  // The ink levels repeat from 0 to 3, and the rows of three pixels do not end
  // at byte boundaries.
  face.glyphs['x'] = ImageGlyph{.advance = 12,
                                .width = 3,
                                .height = 3,
                                .left = -1,
                                .top = 3,
                                .ink = {0, 1, 2, 3, 0, 1, 2, 3, 3},
                                .leftMoved = 0,
                                .rightMoved = 0};
  face.glyphs['y'] = Block(8, 2, 2, 3);
  const std::vector<std::uint8_t> image = FontImageBytes({face});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);

  Glyph glyph;
  ASSERT_TRUE(fonts.FaceAt(0).Find('x', glyph));
  EXPECT_EQ(glyph.left, -1);
  ASSERT_EQ(glyph.picture.size(), 3U);  // 18 bits.
  const std::vector<std::uint8_t> wanted = {0, 1, 2, 3, 0, 1, 2, 3, 3};
  for (std::uint32_t y = 0; y < 3; ++y) {
    for (std::uint32_t x = 0; x < 3; ++x) {
      EXPECT_EQ(glyph.Ink(x, y), wanted[(y * 3) + x]) << x << "," << y;
    }
  }
  // The bitmap of the next glyph begins at a new byte.
  ASSERT_TRUE(fonts.FaceAt(0).Find('y', glyph));
  EXPECT_EQ(glyph.Ink(0, 0), 3);
  EXPECT_EQ(glyph.Ink(1, 1), 3);
}

TEST(Face, ReportsHowFarAGlyphsSidesWereMovedToAlignItsStems) {
  ImageFace face;
  face.glyphs['n'] = Block(40, 8, 9);
  face.glyphs['n'].leftMoved = -9;
  face.glyphs['n'].rightMoved = 40;
  face.glyphs['l'] = Block(20, 3, 12);
  face.glyphs['l'].leftMoved = -128;
  face.glyphs['l'].rightMoved = 127;
  face.glyphs['o'] = Block(36, 8, 9);
  const std::vector<std::uint8_t> image = FontImageBytes({face});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);

  Glyph glyph;
  ASSERT_TRUE(fonts.FaceAt(0).Find('n', glyph));
  EXPECT_EQ(glyph.leftMoved, -9);
  EXPECT_EQ(glyph.rightMoved, 40);
  ASSERT_TRUE(fonts.FaceAt(0).Find('l', glyph));
  EXPECT_EQ(glyph.leftMoved, -128);
  EXPECT_EQ(glyph.rightMoved, 127);
  // A glyph with no stems, or whose stems the tool did not align.
  ASSERT_TRUE(fonts.FaceAt(0).Find('o', glyph));
  EXPECT_EQ(glyph.leftMoved, 0);
  EXPECT_EQ(glyph.rightMoved, 0);
}

TEST(Face, ReadsGlyphsWhoseRecordsStoreNoMovesAsUnmoved) {
  // A glyph record has 14 bytes in a face that stores moves, and 12 bytes in a
  // face that does not.
  ImageFace moved;
  moved.glyphs['n'] = Block(40, 8, 9);
  moved.glyphs['n'].leftMoved = 12;
  moved.glyphs['o'] = Block(36, 8, 9);
  ImageFace still = SmallFace(1);
  std::vector<ImageFacePlaces> places;
  const std::vector<std::uint8_t> image = FontImageBytes({moved, still}, &places);
  EXPECT_EQ(places[0].glyphBytes, 14U);
  EXPECT_EQ(places[1].glyphBytes, 12U);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  Glyph glyph;
  ASSERT_TRUE(fonts.FaceAt(0).Find('o', glyph));
  EXPECT_EQ(glyph.advance, 36);
  ASSERT_TRUE(fonts.FaceAt(1).Find('c', glyph));
  EXPECT_EQ(glyph.leftMoved, 0);
  EXPECT_EQ(glyph.rightMoved, 0);
  EXPECT_TRUE(EverythingLiesInside(fonts, image));

  // Any other value for the moves in a face record is invalid.
  for (const std::uint8_t says : {std::uint8_t{2}, std::uint8_t{0xFF}}) {
    std::vector<std::uint8_t> spoiled = image;
    spoiled[places[1].record + 43] = says;
    EXPECT_EQ(fonts.Open(spoiled), FontStatus::kBadImage) << unsigned{says};
  }
  // If a face claims moves that it lacks, FontImage reads its 12-byte records
  // as 14-byte records. It must not read outside the image.
  std::vector<std::uint8_t> longer = FontImageBytes({still}, &places);
  longer[places[0].record + 43] = 1;
  if (fonts.Open(longer) == FontStatus::kOk) {
    EXPECT_TRUE(EverythingLiesInside(fonts, longer));
  }
}

TEST(Face, KernsTwoConsecutiveGlyphsOfItsOwn) {
  std::vector<ImageFacePlaces> places;
  const std::vector<std::uint8_t> image = FontImageBytes({SmallFace()}, &places);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  const Face face = fonts.FaceAt(0);
  // The first glyphs of the pairs are a and d, and the second glyphs are b and
  // c. Each side therefore has two classes.
  EXPECT_EQ(face.KernFirsts(), 2);
  EXPECT_EQ(face.KernSeconds(), 2);
  EXPECT_EQ(face.KerningBytes(), 4U);
  EXPECT_EQ(places[0].kernFirsts * places[0].kernSeconds, 4U);

  const auto glyph = [&](std::uint32_t codePoint) {
    Glyph found;
    EXPECT_TRUE(face.Find(codePoint, found)) << codePoint;
    return found;
  };
  EXPECT_EQ(glyph('a').kernFirst, 1);
  EXPECT_EQ(glyph('d').kernFirst, 2);
  EXPECT_EQ(glyph('b').kernSecond, 1);
  EXPECT_EQ(glyph('c').kernSecond, 2);
  EXPECT_EQ(glyph('e').kernFirst, 0);
  EXPECT_EQ(glyph('a').kernSecond, 0);

  EXPECT_EQ(face.Kern(glyph('a'), glyph('b')), -4);
  EXPECT_EQ(face.Kern(glyph('a'), glyph('c')), 2);
  EXPECT_EQ(face.Kern(glyph('d'), glyph('b')), -8);
  // Both glyphs have kerning, but not as this pair.
  EXPECT_EQ(face.Kern(glyph('d'), glyph('c')), 0);
  // The reverse of a pair is another pair.
  EXPECT_EQ(face.Kern(glyph('b'), glyph('a')), 0);
  EXPECT_EQ(face.Kern(glyph('c'), glyph('a')), 0);
  // Glyphs without kerning: a letter, the space, and the missing glyph.
  EXPECT_EQ(face.Kern(glyph('e'), glyph('b')), 0);
  EXPECT_EQ(face.Kern(glyph('a'), glyph('e')), 0);
  EXPECT_EQ(face.Kern(glyph('a'), glyph(' ')), 0);
  Glyph missing;
  ASSERT_TRUE(face.Missing(missing));
  EXPECT_EQ(face.Kern(glyph('a'), missing), 0);
  EXPECT_EQ(face.Kern(missing, glyph('b')), 0);
  EXPECT_EQ(face.Kern(glyph('a'), glyph('a')), 0);
}

TEST(Face, KernsNoGlyphThatIsNotItsOwn) {
  // Two faces kern the same pairs by different amounts, and a third has no
  // kerning.
  ImageFace other = SmallFace(1);
  other.kerning[{'a', 'b'}] = 12;
  ImageFace plain = SmallFace(2);
  plain.kerning.clear();
  const std::vector<std::uint8_t> image = FontImageBytes({SmallFace(), other, plain});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  const Face serif = fonts.FaceAt(0);
  const Face sans = fonts.FaceAt(1);
  const Face mono = fonts.FaceAt(2);
  Glyph serifA;
  Glyph serifB;
  Glyph sansA;
  Glyph sansB;
  ASSERT_TRUE(serif.Find('a', serifA));
  ASSERT_TRUE(serif.Find('b', serifB));
  ASSERT_TRUE(sans.Find('a', sansA));
  ASSERT_TRUE(sans.Find('b', sansB));
  EXPECT_EQ(serifA.face, 0);
  EXPECT_EQ(sansA.face, 1);
  EXPECT_EQ(serif.Kern(serifA, serifB), -4);
  EXPECT_EQ(sans.Kern(sansA, sansB), 12);
  // One glyph from each face, and then two glyphs from the other face.
  EXPECT_EQ(serif.Kern(serifA, sansB), 0);
  EXPECT_EQ(serif.Kern(sansA, serifB), 0);
  EXPECT_EQ(sans.Kern(serifA, sansB), 0);
  EXPECT_EQ(sans.Kern(serifA, serifB), 0);
  EXPECT_EQ(serif.Kern(sansA, sansB), 0);

  EXPECT_EQ(mono.KernFirsts(), 0);
  EXPECT_EQ(mono.KernSeconds(), 0);
  EXPECT_EQ(mono.KerningBytes(), 0U);
  Glyph monoA;
  Glyph monoB;
  ASSERT_TRUE(mono.Find('a', monoA));
  ASSERT_TRUE(mono.Find('b', monoB));
  EXPECT_EQ(monoA.kernFirst, 0);
  EXPECT_EQ(mono.Kern(monoA, monoB), 0);
  EXPECT_EQ(Face().Kern(serifA, serifB), 0);
}

TEST(Face, KernsNothingByAClassItsTableLacks) {
  std::vector<ImageFacePlaces> places;
  const std::vector<std::uint8_t> good = FontImageBytes({SmallFace()}, &places);
  // The records of a and b follow those of the missing glyph and the space.
  const std::size_t a = places[0].glyphs + (std::size_t{2} * places[0].glyphBytes);
  const std::size_t b = places[0].glyphs + (std::size_t{3} * places[0].glyphBytes);
  for (const std::uint8_t spoiled : {std::uint8_t{3}, std::uint8_t{4}, std::uint8_t{0x80}, std::uint8_t{0xFF}}) {
    // The ligatures and the bitmaps follow the kerning table, so the sanitizer
    // would not catch a read past the end of the table. Such a read would
    // return one of their bytes.
    std::vector<std::uint8_t> image = good;
    image[a + 6] = spoiled;
    FontImage fonts;
    ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
    Face face = fonts.FaceAt(0);
    Glyph first;
    Glyph second;
    ASSERT_TRUE(face.Find('a', first));
    ASSERT_TRUE(face.Find('b', second));
    EXPECT_EQ(first.kernFirst, spoiled);
    EXPECT_EQ(face.Kern(first, second), 0) << static_cast<int>(spoiled);

    image = good;
    image[b + 7] = spoiled;
    ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
    face = fonts.FaceAt(0);
    ASSERT_TRUE(face.Find('a', first));
    ASSERT_TRUE(face.Find('b', second));
    EXPECT_EQ(face.Kern(first, second), 0) << static_cast<int>(spoiled);
  }
  // A class that the table has is valid.
  std::vector<std::uint8_t> image = good;
  image[a + 6] = 2;  // The class of d.
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  const Face face = fonts.FaceAt(0);
  Glyph first;
  Glyph second;
  ASSERT_TRUE(face.Find('a', first));
  ASSERT_TRUE(face.Find('b', second));
  EXPECT_EQ(face.Kern(first, second), -8);
}

// Returns the face's glyphs for `text`, where each byte is one character.
std::vector<Glyph> GlyphsOf(const Face& face, const std::string& text) {
  std::vector<Glyph> glyphs;
  for (const char letter : text) {
    Glyph glyph;
    EXPECT_TRUE(face.Find(static_cast<std::uint8_t>(letter), glyph)) << letter;
    glyphs.push_back(glyph);
  }
  return glyphs;
}

TEST(Face, KeepsKerningAndLigaturesInsideOneImageEvenWhenFaceNumbersMatch) {
  const auto first = FontImageBytes({SmallFace()});
  const auto second = FontImageBytes({SmallFace()});
  FontImage a;
  FontImage b;
  ASSERT_EQ(a.Open(first), FontStatus::kOk);
  ASSERT_EQ(b.Open(second), FontStatus::kOk);
  const auto face = a.FaceAt(0);
  const auto other = b.FaceAt(0);
  const auto own = GlyphsOf(face, "ab");
  const auto foreign = GlyphsOf(other, "ab");
  ASSERT_EQ(own[0].face, foreign[0].face);
  EXPECT_EQ(face.Kern(own[0], own[1]), -4);
  EXPECT_EQ(face.Kern(own[0], foreign[1]), 0);
  EXPECT_EQ(face.Kern(foreign[0], own[1]), 0);
  Glyph joined;
  auto letters = GlyphsOf(face, "cde");
  ASSERT_EQ(face.Ligature(letters, joined), 3U);
  letters[2] = GlyphsOf(other, "e").front();
  EXPECT_EQ(face.Ligature(letters, joined), 2U);
  letters[1] = GlyphsOf(other, "d").front();
  EXPECT_EQ(face.Ligature(letters, joined), 0U);
}

TEST(Face, DrawsOneGlyphInPlaceOfTwoOrThreeConsecutiveOnes) {
  const std::vector<std::uint8_t> image = FontImageBytes({SmallFace()});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  const Face face = fonts.FaceAt(0);
  EXPECT_EQ(face.Ligatures(), 3);
  Glyph accented;
  Glyph a;
  Glyph space;
  ASSERT_TRUE(face.Find(0xE9, accented));
  ASSERT_TRUE(face.Find('a', a));
  ASSERT_TRUE(face.Find(' ', space));

  Glyph ligature;
  EXPECT_EQ(face.Ligature(GlyphsOf(face, "cde"), ligature), 3U);
  EXPECT_EQ(ligature.index, accented.index);
  EXPECT_EQ(ligature.advance, 44);
  EXPECT_EQ(ligature.picture.data(), accented.picture.data());
  EXPECT_EQ(face.Ligature(GlyphsOf(face, "cdeab"), ligature), 3U);
  EXPECT_EQ(ligature.index, accented.index);
  // Two letters, if the third is another letter or there is none.
  EXPECT_EQ(face.Ligature(GlyphsOf(face, "cda"), ligature), 2U);
  EXPECT_EQ(ligature.index, a.index);
  EXPECT_EQ(face.Ligature(GlyphsOf(face, "cd"), ligature), 2U);
  EXPECT_EQ(ligature.index, a.index);
  // The ligature has the kerning class of the glyph that it reuses.
  EXPECT_EQ(ligature.kernFirst, a.kernFirst);
  EXPECT_EQ(ligature.face, a.face);
  EXPECT_EQ(face.Ligature(GlyphsOf(face, "ee"), ligature), 2U);
  EXPECT_EQ(ligature.index, space.index);
  EXPECT_TRUE(ligature.picture.empty());

  // Without a ligature, the glyph does not change. The sequences are reversed,
  // interrupted, too short, or have a ligature only after their first letter.
  ligature = a;
  for (const char* letters : {"dc", "dce", "cad", "ce", "ab", "acd", "ed", "c", ""}) {
    EXPECT_EQ(face.Ligature(GlyphsOf(face, letters), ligature), 0U) << letters;
    EXPECT_EQ(ligature.index, a.index) << letters;
  }
}

TEST(Face, MakesTheFirstOfItsLigaturesThatMatches) {
  // The ligature of two letters comes before the ligature of three that begins
  // with the same two, so the face never uses the longer one.
  ImageFace face = SmallFace();
  std::swap(face.ligatures[0], face.ligatures[1]);
  const std::vector<std::uint8_t> image = FontImageBytes({face});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  const Face opened = fonts.FaceAt(0);
  Glyph a;
  ASSERT_TRUE(opened.Find('a', a));
  Glyph ligature;
  EXPECT_EQ(opened.Ligature(GlyphsOf(opened, "cde"), ligature), 2U);
  EXPECT_EQ(ligature.index, a.index);
}

TEST(Face, MarksTheGlyphsThatBeginALigature) {
  // The ligatures begin with c and e.
  const std::vector<std::uint8_t> image = FontImageBytes({SmallFace()});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  const Face face = fonts.FaceAt(0);
  Glyph c;
  Glyph e;
  ASSERT_TRUE(face.Find('c', c));
  ASSERT_TRUE(face.Find('e', e));
  EXPECT_EQ(face.LigatureFirsts(), (std::uint64_t{1} << c.index) | (std::uint64_t{1} << e.index));

  // A glyph above 63 sets the bit of its index modulo 64. U+0150 has glyph 81,
  // and so bit 17. U+0127 has glyph 40.
  ImageFace wide = bn::test::EmptyFace(0, 0);
  for (std::uint32_t code = 0x100; code < 0x164; ++code) {
    wide.glyphs[code] = Block(40, 4, 4);
  }
  wide.ligatures = {{.letters = {0x150, 0x101}, .glyph = 0x102, .extra = -1},
                    {.letters = {0x150, 0x103}, .glyph = 0x102, .extra = -1},
                    {.letters = {0x127, 0x101, 0x101}, .glyph = 0x102, .extra = -1}};
  const std::vector<std::uint8_t> wideImage = FontImageBytes({wide, SmallFace(1)});
  FontImage wideFonts;
  ASSERT_EQ(wideFonts.Open(wideImage), FontStatus::kOk);
  Glyph first;
  ASSERT_TRUE(wideFonts.FaceAt(0).Find(0x150, first));
  EXPECT_EQ(first.index, 81U);
  EXPECT_EQ(wideFonts.FaceAt(0).LigatureFirsts(), (std::uint64_t{1} << 17U) | (std::uint64_t{1} << 40U));

  // A face without ligatures, and a face that is not valid.
  ImageFace plain = SmallFace();
  plain.ligatures.clear();
  const std::vector<std::uint8_t> plainImage = FontImageBytes({plain});
  FontImage plainFonts;
  ASSERT_EQ(plainFonts.Open(plainImage), FontStatus::kOk);
  EXPECT_EQ(plainFonts.FaceAt(0).LigatureFirsts(), 0U);
  EXPECT_EQ(Face().LigatureFirsts(), 0U);
}

TEST(Face, DrawsALigatureWithAGlyphNoCharacterMapsTo) {
  // Two glyphs without a character follow the glyphs of the characters. One is
  // a ligature of a and b, and the other of a, b, and c.
  ImageFace face = SmallFace();
  face.extras = {Block(70, 15, 10, 2), Block(96, 22, 11, 3)};
  face.ligatures = {{.letters = {'a', 'b', 'c'}, .glyph = 0, .extra = 1},
                    {.letters = {'a', 'b'}, .glyph = 0, .extra = 0}};
  const std::vector<std::uint8_t> image = FontImageBytes({face});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  const Face opened = fonts.FaceAt(0);
  // The missing glyph, a space, five letters, é, and the two ligature glyphs.
  EXPECT_EQ(opened.Glyphs(), 10U);
  EXPECT_EQ(opened.Ligatures(), 2);
  Glyph ligature;
  EXPECT_EQ(opened.Ligature(GlyphsOf(opened, "abd"), ligature), 2U);
  EXPECT_EQ(ligature.index, 8U);
  EXPECT_EQ(ligature.advance, 70);
  EXPECT_EQ(ligature.width, 15);
  EXPECT_EQ(ligature.Ink(14, 9), 2);
  EXPECT_EQ(opened.Ligature(GlyphsOf(opened, "abc"), ligature), 3U);
  EXPECT_EQ(ligature.index, 9U);
  EXPECT_EQ(ligature.advance, 96);
  EXPECT_EQ(ligature.Ink(21, 10), 3);
  // The face finds these glyphs only by index.
  Glyph byNumber;
  ASSERT_TRUE(opened.GlyphAt(9, byNumber));
  EXPECT_EQ(byNumber.picture.data(), ligature.picture.data());
  EXPECT_FALSE(opened.GlyphAt(10, byNumber));
  // A ligature's glyph can begin another ligature, but not in this face.
  const std::array<Glyph, 2> joined = {ligature, GlyphsOf(opened, "c")[0]};
  EXPECT_EQ(opened.Ligature(joined, byNumber), 0U);
}

TEST(Face, MakesNoLigatureOfGlyphsThatAreNotItsOwn) {
  ImageFace other = SmallFace(1);
  other.ligatures = {{.letters = {'a', 'b'}, .glyph = 'e', .extra = -1}};
  ImageFace plain = SmallFace(2);
  plain.ligatures.clear();
  const std::vector<std::uint8_t> image = FontImageBytes({SmallFace(), other, plain});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  const Face serif = fonts.FaceAt(0);
  const Face sans = fonts.FaceAt(1);
  const Face mono = fonts.FaceAt(2);
  const std::vector<Glyph> serifs = GlyphsOf(serif, "cde");
  const std::vector<Glyph> sanses = GlyphsOf(sans, "cde");
  Glyph ligature;
  EXPECT_EQ(serif.Ligature(serifs, ligature), 3U);
  // All three glyphs, or one of the first two, belong to the other face.
  EXPECT_EQ(serif.Ligature(sanses, ligature), 0U);
  EXPECT_EQ(sans.Ligature(serifs, ligature), 0U);
  EXPECT_EQ(serif.Ligature(std::array<Glyph, 3>{sanses[0], serifs[1], serifs[2]}, ligature), 0U);
  EXPECT_EQ(serif.Ligature(std::array<Glyph, 3>{serifs[0], sanses[1], serifs[2]}, ligature), 0U);
  // If only the third glyph belongs to another face, the first two still form a
  // ligature.
  Glyph a;
  ASSERT_TRUE(serif.Find('a', a));
  EXPECT_EQ(serif.Ligature(std::array<Glyph, 3>{serifs[0], serifs[1], sanses[2]}, ligature), 2U);
  EXPECT_EQ(ligature.index, a.index);
  // Only the sans face has a ligature of a and b.
  EXPECT_EQ(sans.Ligature(GlyphsOf(sans, "ab"), ligature), 2U);
  EXPECT_EQ(ligature.face, 1);
  EXPECT_EQ(serif.Ligature(GlyphsOf(serif, "ab"), ligature), 0U);
  // A face without ligatures, and a face that is not valid.
  EXPECT_EQ(mono.Ligatures(), 0);
  EXPECT_EQ(mono.Ligature(GlyphsOf(mono, "cde"), ligature), 0U);
  EXPECT_EQ(Face().Ligature(serifs, ligature), 0U);
  EXPECT_EQ(Face().Ligatures(), 0);
}

TEST(Face, MakesNoLigatureWhoseGlyphItDoesNotHave) {
  std::vector<ImageFacePlaces> places;
  const std::vector<std::uint8_t> good = FontImageBytes({SmallFace()}, &places);
  ASSERT_EQ(places[0].ligatureCount, 3U);
  // Change the glyph of the first ligature to an index that the face does not
  // have.
  for (const std::uint32_t named : {8U, 9U, 0xFFFFU}) {
    std::vector<std::uint8_t> image = good;
    PutLe16(image, places[0].ligatures + 6, named);
    FontImage fonts;
    ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
    const Face face = fonts.FaceAt(0);
    Glyph ligature;
    EXPECT_EQ(face.Ligature(GlyphsOf(face, "cde"), ligature), 0U) << named;
    // The other ligatures still work.
    EXPECT_EQ(face.Ligature(GlyphsOf(face, "ee"), ligature), 2U) << named;
  }
  // Glyph 0 exists in every face, so the ligature is valid.
  std::vector<std::uint8_t> image = good;
  PutLe16(image, places[0].ligatures + 6, 0);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  const Face face = fonts.FaceAt(0);
  Glyph ligature;
  EXPECT_EQ(face.Ligature(GlyphsOf(face, "cde"), ligature), 3U);
  EXPECT_EQ(ligature.index, 0U);
}

TEST(Face, DrawsGlyphZeroForACharacterItLacks) {
  ImageFace made = SmallFace();
  made.missing = Block(36, 7, 11, 1);
  const std::vector<std::uint8_t> image = FontImageBytes({made});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  const Face face = fonts.FaceAt(0);

  Glyph glyph;
  EXPECT_FALSE(face.Find('z', glyph));
  ASSERT_TRUE(face.Missing(glyph));
  EXPECT_EQ(glyph.index, 0U);
  EXPECT_EQ(glyph.advance, 36);
  EXPECT_EQ(glyph.width, 7);
  EXPECT_EQ(glyph.Ink(3, 5), 1);

  ASSERT_TRUE(face.GlyphAt(7, glyph));  // é, the last glyph.
  EXPECT_EQ(glyph.advance, 44);
  EXPECT_FALSE(face.GlyphAt(8, glyph));
  EXPECT_FALSE(face.GlyphAt(0xFFFFFFFFU, glyph));
}

TEST(Face, HasNothingWhenItIsNotValid) {
  const Face face;
  EXPECT_FALSE(face.Valid());
  EXPECT_EQ(face.Size(), 0);
  EXPECT_EQ(face.Ascent(), 0);
  EXPECT_EQ(face.Descent(), 0);
  EXPECT_EQ(face.LineHeight(), 0);
  EXPECT_EQ(face.XHeight(), 0);
  EXPECT_EQ(face.Glyphs(), 0U);
  Glyph glyph;
  EXPECT_FALSE(face.Find('a', glyph));
  EXPECT_EQ(face.LastSteps(), 0U);
  EXPECT_FALSE(face.GlyphAt(0, glyph));
  EXPECT_FALSE(face.Missing(glyph));
}

TEST(Face, FindsAGlyphInNoMoreStepsThanABinarySearchTakes) {
  // Use every second code point, so that each has its own range.
  ImageFace made;
  constexpr std::uint32_t kRanges = 5000;
  for (std::uint32_t i = 0; i < kRanges; ++i) {
    made.glyphs[0x100 + (i * 2)] = bn::test::Blank(static_cast<std::uint16_t>(i));
  }
  const std::vector<std::uint8_t> image = FontImageBytes({made});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  const Face face = fonts.FaceAt(0);

  Glyph glyph;
  std::uint32_t most = 0;
  std::uint32_t fewest = Face::kMostSteps;
  for (std::uint32_t i = 0; i < kRanges; ++i) {
    ASSERT_TRUE(face.Find(0x100 + (i * 2), glyph)) << i;
    ASSERT_EQ(glyph.advance, i);
    ASSERT_LE(face.LastSteps(), 13U);  // 5,000 is less than 2^13.
    most = std::max(most, face.LastSteps());
    fewest = std::min(fewest, face.LastSteps());
    ASSERT_FALSE(face.Find(0x101 + (i * 2), glyph)) << i;
    // A search for a missing code point ends only when no range is left.
    ASSERT_GE(face.LastSteps(), 12U);
    ASSERT_LE(face.LastSteps(), 13U);
  }
  // The middle range needs one step, and the deepest ranges need 13.
  EXPECT_EQ(fewest, 1U);
  EXPECT_EQ(most, 13U);
  EXPECT_FALSE(face.Find(0xFF, glyph));
  EXPECT_GE(face.LastSteps(), 12U);
  EXPECT_LE(face.LastSteps(), 13U);
  EXPECT_LE(13U, Face::kMostSteps);
}

TEST(Face, FindsNothingThroughARangeThatPointsPastItsGlyphs) {
  std::vector<ImageFacePlaces> places;
  std::vector<std::uint8_t> image = FontImageBytes({SmallFace()}, &places);
  // The range of a to e begins at the second-to-last glyph, so the letters from
  // c have no glyph. Then it begins at the largest 32-bit number, so that an
  // addition overflows.
  const std::size_t range = places[0].ranges + 12;
  PutLe32(image, range + 8, 6);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  Glyph glyph;
  EXPECT_TRUE(fonts.FaceAt(0).Find('a', glyph));
  EXPECT_TRUE(fonts.FaceAt(0).Find('b', glyph));
  EXPECT_FALSE(fonts.FaceAt(0).Find('c', glyph));
  EXPECT_FALSE(fonts.FaceAt(0).Find('e', glyph));

  PutLe32(image, range + 8, 0xFFFFFFFFU);
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  EXPECT_FALSE(fonts.FaceAt(0).Find('a', glyph));
  EXPECT_FALSE(fonts.FaceAt(0).Find('b', glyph));
  EXPECT_TRUE(EverythingLiesInside(fonts, image));
}

TEST(Face, ReturnsNoGlyphWhosePictureLiesOutsideItsPictures) {
  std::vector<ImageFacePlaces> places;
  const std::vector<std::uint8_t> good = FontImageBytes({SmallFace(), SmallFace(1)}, &places);
  const std::size_t record = places[0].glyphs + (4 * places[0].glyphBytes);  // The letter c, glyph 4.
  FontImage fonts;
  Glyph glyph;

  // The bitmap begins one byte too late to fit.
  std::vector<std::uint8_t> image = good;
  PutLe32(image, record + 8, static_cast<std::uint32_t>(places[0].pictureBytes - bn::draw::PictureBytes(9, 10) + 1));
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  EXPECT_FALSE(fonts.FaceAt(0).Find('c', glyph));
  EXPECT_TRUE(fonts.FaceAt(0).Find('b', glyph));
  EXPECT_TRUE(EverythingLiesInside(fonts, image));

  // The bitmap begins far outside.
  image = good;
  PutLe32(image, record + 8, 0xFFFFFFF0U);
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  EXPECT_FALSE(fonts.FaceAt(0).Find('c', glyph));

  // The bitmap is larger than all of the face's bitmaps together.
  image = good;
  image[record + 2] = 255;
  image[record + 3] = 255;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  EXPECT_FALSE(fonts.FaceAt(0).Find('c', glyph));
  EXPECT_TRUE(EverythingLiesInside(fonts, image));

  // In the unchanged image, the last glyph's bitmap ends at the end of the
  // face's bitmaps.
  ASSERT_EQ(fonts.Open(good), FontStatus::kOk);
  ASSERT_TRUE(fonts.FaceAt(0).Find(0xE9, glyph));
  EXPECT_EQ(glyph.picture.data() + glyph.picture.size(), good.data() + places[0].pictures + places[0].pictureBytes);
}

TEST(FontImage, RejectsWhatIsNotAnImage) {
  const std::vector<std::uint8_t> good = FontImageBytes({SmallFace()});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(good), FontStatus::kOk);

  EXPECT_EQ(fonts.Open({}), FontStatus::kBadImage);
  EXPECT_EQ(fonts.Faces(), 0U);
  EXPECT_FALSE(fonts.FaceAt(0).Valid());

  for (std::size_t letter = 0; letter < 4; ++letter) {
    std::vector<std::uint8_t> image = good;
    image[letter] ^= 0x20U;
    EXPECT_EQ(fonts.Open(image), FontStatus::kBadImage) << letter;
  }
  std::vector<std::uint8_t> image = good;
  image[4] = 1;  // In version 1, the glyph records are shorter.
  EXPECT_EQ(fonts.Open(image), FontStatus::kBadImage);
  image[4] = 3;
  EXPECT_EQ(fonts.Open(image), FontStatus::kBadImage);
  image[4] = 0;
  EXPECT_EQ(fonts.Open(image), FontStatus::kBadImage);

  // The header claims more bytes than the image has.
  image = good;
  PutLe32(image, 8, static_cast<std::uint32_t>(good.size() + 1));
  EXPECT_EQ(fonts.Open(image), FontStatus::kBadImage);

  // The header claims more faces than fit in the image, or than the format
  // allows.
  image = good;
  PutLe16(image, 6, 400);
  EXPECT_EQ(fonts.Open(image), FontStatus::kBadImage);
  EXPECT_EQ(fonts.Status(), FontStatus::kBadImage);
}

TEST(FontImage, AcceptsTheMostFacesAnImageMayHaveAndNoMore) {
  // The faces have no glyphs, so an image with one face too many has no other
  // fault.
  const auto empty = [](std::size_t faces) {
    std::vector<std::uint8_t> image(16 + (faces * 48), 0);
    image[0] = 'B';
    image[1] = 'N';
    image[2] = 'F';
    image[3] = 'N';
    image[4] = 2;
    PutLe16(image, 6, static_cast<std::uint32_t>(faces));
    PutLe32(image, 8, static_cast<std::uint32_t>(image.size()));
    for (std::size_t face = 0; face < faces; ++face) {
      PutLe16(image, 16 + (face * 48) + 2, static_cast<std::uint32_t>(face + 1));  // A different size for each face.
    }
    return image;
  };
  FontImage fonts;
  const std::vector<std::uint8_t> most = empty(FontImage::kMostFaces);
  ASSERT_EQ(fonts.Open(most), FontStatus::kOk);
  EXPECT_EQ(fonts.Faces(), FontImage::kMostFaces);
  const Face last = fonts.Find(FaceRole::kSerif, 0, 1024);
  ASSERT_TRUE(last.Valid());
  EXPECT_EQ(last.Glyphs(), 0U);
  Glyph glyph;
  EXPECT_FALSE(last.Missing(glyph));
  EXPECT_FALSE(last.Find('a', glyph));
  EXPECT_EQ(last.LastSteps(), 0U);
  EXPECT_TRUE(EverythingLiesInside(fonts, most));

  const std::vector<std::uint8_t> tooMany = empty(FontImage::kMostFaces + 1);
  EXPECT_EQ(fonts.Open(tooMany), FontStatus::kBadImage);
  EXPECT_EQ(fonts.Faces(), 0U);
}

TEST(FontImage, ReadsOnlyTheLengthItsHeaderStates) {
  // A partition has more bytes after the image.
  std::vector<std::uint8_t> image = FontImageBytes({SmallFace()});
  const std::size_t size = image.size();
  image.resize(size + 4096, 0xFF);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  Glyph glyph;
  EXPECT_TRUE(fonts.FaceAt(0).Find('a', glyph));

  // A table in the bytes after the image is not valid.
  PutLe32(image, 16 + 28, static_cast<std::uint32_t>(size + 8));
  EXPECT_EQ(fonts.Open(image), FontStatus::kBadImage);

  // An image can have no faces.
  std::vector<std::uint8_t> none = FontImageBytes({});
  ASSERT_EQ(fonts.Open(none), FontStatus::kOk);
  EXPECT_EQ(fonts.Faces(), 0U);
  EXPECT_FALSE(fonts.Nearest(FaceRole::kSerif, 0, 20).Valid());
}

TEST(FontImage, RejectsAFaceWhoseTablesLieOutsideIt) {
  std::vector<ImageFacePlaces> places;
  const std::vector<std::uint8_t> good = FontImageBytes({SmallFace(), SmallFace(1)}, &places);
  const std::size_t record = places[1].record;
  const auto size = static_cast<std::uint32_t>(good.size());
  FontImage fonts;

  struct Spoiling {
    std::size_t at;  // Offset in the record.
    std::uint32_t value;
  };
  for (const Spoiling& spoiling : {
           Spoiling{12, 0xFFFFFFFFU},                                             // Far too many ranges,
           Spoiling{12, (size / 12) + 1},                                         // slightly too many,
           Spoiling{16, size - 12},                                               // ranges too near the end,
           Spoiling{16, 0xFFFFFFF0U},                                             // and ranges beyond it.
           Spoiling{20, 0x20000000U},                                             // The same for the glyphs,
           Spoiling{24, size - 24},                                               //
           Spoiling{24, size + 1},                                                //
           Spoiling{28, size - 8},                                                // and for the bitmaps.
           Spoiling{32, static_cast<std::uint32_t>(places[1].pictureBytes + 1)},  // These end at the image's end.
           Spoiling{32, 0xFFFFFFFFU},
           Spoiling{36, size - 3},     // Kerning that begins too near the end,
           Spoiling{36, size + 1},     // or beyond it,
           Spoiling{36, 0xFFFFFFFEU},  //
           Spoiling{40, 0x0000FFFFU},  // or has more classes than the image has bytes.
           Spoiling{44, size - 23},    // The same for three ligatures of eight bytes.
           Spoiling{44, size + 1},     //
           Spoiling{44, 0xFFFFFFF8U},  //
       }) {
    std::vector<std::uint8_t> image = good;
    PutLe32(image, record + spoiling.at, spoiling.value);
    EXPECT_EQ(fonts.Open(image), FontStatus::kBadImage) << spoiling.at << " " << spoiling.value;
    EXPECT_EQ(fonts.Faces(), 0U);
  }
  // A role and a style that do not exist.
  std::vector<std::uint8_t> image = good;
  image[record] = 5;
  EXPECT_EQ(fonts.Open(image), FontStatus::kBadImage);
  image = good;
  image[record + 1] = 4;
  EXPECT_EQ(fonts.Open(image), FontStatus::kBadImage);
  // More ligatures than fit in the image.
  image = good;
  image[record + 42] = 255;
  EXPECT_EQ(fonts.Open(image), FontStatus::kBadImage);
  EXPECT_EQ(fonts.Open(good), FontStatus::kOk);
}

TEST(FontImage, RejectsAnImageTruncatedAnywhere) {
  const std::vector<std::uint8_t> plain = FontImageBytes({SmallFace(), SmallFace(2, kBold, 30)});
  FontImage fonts;
  for (const std::vector<std::uint8_t>& good : {plain, bn::test::WithLines(plain, {ImageLines{}, ImageLines{}})}) {
    for (std::size_t length = 0; length < good.size(); ++length) {
      // Copy the bytes, so that the sanitizer catches a read past their end.
      const std::vector<std::uint8_t> cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length));
      ASSERT_EQ(fonts.Open(cut), FontStatus::kBadImage) << length;
    }
  }
}

TEST(FontImage, ReturnsNothingFromOutsideAnImageWithAnyByteChanged) {
  ImageFace many = SmallFace(1, kItalic, 24);
  for (std::uint32_t i = 0; i < 40; ++i) {
    many.glyphs[0x100 + (i * 3)] = Block(static_cast<std::uint16_t>(30 + i), 5, 6, 2);
  }
  const std::vector<std::uint8_t> good =
      bn::test::WithLines(FontImageBytes({SmallFace(), many}), {ImageLines{}, ImageLines{.underline = -4}});
  FontImage fonts;
  std::size_t opened = 0;
  for (std::size_t at = 0; at < good.size(); ++at) {
    for (const std::uint8_t change : {std::uint8_t{0x01}, std::uint8_t{0x80}, std::uint8_t{0xFF}}) {
      std::vector<std::uint8_t> image = good;
      image[at] ^= change;
      if (fonts.Open(image) == FontStatus::kOk) {
        ++opened;
        ASSERT_TRUE(EverythingLiesInside(fonts, image)) << at << " " << static_cast<int>(change);
      } else {
        ASSERT_EQ(fonts.Faces(), 0U);
      }
    }
  }
  // Most of the changed bytes are in glyph records and bitmaps, which Open()
  // does not check.
  EXPECT_GT(opened, good.size());
}

// ---- Underlines and strike-outs ----

TEST(FontImage, ReportsWhereEachFacesFontDrawsItsLines) {
  // The second face has no strike-out.
  const std::vector<std::uint8_t> image = bn::test::WithLines(
      FontImageBytes({SmallFace(), SmallFace(1, kBold, 26)}),
      {ImageLines{.underline = -3, .underlineThickness = 2, .strikeout = 8, .strikeoutThickness = 2},
       ImageLines{.underline = -5, .underlineThickness = 1, .strikeout = 0, .strikeoutThickness = 0}});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  EXPECT_TRUE(fonts.HasLines());
  const bn::draw::FaceLines first = fonts.Lines(fonts.FaceAt(0));
  EXPECT_EQ(first.underline, -3);
  EXPECT_EQ(first.underlineThickness, 2);
  EXPECT_EQ(first.strikeout, 8);
  EXPECT_EQ(first.strikeoutThickness, 2);
  const bn::draw::FaceLines second = fonts.Lines(fonts.Find(FaceRole::kSans, kBold, 26));
  EXPECT_EQ(second.underline, -5);
  EXPECT_EQ(second.underlineThickness, 1);
  EXPECT_EQ(second.strikeout, 0);
  EXPECT_EQ(second.strikeoutThickness, 0);
  // The line records come before the tables of the faces, which still work.
  Glyph glyph;
  EXPECT_TRUE(fonts.FaceAt(1).Find('a', glyph));
  EXPECT_EQ(glyph.width, 9);
  EXPECT_TRUE(EverythingLiesInside(fonts, image));
}

TEST(FontImage, ReportsNoLinesForAnImageWithoutLineRecordsOrAFaceNotItsOwn) {
  const std::vector<std::uint8_t> before = FontImageBytes({SmallFace()});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(before), FontStatus::kOk);
  EXPECT_FALSE(fonts.HasLines());
  const bn::draw::FaceLines none = fonts.Lines(fonts.FaceAt(0));
  EXPECT_EQ(none.underline, 0);
  EXPECT_EQ(none.underlineThickness, 0);
  EXPECT_EQ(none.strikeout, 0);
  EXPECT_EQ(none.strikeoutThickness, 0);

  // A face that is not valid, a face from another image, and a face from an
  // image that was closed.
  const std::vector<std::uint8_t> image = bn::test::WithLines(before, {ImageLines{}});
  FontImage other;
  ASSERT_EQ(other.Open(image), FontStatus::kOk);
  EXPECT_EQ(other.Lines(Face{}).underlineThickness, 0);
  EXPECT_EQ(other.Lines(fonts.FaceAt(0)).underlineThickness, 0);
  const Face stale = other.FaceAt(0);
  EXPECT_EQ(other.Lines(stale).underlineThickness, 2);
  other.Close();
  EXPECT_FALSE(other.HasLines());
  EXPECT_EQ(other.Lines(stale).underlineThickness, 0);
}

// Returns an image of `faces` faces that have only their records. The header
// claims `lines` line records, and the image has `written` of them.
std::vector<std::uint8_t> BareImage(std::size_t faces, std::size_t lines, std::size_t written) {
  std::vector<std::uint8_t> image(16 + (faces * 48) + (written * 8), 0);
  image[0] = 'B';
  image[1] = 'N';
  image[2] = 'F';
  image[3] = 'N';
  image[4] = 2;
  PutLe16(image, 6, static_cast<std::uint32_t>(faces));
  PutLe16(image, 14, static_cast<std::uint32_t>(lines));
  PutLe32(image, 8, static_cast<std::uint32_t>(image.size()));
  for (std::size_t face = 0; face < faces; ++face) {
    PutLe16(image, 16 + (face * 48) + 2, static_cast<std::uint32_t>(face + 1));  // A different size for each face.
  }
  return image;
}

TEST(FontImage, RejectsLineRecordsThatAreNotOnePerFaceOrRunOutsideIt) {
  const std::vector<std::uint8_t> plain = FontImageBytes({SmallFace(), SmallFace(1)});
  FontImage fonts;
  EXPECT_EQ(fonts.Open(bn::test::WithLines(plain, {ImageLines{}})), FontStatus::kBadImage);
  EXPECT_EQ(fonts.Open(bn::test::WithLines(plain, {ImageLines{}, ImageLines{}, ImageLines{}})), FontStatus::kBadImage);
  std::vector<std::uint8_t> image = bn::test::WithLines(plain, {ImageLines{}, ImageLines{}});
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  PutLe16(image, 14, 1);
  EXPECT_EQ(fonts.Open(image), FontStatus::kBadImage);
  EXPECT_FALSE(fonts.HasLines());

  // The image lacks some of the records that the header claims, and then has
  // all of them.
  EXPECT_EQ(fonts.Open(BareImage(2, 2, 0)), FontStatus::kBadImage);
  EXPECT_EQ(fonts.Open(BareImage(2, 2, 1)), FontStatus::kBadImage);
  const std::vector<std::uint8_t> two = BareImage(2, 2, 2);
  ASSERT_EQ(fonts.Open(two), FontStatus::kOk);
  EXPECT_TRUE(fonts.HasLines());
  // The most records that an image can have.
  const std::vector<std::uint8_t> most = BareImage(FontImage::kMostFaces, FontImage::kMostFaces, FontImage::kMostFaces);
  ASSERT_EQ(fonts.Open(most), FontStatus::kOk);
  EXPECT_EQ(fonts.Lines(fonts.Find(FaceRole::kSerif, 0, 1024)).underlineThickness, 0);
  EXPECT_TRUE(EverythingLiesInside(fonts, most));
}

TEST(FontImage, ReadsTheLayoutChecksumFromTheHeadWithoutHoldingAFace) {
  FontImage whole;
  EXPECT_FALSE(whole.LayoutChecksum());
  const auto old = FontImageBytes({SmallFace()});
  ASSERT_EQ(whole.Open(old), FontStatus::kOk);
  EXPECT_FALSE(whole.LayoutChecksum());
  whole.Close();

  for (const std::uint32_t sum : {0U, 0x12345678U}) {
    auto image = BareImage(2, 2, 2);
    const std::size_t at = image.size();
    image[5] = 1;
    image.resize(at + 4);
    PutLe32(image, at, sum);
    PutLe32(image, 8, static_cast<std::uint32_t>(image.size()));
    ASSERT_EQ(whole.Open(image), FontStatus::kOk);
    EXPECT_EQ(whole.LayoutChecksum(), sum);
    whole.Close();
    EXPECT_FALSE(whole.LayoutChecksum());

    bn::core::MemoryByteMap map(image);
    FontImage mapped;
    ASSERT_EQ(mapped.Open(map), FontStatus::kOk);
    const auto calls = map.Maps();
    EXPECT_EQ(mapped.LayoutChecksum(), sum);
    EXPECT_EQ(map.Maps(), calls);
    EXPECT_EQ(map.MappedBytes(), at + 4);
    EXPECT_EQ(map.Stretches(), 1U);
  }
}

TEST(FontImage, RejectsATruncatedLayoutChecksumEvenWithExtraPartitionBytes) {
  auto image = BareImage(1, 0, 0);
  image[5] = 1;
  image.resize(image.size() + 4);
  PutLe32(image, 8, static_cast<std::uint32_t>(image.size() - 1));
  bn::core::MemoryByteMap map(image);
  FontImage fonts;
  EXPECT_EQ(fonts.Open(image), FontStatus::kBadImage);
  EXPECT_EQ(fonts.Open(map), FontStatus::kBadImage);
  EXPECT_FALSE(fonts.LayoutChecksum());
  EXPECT_EQ(map.Stretches(), 0U);
}

TEST(FontImage, IdentifiesAnInstalledPictureWithoutMappingItsFace) {
  std::vector<ImageFacePlaces> places;
  auto image = FontImageBytes({SmallFace(), SmallFace(1, kItalic)}, &places);
  const auto at = places[1].pictures;
  const auto length = places[1].pictureBytes;
  {
    bn::core::MemoryByteMap map(image);
    FontImage fonts;
    ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
    const auto face = fonts.FaceForPicture(at, length);
    ASSERT_TRUE(face.Valid());
    EXPECT_EQ(face.Role(), FaceRole::kSans);
    EXPECT_EQ(face.Style(), kItalic);
    EXPECT_FALSE(face.Held());
    EXPECT_TRUE(fonts.FaceForPicture(at + length - 1, 1).Valid());
    EXPECT_FALSE(fonts.FaceForPicture(at, 0).Valid());
    EXPECT_FALSE(fonts.FaceForPicture(at, length + 1).Valid());
    EXPECT_FALSE(fonts.FaceForPicture(at, SIZE_MAX).Valid());
    EXPECT_EQ(map.Stretches(), 1U);
  }

  PutLe32(image, places[0].record + 28, static_cast<std::uint32_t>(at));
  FontImage shared;
  ASSERT_EQ(shared.Open(image), FontStatus::kOk);
  EXPECT_FALSE(shared.FaceForPicture(at, length).Valid());
}

TEST(FontImage, OpenedThroughAMapKeepsItsFacesLinesReadable) {
  const std::vector<std::uint8_t> image =
      bn::test::WithLines(FontImageBytes({SmallFace(), SmallFace(1, kBold, 30)}),
                          {ImageLines{}, ImageLines{.underline = -4, .underlineThickness = 3}});
  bn::core::MemoryByteMap map(image);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  EXPECT_EQ(map.Stretches(), 1U);
  EXPECT_EQ(map.MappedBytes(), 16U + (2 * 48U) + (2 * 8U));
  // Lines() works for a face that is not held, and maps nothing.
  const Face bold = fonts.FaceAt(1);
  EXPECT_FALSE(bold.Held());
  EXPECT_EQ(fonts.Lines(bold).underline, -4);
  EXPECT_EQ(fonts.Lines(bold).underlineThickness, 3);
  EXPECT_EQ(fonts.Held(), 0U);
  EXPECT_EQ(map.Stretches(), 1U);

  // Allow enough bytes for the header and the faces, but not for all of the
  // line records.
  bn::test::CopyingByteMap small(image, 16 + (2 * 48) + 8);
  EXPECT_EQ(fonts.Open(small), FontStatus::kNoRoom);
  EXPECT_EQ(small.Stretches(), 0U);
}

// ---- An image opened through a map ----

bool SameGlyph(const Glyph& one, const Glyph& other) {
  return one.index == other.index && one.advance == other.advance && one.width == other.width &&
         one.height == other.height && one.left == other.left && one.top == other.top &&
         one.pictureAt == other.pictureAt && std::ranges::equal(one.picture, other.picture) &&
         one.kernFirst == other.kernFirst && one.kernSecond == other.kernSecond && one.face == other.face;
}

// Checks that `image` gives the same results through a map as it does as a
// span. Both must open with the same status. Through the map, each face must
// have the same numbers, and no glyphs until it is held. A held face must then
// return the same glyphs, bitmaps, and kerning as the face of the span.
//
// Each mapped stretch is a copy of exactly its length, so the sanitizer catches
// a read outside it. At the end, nothing may be mapped.
::testing::AssertionResult SameThroughAMap(const std::vector<std::uint8_t>& image) {
  FontImage whole;
  const FontStatus status = whole.Open(image);
  bn::test::CopyingByteMap map(image);
  {
    FontImage mapped;
    if (mapped.Open(map) != status) {
      return ::testing::AssertionFailure() << "the whole image opens with status " << bn::draw::FontStatusName(status)
                                           << ", and through a map with " << bn::draw::FontStatusName(mapped.Status());
    }
    if (status != FontStatus::kOk) {
      if (mapped.Faces() != 0 || map.Stretches() != 0) {
        return ::testing::AssertionFailure() << "a rejected image has faces, or keeps bytes mapped";
      }
      return ::testing::AssertionSuccess();
    }
    if (mapped.Faces() != whole.Faces() || map.Stretches() != 1) {
      return ::testing::AssertionFailure()
             << "the number of faces differs, or the image maps more than its header and table of faces";
    }
    for (std::size_t i = 0; i < whole.Faces(); ++i) {
      const Face one = whole.FaceAt(i);
      Face other = mapped.FaceAt(i);
      if (!other.Valid() || one.Role() != other.Role() || one.Style() != other.Style() || one.Size() != other.Size() ||
          one.Ascent() != other.Ascent() || one.Descent() != other.Descent() ||
          one.LineHeight() != other.LineHeight() || one.XHeight() != other.XHeight() ||
          one.Glyphs() != other.Glyphs() || one.Ligatures() != other.Ligatures() ||
          one.KernFirsts() != other.KernFirsts() || one.KernSeconds() != other.KernSeconds()) {
        return ::testing::AssertionFailure() << "face " << i
                                             << " is invalid, or its role, style, size, metrics or counts differ from"
                                                " the whole image's";
      }
      const bn::draw::FaceLines wholeLines = whole.Lines(one);
      const bn::draw::FaceLines mappedLines = mapped.Lines(other);
      if (mapped.HasLines() != whole.HasLines() || mappedLines.underline != wholeLines.underline ||
          mappedLines.underlineThickness != wholeLines.underlineThickness ||
          mappedLines.strikeout != wholeLines.strikeout ||
          mappedLines.strikeoutThickness != wholeLines.strikeoutThickness) {
        return ::testing::AssertionFailure()
               << "face " << i << " has different underline or strikeout lines from the whole image's";
      }
      Glyph glyph;
      Glyph same;
      if (!one.Held() || other.Held() || other.Find('a', glyph) || other.Missing(glyph) || other.LastSteps() != 0) {
        return ::testing::AssertionFailure() << "face " << i << " has glyphs before it is held";
      }
      if (!mapped.Hold(other) || !other.Held() || mapped.Held() != 1) {
        return ::testing::AssertionFailure()
               << "Hold() fails on face " << i << ", or the image then holds other than one face";
      }
      for (std::uint32_t codePoint = 0; codePoint < 0x200; ++codePoint) {
        const bool found = one.Find(codePoint, glyph);
        if (other.Find(codePoint, same) != found || one.LastSteps() != other.LastSteps() ||
            (found && !SameGlyph(glyph, same))) {
          return ::testing::AssertionFailure() << "face " << i << " differs at code point " << codePoint;
        }
        // `pictureAt` must locate the bitmap in the image, and Bytes() must
        // return the same memory.
        if (found && !glyph.picture.empty() &&
            (glyph.pictureAt != static_cast<std::size_t>(glyph.picture.data() - image.data()) ||
             mapped.Bytes(same.pictureAt, same.picture.size()).data() != same.picture.data())) {
          return ::testing::AssertionFailure()
                 << "face " << i << " has a picture that pictureAt does not locate, at code point " << codePoint;
        }
      }
      std::vector<Glyph> wholeGlyphs;
      std::vector<Glyph> mappedGlyphs;
      for (std::uint32_t index = 0; index < one.Glyphs() && index < 64; ++index) {
        const bool found = one.GlyphAt(index, glyph);
        if (other.GlyphAt(index, same) != found || (found && !SameGlyph(glyph, same))) {
          return ::testing::AssertionFailure() << "face " << i << " differs at glyph " << index;
        }
        if (found) {
          wholeGlyphs.push_back(glyph);
          mappedGlyphs.push_back(same);
        }
      }
      for (std::size_t first = 0; first < wholeGlyphs.size(); ++first) {
        for (std::size_t second = 0; second < wholeGlyphs.size(); ++second) {
          if (one.Kern(wholeGlyphs[first], wholeGlyphs[second]) !=
              other.Kern(mappedGlyphs[first], mappedGlyphs[second])) {
            return ::testing::AssertionFailure() << "face " << i << " kerns glyph " << wholeGlyphs[second].index
                                                 << " after glyph " << wholeGlyphs[first].index << " differently";
          }
        }
      }
      const std::size_t some = std::min<std::size_t>(wholeGlyphs.size(), 10);
      for (std::size_t a = 0; a < some; ++a) {
        for (std::size_t b = 0; b < some; ++b) {
          for (std::size_t c = 0; c < some; ++c) {
            const std::array<Glyph, 3> wholeThree = {wholeGlyphs[a], wholeGlyphs[b], wholeGlyphs[c]};
            const std::array<Glyph, 3> mappedThree = {mappedGlyphs[a], mappedGlyphs[b], mappedGlyphs[c]};
            Glyph wholeLigature;
            Glyph mappedLigature;
            const std::size_t stands = one.Ligature(wholeThree, wholeLigature);
            if (other.Ligature(mappedThree, mappedLigature) != stands ||
                (stands != 0 && !SameGlyph(wholeLigature, mappedLigature))) {
              return ::testing::AssertionFailure()
                     << "face " << i << " makes a different ligature of glyphs " << wholeThree[0].index << ", "
                     << wholeThree[1].index << " and " << wholeThree[2].index;
            }
          }
        }
      }
      mapped.ReleaseFaces();
      if (map.Stretches() != 1) {
        return ::testing::AssertionFailure() << "face " << i << " is still mapped after ReleaseFaces()";
      }
    }
  }
  if (map.Stretches() != 0) {
    return ::testing::AssertionFailure() << "the image leaves bytes mapped after it is destroyed";
  }
  return ::testing::AssertionSuccess();
}

TEST(FontImage, OpenedThroughAMapKeepsOnlyItsHeaderAndItsFacesReadable) {
  const std::vector<std::uint8_t> image =
      FontImageBytes({SmallFace(), SmallFace(0, kItalic, 20), SmallFace(1, kBold, 30)});
  bn::core::MemoryByteMap map(image);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  EXPECT_EQ(fonts.Status(), FontStatus::kOk);
  EXPECT_EQ(map.Stretches(), 1U);
  EXPECT_EQ(map.MappedBytes(), 16U + (3 * 48U));
  EXPECT_EQ(fonts.Held(), 0U);
  EXPECT_EQ(fonts.HeldBytes(), 0U);

  // A face that is not held has its numbers, and Find() and Nearest() can
  // return it.
  ASSERT_EQ(fonts.Faces(), 3U);
  const Face sans = fonts.Find(FaceRole::kSans, kBold, 30);
  ASSERT_TRUE(sans.Valid());
  EXPECT_EQ(sans.Size(), 30);
  EXPECT_EQ(sans.Glyphs(), 8U);
  EXPECT_EQ(fonts.Nearest(FaceRole::kSerif, kBold | kItalic, 20).Style(), kItalic);
  EXPECT_FALSE(fonts.Find(FaceRole::kMono, 0, 20).Valid());
  EXPECT_EQ(map.Stretches(), 1U);
  EXPECT_EQ(map.Maps(), 2U);  // First the header alone, and then the header with the face records.
  // It has no glyphs yet.
  EXPECT_FALSE(sans.Held());
  Glyph glyph;
  EXPECT_FALSE(sans.Find('a', glyph));
  EXPECT_FALSE(sans.GlyphAt(1, glyph));
  EXPECT_FALSE(sans.Missing(glyph));
}

TEST(FontImage, ReturnsTheSameGlyphsForAHeldFaceAsTheImageOpenedWhole) {
  ImageFace many = SmallFace(1, kItalic, 24);
  for (std::uint32_t i = 0; i < 40; ++i) {
    many.glyphs[0x100 + (i * 3)] = Block(static_cast<std::uint16_t>(30 + i), 5, 6, 2);
  }
  std::vector<ImageFacePlaces> places;
  const std::vector<std::uint8_t> image = FontImageBytes({SmallFace(), many, SmallFace(3)}, &places);
  EXPECT_TRUE(SameThroughAMap(image));
  // The same image with line records, an image without faces, and an image of
  // empty faces.
  EXPECT_TRUE(SameThroughAMap(bn::test::WithLines(image, {ImageLines{}, ImageLines{.strikeout = 9}, ImageLines{}})));
  EXPECT_TRUE(SameThroughAMap(FontImageBytes({})));
  ImageFace nothing = bn::test::EmptyFace(2, 0, 16);
  EXPECT_TRUE(SameThroughAMap(FontImageBytes({nothing, nothing})));

  // Hold() maps one stretch, from the face's first range to the end of its
  // bitmaps.
  bn::core::MemoryByteMap map(image);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  Face face = fonts.FaceAt(1);
  ASSERT_TRUE(fonts.Hold(face));
  const std::size_t stretch = places[1].pictures + places[1].pictureBytes - places[1].ranges;
  EXPECT_EQ(fonts.HeldBytes(), stretch);
  EXPECT_EQ(map.MappedBytes(), 16U + (3 * 48U) + stretch);
  Glyph glyph;
  ASSERT_TRUE(face.Find(0x103, glyph));
  EXPECT_GE(glyph.picture.data(), image.data() + places[1].pictures);
  EXPECT_LE(glyph.picture.data() + glyph.picture.size(), image.data() + places[1].pictures + places[1].pictureBytes);
}

TEST(FontImage, HoldsAFaceOnceHoweverOftenItIsRequested) {
  const std::vector<std::uint8_t> image = FontImageBytes({SmallFace(), SmallFace(1)});
  bn::core::MemoryByteMap map(image);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  Face face = fonts.FaceAt(1);
  ASSERT_TRUE(fonts.Hold(face));
  const std::size_t maps = map.Maps();
  Glyph first;
  ASSERT_TRUE(face.Find('c', first));

  // Another call, or another copy of the face, uses the same stretch.
  EXPECT_TRUE(fonts.Hold(face));
  Face again = fonts.Find(FaceRole::kSans, 0, 20);
  EXPECT_TRUE(again.Held());  // A copy made while the face is held is held too.
  EXPECT_TRUE(fonts.Hold(again));
  Glyph second;
  ASSERT_TRUE(again.Find('c', second));
  EXPECT_EQ(second.picture.data(), first.picture.data());
  EXPECT_EQ(fonts.Held(), 1U);
  EXPECT_EQ(map.Maps(), maps);
  EXPECT_EQ(map.Stretches(), 2U);
  EXPECT_FALSE(fonts.FaceAt(0).Held());
}

TEST(FontImage, ReleasesTheFacesItHoldsAndEverythingWhenItCloses) {
  const std::vector<std::uint8_t> image = FontImageBytes({SmallFace(), SmallFace(1), SmallFace(2)});
  bn::test::CopyingByteMap map(image);
  {
    FontImage fonts;
    ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
    Face serif = fonts.FaceAt(0);
    Face mono = fonts.FaceAt(2);
    ASSERT_TRUE(fonts.Hold(serif));
    ASSERT_TRUE(fonts.Hold(mono));
    EXPECT_EQ(fonts.Held(), 2U);
    EXPECT_EQ(map.Stretches(), 3U);

    fonts.ReleaseFaces();
    EXPECT_EQ(fonts.Held(), 0U);
    EXPECT_EQ(fonts.HeldBytes(), 0U);
    EXPECT_EQ(map.Stretches(), 1U);
    // A new copy of the face is not held, but can be held again.
    Face again = fonts.FaceAt(0);
    EXPECT_TRUE(again.Valid());
    EXPECT_FALSE(again.Held());
    Glyph glyph;
    EXPECT_FALSE(again.Find('a', glyph));
    ASSERT_TRUE(fonts.Hold(again));
    EXPECT_TRUE(again.Find('a', glyph));

    // Open() releases everything from the earlier image, including the table of
    // faces.
    ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
    EXPECT_EQ(fonts.Held(), 0U);
    EXPECT_EQ(map.Stretches(), 1U);
    Face held = fonts.FaceAt(1);
    ASSERT_TRUE(fonts.Hold(held));

    fonts.Close();
    EXPECT_EQ(fonts.Status(), FontStatus::kNotOpen);
    EXPECT_EQ(fonts.Faces(), 0U);
    EXPECT_FALSE(fonts.FaceAt(0).Valid());
    EXPECT_EQ(map.Stretches(), 0U);

    // The destructor must release the held face.
    ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
    Face last = fonts.FaceAt(2);
    ASSERT_TRUE(fonts.Hold(last));
    EXPECT_EQ(map.Stretches(), 2U);
  }
  EXPECT_EQ(map.Stretches(), 0U);
  EXPECT_EQ(map.MappedBytes(), 0U);
}

TEST(FontImage, HoldsNoMoreFacesThanItsLimitOrItsRoomAllows) {
  std::vector<ImageFace> faces;
  faces.reserve(FontImage::kMostHeld + 1);
  for (std::size_t i = 0; i < FontImage::kMostHeld + 1; ++i) {
    faces.push_back(SmallFace(0, 0, static_cast<std::uint16_t>(10 + i)));
  }
  std::vector<ImageFacePlaces> places;
  const std::vector<std::uint8_t> image = FontImageBytes(faces, &places);
  {
    bn::test::CopyingByteMap map(image);
    FontImage fonts;
    ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
    for (std::size_t i = 0; i < FontImage::kMostHeld; ++i) {
      Face face = fonts.FaceAt(i);
      ASSERT_TRUE(fonts.Hold(face)) << i;
    }
    EXPECT_EQ(fonts.Held(), FontImage::kMostHeld);
    // Above the limit, Hold() fails without mapping anything. It still succeeds
    // for a face that is already held.
    Face over = fonts.FaceAt(FontImage::kMostHeld);
    const std::size_t asked = map.asked;
    EXPECT_FALSE(fonts.Hold(over));
    EXPECT_FALSE(over.Held());
    EXPECT_EQ(map.asked, asked);
    EXPECT_EQ(fonts.Held(), FontImage::kMostHeld);
    Face held = fonts.FaceAt(3);
    EXPECT_TRUE(fonts.Hold(held));
    fonts.ReleaseFaces();
    over = fonts.FaceAt(FontImage::kMostHeld);
    EXPECT_TRUE(fonts.Hold(over));
  }

  // Allow only the bytes for the table of faces and for one face.
  const std::size_t head = 16 + (faces.size() * 48);
  const std::size_t stretch = places[0].pictures + places[0].pictureBytes - places[0].ranges;
  bn::test::CopyingByteMap small(image, head + stretch);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(small), FontStatus::kOk);
  Face first = fonts.FaceAt(0);
  Face second = fonts.FaceAt(1);
  ASSERT_TRUE(fonts.Hold(first));
  EXPECT_FALSE(fonts.Hold(second));
  EXPECT_FALSE(second.Held());
  Glyph glyph;
  EXPECT_FALSE(second.Find('a', glyph));
  EXPECT_EQ(fonts.Held(), 1U);
  EXPECT_EQ(small.Stretches(), 2U);
  EXPECT_TRUE(first.Find('a', glyph));  // The held face still works.
  fonts.ReleaseFaces();
  second = fonts.FaceAt(1);
  ASSERT_TRUE(fonts.Hold(second));
  EXPECT_TRUE(second.Find('a', glyph));
}

TEST(FontImage, ReportsWhenItCannotMapItsTableOfFaces) {
  const std::vector<std::uint8_t> image = FontImageBytes({SmallFace(), SmallFace(1)});
  // Allow enough bytes for the header, but not for the header with the faces.
  bn::test::CopyingByteMap small(image, 16 + 48);
  FontImage fonts;
  EXPECT_EQ(fonts.Open(small), FontStatus::kNoRoom);
  EXPECT_STREQ(bn::draw::FontStatusName(fonts.Status()), "no room");
  EXPECT_EQ(fonts.Faces(), 0U);
  EXPECT_EQ(small.Stretches(), 0U);
  // Allow too few bytes for the header.
  bn::test::CopyingByteMap none(image, 8);
  EXPECT_EQ(fonts.Open(none), FontStatus::kNoRoom);
  EXPECT_EQ(none.Stretches(), 0U);
  // An image that is shorter than a header is a bad image, whatever the map
  // allows.
  const std::vector<std::uint8_t> few(image.begin(), image.begin() + 15);
  bn::test::CopyingByteMap tiny(few);
  EXPECT_EQ(fonts.Open(tiny), FontStatus::kBadImage);
  EXPECT_EQ(tiny.asked, 0U);
}

TEST(FontImage, HoldsNoFaceThatIsNotItsOwn) {
  const std::vector<std::uint8_t> image = FontImageBytes({SmallFace(), SmallFace(1)});
  // Each map returns its own copies, so the two tables of faces are at
  // different addresses, like those of two different images.
  bn::test::CopyingByteMap map(image);
  bn::test::CopyingByteMap otherMap(image);
  FontImage fonts;
  FontImage other;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  ASSERT_EQ(other.Open(otherMap), FontStatus::kOk);
  Face none;
  EXPECT_FALSE(fonts.Hold(none));
  Face foreign = other.FaceAt(1);
  EXPECT_FALSE(fonts.Hold(foreign));
  EXPECT_FALSE(foreign.Held());
  EXPECT_EQ(fonts.Held(), 0U);
  EXPECT_EQ(map.Stretches(), 1U);
  // A face from an image that was closed.
  Face stale = fonts.FaceAt(0);
  fonts.Close();
  EXPECT_FALSE(fonts.Hold(stale));

  // In an image that was opened as a span, every face is always held, and
  // Hold() changes nothing.
  FontImage whole;
  ASSERT_EQ(whole.Open(image), FontStatus::kOk);
  Face face = whole.FaceAt(1);
  EXPECT_TRUE(face.Held());
  EXPECT_TRUE(whole.Hold(face));
  EXPECT_EQ(whole.Held(), 0U);
  EXPECT_EQ(whole.HeldBytes(), 0U);
  whole.ReleaseFaces();
  Glyph glyph;
  EXPECT_TRUE(face.Find('a', glyph));
  EXPECT_FALSE(whole.Hold(foreign));
}

TEST(FontImage, ReturnsTheBytesOfWhatIsReadableAndNoOthers) {
  std::vector<ImageFacePlaces> places;
  const std::vector<std::uint8_t> image = FontImageBytes({SmallFace(), SmallFace(1)}, &places);
  bn::test::CopyingByteMap map(image);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  Face sans = fonts.FaceAt(1);
  ASSERT_TRUE(fonts.Hold(sans));
  Glyph glyph;
  ASSERT_TRUE(sans.Find('e', glyph));
  ASSERT_FALSE(glyph.picture.empty());

  // The glyph's own bitmap.
  const std::span<const std::uint8_t> again = fonts.Bytes(glyph.pictureAt, glyph.picture.size());
  EXPECT_EQ(again.data(), glyph.picture.data());
  EXPECT_EQ(again.size(), glyph.picture.size());
  // The whole stretch of the held face, and ranges that pass its ends.
  const std::size_t begins = places[1].ranges;
  const std::size_t ends = places[1].pictures + places[1].pictureBytes;
  EXPECT_EQ(fonts.Bytes(begins, ends - begins).size(), ends - begins);
  EXPECT_EQ(fonts.Bytes(ends - 1, 1).size(), 1U);
  EXPECT_TRUE(fonts.Bytes(begins - 1, 2).empty());
  EXPECT_TRUE(fonts.Bytes(ends - 1, 2).empty());
  EXPECT_TRUE(fonts.Bytes(begins, SIZE_MAX).empty());
  // A face that is not held, and the table of faces.
  EXPECT_TRUE(fonts.Bytes(places[0].pictures, 1).empty());
  EXPECT_TRUE(fonts.Bytes(0, 16).empty());
  // The face that was held.
  fonts.ReleaseFaces();
  EXPECT_TRUE(fonts.Bytes(glyph.pictureAt, 1).empty());

  // An image that was opened as a span returns any of its bytes.
  FontImage whole;
  ASSERT_EQ(whole.Open(image), FontStatus::kOk);
  EXPECT_EQ(whole.Bytes(0, image.size()).data(), image.data());
  EXPECT_EQ(whole.Bytes(places[0].pictures, 3).data(), image.data() + places[0].pictures);
  EXPECT_TRUE(whole.Bytes(image.size(), 1).empty());
  EXPECT_TRUE(whole.Bytes(1, image.size()).empty());
  EXPECT_TRUE(whole.Bytes(SIZE_MAX, 2).empty());
}

TEST(FontImage, HoldsAFaceWhoseTablesAreScatteredAsOneStretch) {
  // Point the first face at the bitmaps of the third. The stretch of the first
  // face then begins at its own ranges, includes the whole second face, and
  // ends after those bitmaps.
  std::vector<ImageFacePlaces> places;
  std::vector<std::uint8_t> image = FontImageBytes({SmallFace(), SmallFace(1), SmallFace(2)}, &places);
  PutLe32(image, places[0].record + 28, static_cast<std::uint32_t>(places[2].pictures));
  EXPECT_TRUE(SameThroughAMap(image));

  const std::size_t head = 16 + (3 * 48);
  const std::size_t stretch = places[2].pictures + places[2].pictureBytes - places[0].ranges;
  bn::test::CopyingByteMap map(image, head + stretch);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  Face face = fonts.FaceAt(0);
  ASSERT_TRUE(fonts.Hold(face));
  EXPECT_EQ(fonts.HeldBytes(), stretch);
  Glyph glyph;
  ASSERT_TRUE(face.Find('b', glyph));
  EXPECT_GE(glyph.pictureAt, places[2].pictures);
  EXPECT_LE(glyph.pictureAt + glyph.picture.size(), places[2].pictures + places[2].pictureBytes);

  // With one byte less, the map has no room for the face.
  bn::test::CopyingByteMap small(image, head + stretch - 1);
  FontImage cramped;
  ASSERT_EQ(cramped.Open(small), FontStatus::kOk);
  Face apart = cramped.FaceAt(0);
  EXPECT_FALSE(cramped.Hold(apart));
  // The tables of the second face are together, so its stretch is short enough.
  Face second = cramped.FaceAt(1);
  EXPECT_TRUE(cramped.Hold(second));
}

TEST(FontImage, HoldsAFacesKerningWhereverItLies) {
  // Point the first face at the kerning table of the third. The stretch of the
  // first face then includes the whole second face, and ends after that table.
  ImageFace last = SmallFace(2);
  last.kerning = {{{'a', 'b'}, 20}, {{'a', 'c'}, 21}, {{'d', 'b'}, 22}, {{'d', 'c'}, 23}};
  std::vector<ImageFacePlaces> places;
  std::vector<std::uint8_t> image = FontImageBytes({SmallFace(), SmallFace(1), last}, &places);
  PutLe32(image, places[0].record + 36, static_cast<std::uint32_t>(places[2].kerning));
  EXPECT_TRUE(SameThroughAMap(image));

  const std::size_t head = 16 + (3 * 48);
  const std::size_t stretch = places[2].kerning + 4 - places[0].ranges;
  bn::test::CopyingByteMap map(image, head + stretch);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  Face face = fonts.FaceAt(0);
  ASSERT_TRUE(fonts.Hold(face));
  EXPECT_EQ(fonts.HeldBytes(), stretch);
  Glyph first;
  Glyph second;
  ASSERT_TRUE(face.Find('d', first));
  ASSERT_TRUE(face.Find('c', second));
  EXPECT_EQ(face.Kern(first, second), 23);
  // A face that is not held has no kerning.
  const Face unheld = fonts.FaceAt(1);
  EXPECT_EQ(unheld.Kern(first, second), 0);
  // After the release, the face cannot read its table, even for its own glyphs.
  fonts.ReleaseFaces();
  EXPECT_EQ(fonts.FaceAt(0).Kern(first, second), 0);

  // The stretch also includes a table that comes before the face's other parts.
  // Point the third face at the kerning table of the first.
  PutLe32(image, places[2].record + 36, static_cast<std::uint32_t>(places[0].kerning));
  EXPECT_TRUE(SameThroughAMap(image));
  bn::test::CopyingByteMap again(image);
  FontImage fontsAgain;
  ASSERT_EQ(fontsAgain.Open(again), FontStatus::kOk);
  Face third = fontsAgain.FaceAt(2);
  ASSERT_TRUE(fontsAgain.Hold(third));
  EXPECT_EQ(fontsAgain.HeldBytes(), places[2].pictures + places[2].pictureBytes - places[0].kerning);
  ASSERT_TRUE(third.Find('a', first));
  ASSERT_TRUE(third.Find('b', second));
  EXPECT_EQ(third.Kern(first, second), -4);
}

TEST(FontImage, HoldsAFacesLigaturesWhereverTheyLie) {
  // Point the first face at the ligatures of the third. The stretch of the
  // first face then includes the whole second face, and ends after those
  // ligatures.
  ImageFace last = SmallFace(2);
  last.ligatures = {{.letters = {'a', 'b'}, .glyph = 'e', .extra = -1},
                    {.letters = {'b', 'a'}, .glyph = 'd', .extra = -1},
                    {.letters = {'d', 'd', 'd'}, .glyph = 'c', .extra = -1}};
  std::vector<ImageFacePlaces> places;
  std::vector<std::uint8_t> image = FontImageBytes({SmallFace(), SmallFace(1), last}, &places);
  PutLe32(image, places[0].record + 44, static_cast<std::uint32_t>(places[2].ligatures));
  EXPECT_TRUE(SameThroughAMap(image));

  const std::size_t head = 16 + (3 * 48);
  // The stretch ends after the three ligatures of the third face, which have
  // eight bytes each.
  const std::size_t stretch = places[2].ligatures + 24 - places[0].ranges;
  bn::test::CopyingByteMap map(image, head + stretch);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  Face face = fonts.FaceAt(0);
  ASSERT_TRUE(fonts.Hold(face));
  EXPECT_EQ(fonts.HeldBytes(), stretch);
  Glyph ligature;
  Glyph c;
  ASSERT_TRUE(face.Find('c', c));
  const std::vector<Glyph> letters = GlyphsOf(face, "ddd");
  EXPECT_EQ(face.Ligature(letters, ligature), 3U);
  EXPECT_EQ(ligature.index, c.index);
  EXPECT_EQ(face.Ligature(GlyphsOf(face, "cde"), ligature), 0U);
  // The bits also come from that list, whose ligatures begin with a, b, and d.
  Glyph a;
  Glyph b;
  Glyph d;
  ASSERT_TRUE(face.Find('a', a) && face.Find('b', b) && face.Find('d', d));
  EXPECT_EQ(face.LigatureFirsts(),
            (std::uint64_t{1} << a.index) | (std::uint64_t{1} << b.index) | (std::uint64_t{1} << d.index));
  // A face that is not held has no ligatures.
  EXPECT_EQ(fonts.FaceAt(1).Ligature(letters, ligature), 0U);
  EXPECT_EQ(fonts.FaceAt(1).LigatureFirsts(), 0U);
  fonts.ReleaseFaces();
  EXPECT_EQ(fonts.FaceAt(0).Ligature(letters, ligature), 0U);
  EXPECT_EQ(fonts.FaceAt(0).LigatureFirsts(), 0U);

  // With one byte less, the map has no room for the face.
  bn::test::CopyingByteMap small(image, head + stretch - 1);
  FontImage cramped;
  ASSERT_EQ(cramped.Open(small), FontStatus::kOk);
  Face apart = cramped.FaceAt(0);
  EXPECT_FALSE(cramped.Hold(apart));

  // The stretch also includes a list that comes before the face's other parts.
  // Point the third face at the ligatures of the first.
  PutLe32(image, places[2].record + 44, static_cast<std::uint32_t>(places[0].ligatures));
  EXPECT_TRUE(SameThroughAMap(image));
  bn::test::CopyingByteMap again(image);
  FontImage fontsAgain;
  ASSERT_EQ(fontsAgain.Open(again), FontStatus::kOk);
  Face third = fontsAgain.FaceAt(2);
  ASSERT_TRUE(fontsAgain.Hold(third));
  EXPECT_EQ(fontsAgain.HeldBytes(), places[2].pictures + places[2].pictureBytes - places[0].ligatures);
  EXPECT_EQ(third.Ligature(GlyphsOf(third, "ee"), ligature), 2U);
}

TEST(FontImage, OpenedThroughAMapRejectsWhatItRejectsWhole) {
  ImageFace many = SmallFace(1, kItalic, 24);
  for (std::uint32_t i = 0; i < 40; ++i) {
    many.glyphs[0x100 + (i * 3)] = Block(static_cast<std::uint16_t>(30 + i), 5, 6, 2);
  }
  const std::vector<std::uint8_t> good = FontImageBytes({SmallFace(), many});
  // Truncate the image at every length.
  for (std::size_t length = 0; length < good.size(); ++length) {
    const std::vector<std::uint8_t> cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length));
    ASSERT_TRUE(SameThroughAMap(cut)) << length;
  }
  // A partition has more bytes after the image.
  std::vector<std::uint8_t> longer = good;
  longer.resize(good.size() + 300, 0xFF);
  EXPECT_TRUE(SameThroughAMap(longer));
  // Change every byte in three ways. The map must reject the image if the span
  // does. Otherwise, each face must return the same results, and read only its
  // own stretch.
  for (std::size_t at = 0; at < good.size(); ++at) {
    for (const std::uint8_t change : {std::uint8_t{0x01}, std::uint8_t{0x80}, std::uint8_t{0xFF}}) {
      std::vector<std::uint8_t> image = good;
      image[at] ^= change;
      ASSERT_TRUE(SameThroughAMap(image)) << at << " " << static_cast<int>(change);
    }
  }
}

}  // namespace
