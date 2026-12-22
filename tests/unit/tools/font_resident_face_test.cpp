#include <ft2build.h>  // IWYU pragma: keep (it defines FT_FREETYPE_H)
#include <gtest/gtest.h>
#include FT_FREETYPE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "font/glyph.h"
#include "font/render_check.h"
#include "font/resident_face.h"

// BN_COURIER_PRIME_DIR is the folder that the build downloaded Courier Prime's
// font files into: the real font that these tests keep open.

namespace {

using bn::font_tool::RenderCheckFont;
using bn::font_tool::ResidentFace;
using bn::font_tool::ResidentMemory;

constexpr std::uint16_t kSize = 30;

std::vector<std::uint8_t> FontBytes(const char* file) {
  std::ifstream in(std::string(BN_COURIER_PRIME_DIR) + "/" + file, std::ios::binary);
  EXPECT_TRUE(in.good()) << file;
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// The sum of the checksums of the printable ASCII characters of `bytes`,
// each drawn alone as the builder draws a glyph.
std::uint32_t DrawnAlone(const std::vector<std::uint8_t>& bytes) {
  FT_Library library = nullptr;
  FT_Face face = nullptr;
  EXPECT_EQ(FT_Init_FreeType(&library), 0);
  EXPECT_EQ(FT_New_Memory_Face(library, bytes.data(), static_cast<FT_Long>(bytes.size()), 0, &face), 0);
  EXPECT_EQ(FT_Set_Pixel_Sizes(face, 0, kSize), 0);
  std::uint32_t sum = 0;
  bn::font_tool::GlyphWork work;
  bn::font_tool::Picture picture;
  for (FT_ULong character = bn::font_tool::kRenderCheckFirst; character <= bn::font_tool::kRenderCheckLast;
       ++character) {
    picture.leftMoved = 0;
    picture.rightMoved = 0;
    EXPECT_EQ(bn::font_tool::DrawGlyph(face, FT_Get_Char_Index(face, character), !bn::font_tool::IsItalic(face),
                                       picture, work),
              bn::font_tool::DrawStatus::kDrawn)
        << character;
    sum += bn::font_tool::ChecksumOf(picture);
  }
  FT_Done_Face(face);
  FT_Done_FreeType(library);
  return sum;
}

TEST(ResidentFace, DrawsEachGlyphOfItsSetAsTheBuilderDrawsItAlone) {
  for (const char* file : {"CourierPrime-Regular.ttf", "CourierPrime-Bold.ttf"}) {
    const std::vector<std::uint8_t> bytes = FontBytes(file);
    ResidentFace face;
    ASSERT_TRUE(face.Open(RenderCheckFont{.name = file, .bytes = bytes}, kSize, false, {})) << file;
    EXPECT_TRUE(face.IsOpen());
    EXPECT_EQ(face.Glyphs(), 94U);
    EXPECT_EQ(face.Checksum(), DrawnAlone(bytes)) << file;
  }
}

TEST(ResidentFace, GoesAroundItsSetAndDrawsTheSamePicturesEachTime) {
  const std::vector<std::uint8_t> bytes = FontBytes("CourierPrime-Regular.ttf");
  ResidentFace face;
  ASSERT_TRUE(face.Open(RenderCheckFont{.name = "regular", .bytes = bytes}, kSize, false, {}));
  // Batches of 47 end where the set ends, twice around.
  for (int round = 0; round < 2; ++round) {
    std::uint32_t sum = 0;
    for (int half = 0; half < 2; ++half) {
      const ResidentFace::Batch batch = face.DrawNext(47);
      EXPECT_EQ(batch.drawn, 47U);
      EXPECT_EQ(batch.failed, 0U);
      sum += batch.checksum;
    }
    EXPECT_EQ(sum, face.Checksum()) << round;
  }
  // A batch that passes the end of the set goes on from its start: these
  // three draw the set twice between them.
  const std::uint32_t first = face.DrawNext(90).checksum;
  const ResidentFace::Batch across = face.DrawNext(8);
  EXPECT_EQ(across.drawn, 8U);
  const std::uint32_t last = face.DrawNext(90).checksum;
  EXPECT_EQ(first + across.checksum + last, face.Checksum() * 2);
}

TEST(ResidentFace, HasTheLatinCharactersBeyondAsciiWhenAsked) {
  const std::vector<std::uint8_t> bytes = FontBytes("CourierPrime-Regular.ttf");
  ResidentFace ascii;
  ResidentFace latin;
  ASSERT_TRUE(ascii.Open(RenderCheckFont{.name = "regular", .bytes = bytes}, kSize, false, {}));
  ASSERT_TRUE(latin.Open(RenderCheckFont{.name = "regular", .bytes = bytes}, kSize, true, {}));
  EXPECT_GT(latin.Glyphs(), ascii.Glyphs() + 50);
  EXPECT_NE(latin.Checksum(), ascii.Checksum());
  // Drawing more glyphs takes no less of FreeType's memory.
  EXPECT_GE(latin.Memory().most, ascii.Memory().most);
}

TEST(ResidentFace, DrawsTheSamePicturesWithFreeTypesMemoryInARegionAndReportsWhatItNeeded) {
  const std::vector<std::uint8_t> bytes = FontBytes("CourierPrime-Regular.ttf");
  ResidentFace plain;
  ASSERT_TRUE(plain.Open(RenderCheckFont{.name = "regular", .bytes = bytes}, kSize, true, {}));
  const ResidentMemory fromTheHeap = plain.Memory();
  EXPECT_GT(fromTheHeap.held, 0U);
  EXPECT_GE(fromTheHeap.most, fromTheHeap.held);
  EXPECT_EQ(fromTheHeap.refused, 0U);
  EXPECT_EQ(fromTheHeap.regionMost, 0U);
  EXPECT_GT(fromTheHeap.batch, 0U);

  std::vector<std::uint8_t> region(1048576);
  ResidentFace face;
  ASSERT_TRUE(face.Open(RenderCheckFont{.name = "regular", .bytes = bytes}, kSize, true, region));
  EXPECT_EQ(face.Checksum(), plain.Checksum());
  const ResidentMemory memory = face.Memory();
  // FreeType requests the same memory wherever it comes from.
  EXPECT_EQ(memory.held, fromTheHeap.held);
  EXPECT_EQ(memory.most, fromTheHeap.most);
  EXPECT_EQ(memory.refused, 0U);
  // The region's own figures count its cost for each piece as well.
  EXPECT_GT(memory.regionUsed, memory.held);
  EXPECT_GE(memory.regionMost, memory.regionUsed);
  EXPECT_GE(memory.regionMost, memory.most);
  EXPECT_GE(memory.regionReached, memory.most);
  EXPECT_LE(memory.regionReached, region.size());
  EXPECT_GT(memory.regionLargestFree, 0U);

  // A region as large as what the face reached is enough for it again.
  std::vector<std::uint8_t> snug(memory.regionReached + 4096);
  ResidentFace again;
  ASSERT_TRUE(again.Open(RenderCheckFont{.name = "regular", .bytes = bytes}, kSize, true, snug));
  EXPECT_EQ(again.Checksum(), plain.Checksum());
  EXPECT_EQ(again.Memory().refused, 0U);

  std::array<char, 176> text{};
  bn::font_tool::Describe(memory, text);
  EXPECT_NE(std::string(text.data()).find("in a region"), std::string::npos) << text.data();
  bn::font_tool::Describe(fromTheHeap, text);
  EXPECT_EQ(std::string(text.data()).find("in a region"), std::string::npos) << text.data();
}

TEST(ResidentFace, DoesNotOpenInARegionTooSmallForFreeTypeToStart) {
  const std::vector<std::uint8_t> bytes = FontBytes("CourierPrime-Regular.ttf");
  std::vector<std::uint8_t> region(256);
  ResidentFace face;
  EXPECT_FALSE(face.Open(RenderCheckFont{.name = "regular", .bytes = bytes}, kSize, false, region));
  EXPECT_FALSE(face.IsOpen());
  EXPECT_EQ(face.Glyphs(), 0U);
  EXPECT_EQ(face.DrawNext(12).drawn, 0U);
}

TEST(ResidentFace, DoesNotOpenWhatIsNotAFont) {
  const std::vector<std::uint8_t> bytes(4096, 0x5A);
  ResidentFace face;
  EXPECT_FALSE(face.Open(RenderCheckFont{.name = "noise", .bytes = bytes}, kSize, false, {}));
  EXPECT_FALSE(face.IsOpen());
  EXPECT_EQ(face.Memory().held, 0U);
}

}  // namespace
