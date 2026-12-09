#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <vector>

#include "byte_map_fakes.h"
#include "draw/font.h"
#include "font_image.h"
#include "outline_image.h"

// Tests of the faces of outlines in a fonts image (draw/font.h). The tests of
// the faces themselves are in font_test.cpp.

namespace {

using bn::draw::Face;
using bn::draw::FaceRole;
using bn::draw::FontImage;
using bn::draw::FontStatus;
using bn::draw::Glyph;
using bn::draw::kBold;
using bn::draw::kItalic;
using bn::draw::OutlineFace;
using bn::draw::OutlineGlyph;
using bn::test::BoxContour;
using bn::test::CopyingByteMap;
using bn::test::ImageFace;
using bn::test::ImageOutlinePlaces;
using bn::test::ImageOutlines;
using bn::test::OutlineOf;
using bn::test::PutLe16;
using bn::test::PutLe32;

// Returns outlines of a role and a style, with a box sized by `size` for each
// of A, B and D, and nothing to draw for a space.
ImageOutlines OutlinesOf(std::uint8_t role, std::uint8_t style, int size) {
  ImageOutlines outlines;
  outlines.role = role;
  outlines.style = style;
  outlines.units = static_cast<std::uint16_t>(1000 + size);
  outlines.ascent = static_cast<std::int16_t>(800 + size);
  outlines.descent = static_cast<std::int16_t>(200 + size);
  outlines.capHeight = static_cast<std::uint16_t>(700 + size);
  outlines.xHeight = static_cast<std::uint16_t>(500 + size);
  outlines.glyphs[' '] = {.advance = 250, .bytes = {}};
  outlines.glyphs['A'] = {.advance = 600, .bytes = OutlineOf({BoxContour(0, 0, size, size)})};
  outlines.glyphs['B'] = {.advance = 610, .bytes = OutlineOf({BoxContour(0, 0, size, 2 * size)})};
  outlines.glyphs['D'] = {.advance = 620, .bytes = OutlineOf({BoxContour(0, 0, size, 3 * size)})};
  return outlines;
}

// Returns a face with one glyph, to precede the outlines in an image.
ImageFace FaceWithAnA() {
  ImageFace face = bn::test::EmptyFace(0, 0, 20);
  face.glyphs['A'] = bn::test::Block(44, 9, 14);
  return face;
}

std::vector<std::uint8_t> ImageOfTwo(std::vector<ImageOutlinePlaces>* places = nullptr) {
  return bn::test::WithOutlines(bn::test::FontImageBytes({FaceWithAnA(), bn::test::EmptyFace(1, kBold, 30)}),
                                {OutlinesOf(0, 0, 100), OutlinesOf(1, kBold | kItalic, 300)}, places);
}

TEST(FontOutlines, ReportTheRoleStyleAndMetricsOfEachFaceAndFindItsGlyphs) {
  const std::vector<std::uint8_t> image = ImageOfTwo();
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  EXPECT_EQ(fonts.Faces(), 2U);
  ASSERT_EQ(fonts.OutlineFaces(), 2U);
  const OutlineFace serif = fonts.OutlinesAt(0);
  ASSERT_TRUE(serif.Valid());
  EXPECT_TRUE(serif.Held());
  EXPECT_EQ(serif.Role(), FaceRole::kSerif);
  EXPECT_EQ(serif.Style(), 0);
  EXPECT_EQ(serif.Units(), 1100);
  EXPECT_EQ(serif.Ascent(), 900);
  EXPECT_EQ(serif.Descent(), 300);
  EXPECT_EQ(serif.CapHeight(), 800);
  EXPECT_EQ(serif.XHeight(), 600);
  EXPECT_EQ(serif.Glyphs(), 4U);
  const OutlineFace sans = fonts.OutlinesAt(1);
  EXPECT_EQ(sans.Role(), FaceRole::kSans);
  EXPECT_EQ(sans.Style(), kBold | kItalic);
  EXPECT_EQ(sans.Units(), 1300);
  EXPECT_FALSE(fonts.OutlinesAt(2).Valid());

  // Find() looks up a glyph by its character, and returns how far it moves the
  // pen and its outline's own bytes.
  OutlineGlyph glyph;
  ASSERT_TRUE(serif.Find('B', glyph));
  EXPECT_EQ(glyph.index, 2U);
  EXPECT_EQ(glyph.advance, 610);
  const std::vector<std::uint8_t> wanted = OutlineOf({BoxContour(0, 0, 100, 200)});
  EXPECT_EQ(std::vector<std::uint8_t>(glyph.outline.begin(), glyph.outline.end()), wanted);
  EXPECT_LE(serif.LastSteps(), OutlineFace::kMostSteps);
  ASSERT_TRUE(sans.Find('D', glyph));
  EXPECT_EQ(glyph.index, 3U);
  const std::vector<std::uint8_t> other = OutlineOf({BoxContour(0, 0, 300, 900)});
  EXPECT_EQ(std::vector<std::uint8_t>(glyph.outline.begin(), glyph.outline.end()), other);
  // A space has a glyph and no outline; a character between two ranges, and
  // one beyond them, has no glyph.
  ASSERT_TRUE(serif.Find(' ', glyph));
  EXPECT_EQ(glyph.advance, 250);
  EXPECT_TRUE(glyph.outline.empty());
  EXPECT_FALSE(serif.Find('C', glyph));
  EXPECT_FALSE(serif.Find('E', glyph));
  EXPECT_FALSE(serif.Find(0x10FFFF, glyph));
  ASSERT_TRUE(serif.GlyphAt(3, glyph));
  EXPECT_EQ(glyph.advance, 620);
  EXPECT_FALSE(serif.GlyphAt(4, glyph));
  // A default-constructed OutlineFace is not valid and has nothing.
  const OutlineFace none;
  EXPECT_FALSE(none.Valid());
  EXPECT_EQ(none.Units(), 0);
  EXPECT_EQ(none.Glyphs(), 0U);
  EXPECT_FALSE(none.Find('A', glyph));
}

TEST(FontOutlines, AreFoundByRoleAndTheNearestStyle) {
  const std::vector<std::uint8_t> image = bn::test::WithOutlines(
      bn::test::FontImageBytes({FaceWithAnA()}),
      {OutlinesOf(0, 0, 100), OutlinesOf(0, kBold, 200), OutlinesOf(1, kItalic, 300), OutlinesOf(1, 0, 400)});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  EXPECT_EQ(fonts.FindOutlines(FaceRole::kSerif, kBold).Units(), 1200);
  EXPECT_FALSE(fonts.FindOutlines(FaceRole::kSerif, kItalic).Valid());
  EXPECT_FALSE(fonts.FindOutlines(FaceRole::kMono, 0).Valid());
  // Bold italic falls back to bold, then italic; either falls back to regular.
  EXPECT_EQ(fonts.NearestOutlines(FaceRole::kSerif, kBold | kItalic).Units(), 1200);
  EXPECT_EQ(fonts.NearestOutlines(FaceRole::kSans, kBold | kItalic).Units(), 1300);
  EXPECT_EQ(fonts.NearestOutlines(FaceRole::kSerif, kItalic).Units(), 1100);
  EXPECT_EQ(fonts.NearestOutlines(FaceRole::kSans, kBold).Units(), 1400);
  EXPECT_FALSE(fonts.NearestOutlines(FaceRole::kMono, kBold).Valid());
}

TEST(FontOutlines, LeaveTheFacesAsTheyWere) {
  const std::vector<std::uint8_t> plain = bn::test::FontImageBytes({FaceWithAnA()});
  FontImage without;
  ASSERT_EQ(without.Open(plain), FontStatus::kOk);
  EXPECT_EQ(without.OutlineFaces(), 0U);
  EXPECT_FALSE(without.OutlinesAt(0).Valid());
  EXPECT_FALSE(without.FindOutlines(FaceRole::kSerif, 0).Valid());
  const std::vector<std::uint8_t> image = ImageOfTwo();
  FontImage with;
  ASSERT_EQ(with.Open(image), FontStatus::kOk);
  Glyph before;
  Glyph after;
  ASSERT_TRUE(without.FaceAt(0).Find('A', before));
  ASSERT_TRUE(with.FaceAt(0).Find('A', after));
  EXPECT_EQ(after.advance, before.advance);
  EXPECT_EQ(after.width, before.width);
  EXPECT_EQ(std::vector<std::uint8_t>(after.picture.begin(), after.picture.end()),
            std::vector<std::uint8_t>(before.picture.begin(), before.picture.end()));
  EXPECT_EQ(with.FaceAt(1).Size(), 30);
}

TEST(FontOutlines, AreReadWhenTheFacesLineRecordsFollowTheirs) {
  const std::vector<std::uint8_t> image =
      bn::test::WithLines(ImageOfTwo(), {bn::test::ImageLines{.underline = -2}, bn::test::ImageLines{.underline = -6}});
  for (const bool mapped : {false, true}) {
    CopyingByteMap map(image);
    FontImage fonts;
    ASSERT_EQ(mapped ? fonts.Open(map) : fonts.Open(image), FontStatus::kOk) << mapped;
    EXPECT_EQ(fonts.Lines(fonts.FaceAt(0)).underline, -2) << mapped;
    EXPECT_EQ(fonts.Lines(fonts.FaceAt(1)).underline, -6) << mapped;
    OutlineFace sans = fonts.OutlinesAt(1);
    ASSERT_TRUE(fonts.Hold(sans)) << mapped;
    EXPECT_EQ(sans.Units(), 1300);
    OutlineGlyph glyph;
    ASSERT_TRUE(sans.Find('D', glyph)) << mapped;
    const std::vector<std::uint8_t> wanted = OutlineOf({BoxContour(0, 0, 300, 900)});
    EXPECT_EQ(std::vector<std::uint8_t>(glyph.outline.begin(), glyph.outline.end()), wanted) << mapped;
    Face face = fonts.FaceAt(0);
    ASSERT_TRUE(fonts.Hold(face)) << mapped;
    Glyph letter;
    EXPECT_TRUE(face.Find('A', letter)) << mapped;
  }
}

TEST(FontOutlines, AreHeldLikeFacesInAnImageOpenedThroughAMap) {
  std::vector<ImageOutlinePlaces> places;
  const std::vector<std::uint8_t> image = ImageOfTwo(&places);
  CopyingByteMap map(image);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  // FontImage maps the header by itself, and then the header with both tables
  // of faces.
  EXPECT_EQ(map.asked, 2U);
  ASSERT_EQ(fonts.OutlineFaces(), 2U);
  OutlineFace face = fonts.OutlinesAt(1);
  ASSERT_TRUE(face.Valid());
  EXPECT_EQ(face.Units(), 1300);
  EXPECT_FALSE(face.Held());
  OutlineGlyph glyph;
  EXPECT_FALSE(face.Find('A', glyph));
  ASSERT_TRUE(fonts.Hold(face));
  EXPECT_TRUE(face.Held());
  EXPECT_EQ(fonts.Held(), 1U);
  // The part of the image that a held face maps holds its ranges, its glyphs
  // and its outlines.
  EXPECT_EQ(fonts.HeldBytes(), (places[1].outlines + places[1].outlineBytes) - places[1].ranges);
  ASSERT_TRUE(face.Find('D', glyph));
  const std::vector<std::uint8_t> wanted = OutlineOf({BoxContour(0, 0, 300, 900)});
  EXPECT_EQ(std::vector<std::uint8_t>(glyph.outline.begin(), glyph.outline.end()), wanted);
  // A face found again while it is held is already held, and holding it again
  // requests nothing from the map.
  const auto asked = map.asked;
  EXPECT_TRUE(fonts.OutlinesAt(1).Held());
  EXPECT_TRUE(fonts.FindOutlines(FaceRole::kSans, kBold | kItalic).Find('A', glyph));
  OutlineFace again = fonts.OutlinesAt(1);
  EXPECT_TRUE(fonts.Hold(again));
  EXPECT_EQ(map.asked, asked);
  EXPECT_EQ(fonts.Held(), 1U);
  // A face and a face of outlines with the same index count as two held faces.
  Face letters = fonts.FaceAt(1);
  ASSERT_TRUE(fonts.Hold(letters));
  EXPECT_EQ(fonts.Held(), 2U);
  EXPECT_FALSE(fonts.OutlinesAt(0).Held());
  fonts.ReleaseFaces();
  EXPECT_EQ(fonts.Held(), 0U);
  EXPECT_FALSE(fonts.OutlinesAt(1).Held());

  // Hold() fails for a face of another image and for a default OutlineFace.
  FontImage other;
  ASSERT_EQ(other.Open(image), FontStatus::kOk);
  OutlineFace theirs = other.OutlinesAt(0);
  EXPECT_FALSE(fonts.Hold(theirs));
  OutlineFace none;
  EXPECT_FALSE(fonts.Hold(none));
  // In an image opened as a span, every face is held from the start.
  EXPECT_TRUE(other.Hold(theirs));
  EXPECT_EQ(other.Held(), 0U);
}

TEST(FontOutlines, AreNotHeldWithoutRoomOrPastTheLimitOnHeldFaces) {
  std::vector<ImageOutlinePlaces> places;
  const std::vector<std::uint8_t> image = ImageOfTwo(&places);
  // Room for the header and the tables of faces, plus one byte less than the
  // part of the image that the first face of outlines maps.
  const std::size_t head = 16 + (2 * 48) + (2 * 36);
  const std::size_t stretch = (places[0].outlines + places[0].outlineBytes) - places[0].ranges;
  CopyingByteMap tight(image, head + stretch - 1);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(tight), FontStatus::kOk);
  OutlineFace face = fonts.OutlinesAt(0);
  EXPECT_FALSE(fonts.Hold(face));
  EXPECT_FALSE(face.Held());
  EXPECT_EQ(fonts.Held(), 0U);
  // With no room for both tables of faces, Open() fails.
  CopyingByteMap tighter(image, head - 1);
  EXPECT_EQ(fonts.Open(tighter), FontStatus::kNoRoom);

