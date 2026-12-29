#include "draw/builtin_face.h"

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include <gtest/gtest.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "core/byte_map.h"
#include "core/endian.h"
#include "core/nor_flash.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "font/paragraph_trial.h"
#include "font/runtime_face.h"

namespace {
using bn::draw::BuiltinFace;
using bn::draw::FaceRole;
namespace core = bn::core;
namespace draw = bn::draw;
namespace font = bn::font_tool;

constexpr std::size_t kPage = 65536;

class BuiltinPack : public testing::Test {
 protected:
  void SetUp() override {
    std::ifstream input(BN_TEST_PACK, std::ios::binary);
    bytes_.resize(BuiltinFace::kPartitionBytes);
    ASSERT_TRUE(input.read(reinterpret_cast<char*>(bytes_.data()), static_cast<std::streamsize>(bytes_.size())));
    ASSERT_EQ(input.peek(), std::ifstream::traits_type::eof());
  }
  std::vector<std::uint8_t> bytes_;
};

TEST_F(BuiltinPack, MapsOnlyTheActiveFontAlongsideTheInstalledInterface) {
  core::MemoryByteMap map(bytes_, kPage, 12);
  draw::FontImage image;
  ASSERT_EQ(image.Open(map), draw::FontStatus::kOk);
  auto screen = image.Find(FaceRole::kUi, 0, 22);
  ASSERT_TRUE(image.Hold(screen));
  ASSERT_TRUE(image.Find(FaceRole::kUi, 0, 30).Valid());
  EXPECT_FALSE(image.Find(FaceRole::kSans, 0, 22).Valid());
  const auto rasterBytes = map.MappedBytes();
  BuiltinFace face;
  for (const auto role : {FaceRole::kSerif, FaceRole::kSans, FaceRole::kMono}) {
    ASSERT_TRUE(face.Open(map, role));
    EXPECT_EQ(map.MappedBytes(), rasterBytes + BuiltinFace::kSlotBytes);
    EXPECT_EQ(face.Metrics(17).height, 0U);
    EXPECT_EQ(face.Metrics(48).height, 0U);
    EXPECT_GT(face.Metrics(18).height, 0U);
    EXPECT_GT(face.Metrics(47).height, face.Metrics(18).height);
    const auto installed = image.Find(role, 0, 30);
    EXPECT_EQ(face.Metrics(30).height, installed.LineHeight());
    EXPECT_EQ(face.Metrics(30).ascent, installed.Ascent());
    EXPECT_EQ(face.Metrics(30).descent, installed.Descent());
    EXPECT_NE(face.Plan().Index('A'), 0U);
    draw::Glyph letter;
    EXPECT_TRUE(screen.Find('A', letter));
  }
  EXPECT_FALSE(face.Open(map, FaceRole::kUi));
  EXPECT_FALSE(face.Plan().IsBound());
  EXPECT_EQ(map.MappedBytes(), rasterBytes);
  image.Close();
  EXPECT_EQ(map.MappedBytes(), 0U);
}

TEST_F(BuiltinPack, RejectsOverlapCorruptionAndInsufficientRoomWithoutLeakingMappings) {
  core::MemoryByteMap shortMap(std::span<const std::uint8_t>(bytes_).first(bytes_.size() - 1));
  core::MemoryByteMap tight(bytes_, kPage, 9);
  core::MemoryByteMap map(bytes_, kPage, 10);
  BuiltinFace face;
  EXPECT_FALSE(face.Open(shortMap, FaceRole::kSerif));
  EXPECT_FALSE(face.Open(tight, FaceRole::kSerif));
  EXPECT_EQ(tight.MappedBytes(), 0U);
  constexpr auto kSlot = BuiltinFace::kImageLimit;
  const auto file = kSlot + BuiltinFace::kHeaderBytes;
  const auto plan = file + core::LoadLe32(bytes_, kSlot + 8);
  ASSERT_LT(plan, bytes_.size());
  for (const std::size_t at :
       std::array<std::size_t, 9>{0, kSlot, kSlot + 4, kSlot + 11, kSlot + 15, kSlot + 16, file - 1, file, plan}) {
    bytes_[at] ^= 0xFFU;
    EXPECT_FALSE(face.Open(map, FaceRole::kSerif)) << at;
    EXPECT_FALSE(face.Plan().IsBound());
    EXPECT_EQ(map.MappedBytes(), 0U);
    bytes_[at] ^= 0xFFU;
  }
  core::StoreLe32(bytes_, 8, static_cast<std::uint32_t>(kSlot + 1));
  EXPECT_FALSE(face.Open(map, FaceRole::kSerif));
  EXPECT_EQ(map.MappedBytes(), 0U);
}

TEST_F(BuiltinPack, RendersEveryFaceFromItsFileAndReusesOnlyItsOwnFlashRecords) {
  core::MemoryByteMap map(bytes_);
  draw::FontImage image;
  ASSERT_EQ(image.Open(map), draw::FontStatus::kOk);
  const auto cache = std::span(bytes_).subspan(BuiltinFace::kStoreAt);
  ASSERT_TRUE(std::ranges::all_of(cache, [](auto byte) { return byte == 0xFF; }));
  core::MemoryNorFlash flash(cache);
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> closeLibrary(library, FT_Done_FreeType);
  font::RuntimeFace::Work work;
  std::array<std::uint8_t, 2048> tables{};
  for (const bool warm : {false, true}) {
    draw::GlyphStore store;
    ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
    for (const auto role : {FaceRole::kSerif, FaceRole::kSans, FaceRole::kMono}) {
      BuiltinFace builtin;
      ASSERT_TRUE(builtin.Open(map, role));
      const auto file = builtin.Plan().Font();
      FT_Face source = nullptr;
      ASSERT_EQ(FT_New_Memory_Face(library, file.data(), static_cast<FT_Long>(file.size()), 0, &source), 0);
      const std::unique_ptr<FT_FaceRec_, decltype(&FT_Done_Face)> close(source, FT_Done_Face);
      font::RuntimeSelection selection;
      ASSERT_TRUE(selection.Select(builtin.Plan(), font::kRuntimeSample, role));
      font::RuntimeFace face;
      ASSERT_TRUE(face.Measure(source, selection, work, tables, 30));
      constexpr std::string_view kText = "AVWoffice";
      const auto measured = face.For(kText, 30);
      ASSERT_EQ(measured.Role(), role);
      auto control = image.Find(role, 0, 30);
      ASSERT_TRUE(image.Hold(control));
      face.Begin();
      for (const char letter : kText) {
        draw::Glyph glyph;
        ASSERT_TRUE(measured.Find(static_cast<unsigned char>(letter), glyph));
        ASSERT_TRUE(face.Request(glyph.index, store));
      }
      EXPECT_EQ(face.hits, warm ? 8U : 0U);
      EXPECT_EQ(face.misses, warm ? 0U : 8U);
      if (!warm) {
        ASSERT_TRUE(face.Draw(source, store, work));
      }
      for (const char letter : kText) {
        draw::Glyph expected;
        draw::Glyph actual;
        const auto code = static_cast<unsigned char>(letter);
        ASSERT_TRUE(control.Find(code, expected));
        ASSERT_TRUE(measured.Find(code, actual));
        EXPECT_EQ(expected.advance, actual.advance);
        EXPECT_TRUE(std::ranges::equal(expected.picture, face.PictureAt(actual.index)));
      }
      image.ReleaseFaces();
    }
  }
}
}  // namespace