  // A FontImage holds at most sixteen faces at once.
  std::vector<ImageOutlines> many;
  many.reserve(17);
  for (int i = 0; i < 17; ++i) {
    many.push_back(OutlinesOf(static_cast<std::uint8_t>(i % 4), static_cast<std::uint8_t>((i / 4) % 4), 100 + i));
  }
  const std::vector<std::uint8_t> large = bn::test::WithOutlines(bn::test::FontImageBytes({FaceWithAnA()}), many);
  CopyingByteMap map(large);
  FontImage all;
  ASSERT_EQ(all.Open(map), FontStatus::kOk);
  for (std::size_t i = 0; i < 17; ++i) {
    OutlineFace one = all.OutlinesAt(i);
    EXPECT_EQ(all.Hold(one), i < FontImage::kMostHeld) << i;
  }
  EXPECT_EQ(all.Held(), FontImage::kMostHeld);
}

TEST(FontOutlines, RejectAnImageWhoseOutlineRecordsAreInvalid) {
  std::vector<ImageOutlinePlaces> places;
  const std::vector<std::uint8_t> sound = ImageOfTwo(&places);
  const auto opens = [](const std::vector<std::uint8_t>& image) {
    FontImage fonts;
    const FontStatus asSpan = fonts.Open(image);
    CopyingByteMap map(image);
    FontImage mapped;
    EXPECT_EQ(mapped.Open(map), asSpan);
    return asSpan == FontStatus::kOk;
  };
  ASSERT_TRUE(opens(sound));
  const std::size_t record = places[1].record;
  const auto size = static_cast<std::uint32_t>(sound.size());
  // A role and a style that are not valid, and no units to the em.
  std::vector<std::uint8_t> image = sound;
  image[record] = 4;
  EXPECT_FALSE(opens(image));
  image = sound;
  image[record + 1] = 4;
  EXPECT_FALSE(opens(image));
  image = sound;
  PutLe16(image, record + 2, 0);
  EXPECT_FALSE(opens(image));
  // Ranges, glyphs or outlines that are not inside the image: where they
  // begin, and how many there are.
  for (const std::size_t field : {16U, 24U, 28U}) {
    image = sound;
    PutLe32(image, record + field, size + 1);
    EXPECT_FALSE(opens(image)) << field;
  }
  image = sound;
  PutLe32(image, record + 12, (size - static_cast<std::uint32_t>(places[1].ranges)) / 12 + 1);
  EXPECT_FALSE(opens(image));
  image = sound;
  PutLe32(image, record + 20, (size - static_cast<std::uint32_t>(places[1].glyphs)) / 8 + 1);
  EXPECT_FALSE(opens(image));
  image = sound;
  PutLe32(image, record + 32, size - static_cast<std::uint32_t>(places[1].outlines) + 1);
  EXPECT_FALSE(opens(image));
  // An image with more faces of outlines than an image may have does not open,
  // even though it holds every one of them. An image with the most it may have
  // opens.
  std::vector<ImageOutlines> most;
  most.reserve(FontImage::kMostOutlineFaces + 1);
  for (std::size_t i = 0; i < FontImage::kMostOutlineFaces; ++i) {
    most.push_back(OutlinesOf(static_cast<std::uint8_t>(i % 4), static_cast<std::uint8_t>((i / 4) % 4), 100));
  }
  EXPECT_TRUE(opens(bn::test::WithOutlines(bn::test::FontImageBytes({FaceWithAnA()}), most)));
  most.push_back(OutlinesOf(0, 0, 100));
  EXPECT_FALSE(opens(bn::test::WithOutlines(bn::test::FontImageBytes({FaceWithAnA()}), most)));
  // More faces of outlines than the image has room to record.
  image = sound;
  PutLe16(image, 12, FontImage::kMostOutlineFaces + 1);
  EXPECT_FALSE(opens(image));
  image = sound;
  image.resize(16 + (2 * 48) + (2 * 36) - 1);
  PutLe32(image, 8, static_cast<std::uint32_t>(image.size()));
  EXPECT_FALSE(opens(image));
}

TEST(FontOutlines, ReturnNoGlyphWhoseOutlineLiesOutsideItsFace) {
  std::vector<ImageOutlinePlaces> places;
  std::vector<std::uint8_t> image = ImageOfTwo(&places);
  // The B of the first face: the test changes its record so that its outline
  // begins a byte before the end of the face's outlines, with its length
  // unchanged.
  const std::size_t glyph = places[0].glyphs + (std::size_t{2} * 8);
  PutLe32(image, glyph + 4, static_cast<std::uint32_t>(places[0].outlineBytes - 1));
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  OutlineGlyph found;
  EXPECT_FALSE(fonts.OutlinesAt(0).Find('B', found));
  EXPECT_TRUE(fonts.OutlinesAt(0).Find('A', found));
  // A range that names a glyph that the face does not have.
  PutLe32(image, places[0].ranges + 8, 100);
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  EXPECT_FALSE(fonts.OutlinesAt(0).Find(' ', found));
}

}  // namespace
