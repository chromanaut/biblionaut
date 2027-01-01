#include "draw/builtin_face.h"

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include <gtest/gtest.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <ios>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "byte_map_fakes.h"
#include "core/byte_map.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "core/nor_flash.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "fonts/glyph.h"
#include "fonts/metric_cache.h"
#include "fonts/paragraph_selection.h"
#include "fonts/runtime_face.h"
#include "trials/font_sizes.h"

namespace {
using bn::draw::BuiltinFace;
using bn::draw::FaceRole;
namespace core = bn::core;
namespace draw = bn::draw;

constexpr std::size_t kPage = 65536;

class BuiltinPack : public testing::Test {
 protected:
  std::size_t FirstPlan() const {
    const auto pages = core::LoadLe16(bytes_, BuiltinFace::kImageLimit + 6);
    return (BuiltinFace::kFirstPage + pages) * kPage - core::LoadLe32(bytes_, BuiltinFace::kFirstPage * kPage + 12);
  }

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
    const auto pages = core::LoadLe16(bytes_, BuiltinFace::kImageLimit + 6 + 4 * static_cast<std::size_t>(role));
    EXPECT_EQ(map.MappedBytes(), rasterBytes + kPage * pages);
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
  core::MemoryByteMap tight(bytes_, kPage, 7);
  core::MemoryByteMap map(bytes_, kPage, 10);
  BuiltinFace face;
  EXPECT_FALSE(face.Open(shortMap, FaceRole::kSerif));
  EXPECT_FALSE(face.Open(tight, FaceRole::kSerif));
  EXPECT_EQ(tight.MappedBytes(), 0U);
  constexpr auto kSlot = BuiltinFace::kFirstPage * kPage;
  const auto file = kSlot + BuiltinFace::kHeaderBytes;
  const auto plan = FirstPlan();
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

TEST_F(BuiltinPack, RebindsThePlanAndChecksEachPartitionIndependently) {
  auto other = bytes_;
  other[BuiltinFace::kFirstPage * kPage + BuiltinFace::kHeaderBytes] ^= 1U;
  bn::test::CopyingByteMap pack(bytes_, 10 * kPage);
  bn::test::CopyingByteMap damaged(other, 10 * kPage);
  BuiltinFace::FileChecks checks;
  BuiltinFace face;
  for (const auto id : {BuiltinFace::kFaces[0], BuiltinFace::kFaces[4], BuiltinFace::kFaces[0]}) {
    ASSERT_EQ(face.TryOpen(pack, id, &checks), draw::FontStatus::kOk);
    EXPECT_NE(face.Plan().Index('A'), 0U);
    EXPECT_EQ(face.Plan().Checksum(), core::Crc32(face.Plan().Font()));
    face.Close();
    EXPECT_EQ(pack.MappedBytes(), 0U);
  }
  EXPECT_EQ(face.TryOpen(damaged, BuiltinFace::kFaces[0], &checks), draw::FontStatus::kBadImage);
  EXPECT_EQ(damaged.MappedBytes(), 0U);
  EXPECT_FALSE(face.Plan().IsBound());
}

TEST_F(BuiltinPack, ReusesOnlyTheValidatedDirectoryOfTheSameReadOnlyPack) {
  auto broken = bytes_;
  broken[BuiltinFace::kImageLimit + BuiltinFace::kDirectoryBytes - 1] ^= 1U;
  bn::test::CopyingByteMap pack(bytes_);
  bn::test::CopyingByteMap bad(broken);
  BuiltinFace::FileChecks checks;
  BuiltinFace face;
  const auto open = [&](core::ByteMap& map, std::size_t index) {
    return bn::fonts::RunFaces::OpenBuiltin(face, map, BuiltinFace::kFaces[index], checks,
                                            bn::fonts::RunFaces::Access::kPlan);
  };
  ASSERT_TRUE(open(pack, 0));
  EXPECT_EQ(pack.maps, 4U);  // The header of the raster image, the directory, the measurements, and the plan.
  ASSERT_TRUE(open(pack, 8));
  EXPECT_EQ(pack.maps, 6U);  // Only the measurements and the plan.
  EXPECT_FALSE(open(bad, 0));
  EXPECT_FALSE(open(bad, 8));
  EXPECT_EQ(bad.maps, 4U);
  EXPECT_EQ(bad.MappedBytes(), 0U);
  ASSERT_TRUE(open(pack, 4));
  EXPECT_EQ(pack.maps, 8U);
  face.Close();
  EXPECT_EQ(pack.MappedBytes(), 0U);
  ASSERT_TRUE(face.Open(pack, FaceRole::kSerif));
  EXPECT_EQ(pack.maps, 11U);  // Without FileChecks, Open() always reads the directory.
}

TEST_F(BuiltinPack, LateFileAccessCannotReplaceChecksForAnotherPack) {
  auto broken = bytes_;
  broken[BuiltinFace::kFirstPage * kPage + BuiltinFace::kHeaderBytes] ^= 1U;
  core::MemoryByteMap pack(bytes_);
  core::MemoryByteMap other(broken);
  BuiltinFace::FileChecks checks;
  BuiltinFace old;
  BuiltinFace current;
  constexpr auto kId = BuiltinFace::kFaces.front();
  constexpr auto kAccess = bn::fonts::RunFaces::Access::kPlan;
  ASSERT_TRUE(bn::fonts::RunFaces::OpenBuiltin(old, pack, kId, checks, kAccess));
  ASSERT_TRUE(bn::fonts::RunFaces::OpenBuiltin(current, other, kId, checks, kAccess));
  EXPECT_FALSE(BuiltinFace::MappedFont(old).Bytes().empty());
  EXPECT_TRUE(BuiltinFace::MappedFont(current).Bytes().empty());
  const auto before = other.Maps();
  ASSERT_TRUE(bn::fonts::RunFaces::OpenBuiltin(current, other, kId, checks, kAccess));
  EXPECT_EQ(other.Maps(), before + 2);
  EXPECT_TRUE(BuiltinFace::MappedFont(current).Bytes().empty());
}

TEST_F(BuiltinPack, KeepsOnlyVerifiedTablesMappedBetweenWorkers) {
  core::MemoryByteMap map(bytes_, kPage, 13);
  BuiltinFace::FileChecks checks;
  BuiltinFace face;
  for (const auto id : BuiltinFace::kFaces) {
    ASSERT_TRUE(bn::fonts::RunFaces::OpenBuiltin(face, map, id, checks, bn::fonts::RunFaces::Access::kPlan));
    const auto tables = map.MappedBytes();
    EXPECT_EQ(tables, 2 * kPage);
    EXPECT_TRUE(face.Plan().HasTables());
    EXPECT_FALSE(face.Plan().IsBound());
    EXPECT_TRUE(face.Plan().Font().empty());
    EXPECT_GT(face.Metrics(27).height, 0U);
    const auto glyph = face.Plan().Index('A');
    ASSERT_NE(glyph, 0U);
    for (int pass = 0; pass < 2; ++pass) {
      const BuiltinFace::MappedFont mapped(face);
      ASSERT_FALSE(mapped.Bytes().empty());
      EXPECT_EQ(core::Crc32(mapped.Bytes()), face.Plan().Checksum());
      EXPECT_GT(map.MappedBytes(), tables);
    }
    EXPECT_EQ(map.MappedBytes(), tables);
    EXPECT_EQ(face.Plan().Index('A'), glyph);
    face.Close();
    EXPECT_FALSE(face.Plan().HasTables());
    EXPECT_EQ(map.MappedBytes(), 0U);
  }
}

TEST_F(BuiltinPack, ChecksPinnedMetadataBeforeLayoutAndFileContentsBeforeRasterizing) {
  constexpr auto kSlot = BuiltinFace::kFirstPage * kPage;
  constexpr auto kFile = kSlot + BuiltinFace::kHeaderBytes;
  const auto fileBytes = core::LoadLe32(bytes_, kSlot + 8);
  const auto checksum = core::Crc32(std::span(bytes_).subspan(kFile, fileBytes));
  constexpr auto kId = BuiltinFace::kFaces.front();
  core::MemoryByteMap tight(bytes_, kPage, 1);
  core::MemoryByteMap tables(bytes_, kPage, 3);
  core::MemoryByteMap pack(bytes_, kPage, 13);
  BuiltinFace::FileChecks checks;
  BuiltinFace face;
  EXPECT_EQ(face.TryOpenPlan(tight, kId, checks, checksum), draw::FontStatus::kNoRoom);
  EXPECT_EQ(tight.MappedBytes(), 0U);
  ASSERT_EQ(face.TryOpenPlan(tables, kId, checks, checksum), draw::FontStatus::kOk);
  EXPECT_TRUE(BuiltinFace::MappedFont(face).Bytes().empty());
  EXPECT_NE(face.Plan().Index('A'), 0U);
  face.Close();
  EXPECT_EQ(tables.MappedBytes(), 0U);

  EXPECT_EQ(face.TryOpenPlan(pack, kId, checks, checksum ^ 1U), draw::FontStatus::kBadImage);
  EXPECT_EQ(pack.MappedBytes(), 0U);
  for (const auto at : {kSlot + 11, kSlot + 15, kFile - 1, FirstPlan()}) {
    bytes_[at] ^= 1U;
    EXPECT_EQ(face.TryOpenPlan(pack, kId, checks, checksum), draw::FontStatus::kBadImage);
    EXPECT_EQ(pack.MappedBytes(), 0U);
    bytes_[at] ^= 1U;
  }
  bytes_[kFile] ^= 1U;
  ASSERT_EQ(face.TryOpenPlan(pack, kId, checks, checksum), draw::FontStatus::kOk);
  EXPECT_TRUE(BuiltinFace::MappedFont(face).Bytes().empty());
  face.Close();
  EXPECT_EQ(pack.MappedBytes(), 0U);
  EXPECT_EQ(face.TryOpen(pack, kId, &checks), draw::FontStatus::kBadImage);
  EXPECT_EQ(pack.MappedBytes(), 0U);
}

TEST_F(BuiltinPack, RejectsBadDirectoryEvenWhenOpeningADifferentFace) {
  core::MemoryByteMap map(bytes_, kPage, 10);
  BuiltinFace face;
  const auto dir = std::span(bytes_).subspan(BuiltinFace::kImageLimit, BuiltinFace::kDirectoryBytes);
  dir.back() ^= 1U;
  EXPECT_FALSE(face.Open(map, FaceRole::kSerif));
  const auto last = dir.size() - 8;
  const auto reject = [&] {
    core::StoreLe32(dir, dir.size() - 4, core::Crc32(dir.first(dir.size() - 4)));
    EXPECT_FALSE(face.Open(map, FaceRole::kSerif));
    EXPECT_EQ(map.MappedBytes(), 0U);
  };
  const auto first = core::LoadLe16(dir, last);
  core::StoreLe16(dir, last, first - 1);
  reject();
  core::StoreLe16(dir, last, first);
  core::StoreLe16(dir, last + 2, 0);
  reject();
  core::StoreLe16(dir, last + 2, BuiltinFace::kMaxPages + 1);  // One more page than Open() can map.
  reject();

  // Each face's range is valid alone, but together they run into the glyph
  // store.
  std::uint16_t page = BuiltinFace::kFirstPage;
  for (std::size_t i = 0; i < BuiltinFace::kFiles.size(); ++i) {
    core::StoreLe16(dir, 4 + i * 4, page);
    core::StoreLe16(dir, 6 + i * 4, BuiltinFace::kMaxPages);
    page = static_cast<std::uint16_t>(page + BuiltinFace::kMaxPages);
  }
  reject();
}

TEST_F(BuiltinPack, MatchesCommonMeasurementsAtEverySizeWithoutUsingSnapshotRows) {
  core::MemoryByteMap map(bytes_);
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> closeLibrary(library, FT_Done_FreeType);
  std::array<std::uint8_t, bn::fonts::MetricCache::kBytes> bytes{};
  bn::fonts::MetricCache cache(bytes);
  cache.Clear();
  ASSERT_FALSE(cache.CanProbe());
  for (const auto id : BuiltinFace::kFaces) {
    BuiltinFace builtin;
    ASSERT_TRUE(builtin.Open(map, id));
    const auto& plan = builtin.Plan();
    const auto file = plan.Font();
    FT_Face source = nullptr;
    ASSERT_EQ(FT_New_Memory_Face(library, file.data(), static_cast<FT_Long>(file.size()), 0, &source), 0);
    const std::unique_ptr<FT_FaceRec_, decltype(&FT_Done_Face)> close(source, FT_Done_Face);
    cache.UseBase(builtin);
    ASSERT_TRUE(cache.CanProbe());
    bn::fonts::GlyphMetrics value{};
    EXPECT_FALSE(cache.Find(plan.Checksum() + 1, 0, 30, value));
    EXPECT_FALSE(cache.Find(plan.Checksum(), 0, 17, value));
    EXPECT_FALSE(cache.Find(plan.Checksum(), 0, 48, value));
    EXPECT_FALSE(cache.Find(plan.Checksum(), UINT32_MAX, 30, value));
    ASSERT_NE(plan.Index(0x03A9), 0U);
    EXPECT_FALSE(cache.Find(plan.Checksum(), plan.FontGlyph(plan.Index(0x03A9)), 30, value));
    bn::fonts::GlyphWork work;
    for (auto size = BuiltinFace::kFirstSize; size <= BuiltinFace::kLastSize; ++size) {
      ASSERT_EQ(FT_Set_Pixel_Sizes(source, 0, size), 0);
      // Find the ligatures' glyphs, whether or not they have a character.
      bn::fonts::RuntimeSelection base;
      ASSERT_TRUE(base.Select(plan, "AV office waffle 123", id));
      for (const auto index : base.Indices()) {
        ASSERT_TRUE(cache.Find(plan.Checksum(), plan.FontGlyph(index), size, value));
      }
      for (unsigned code = ' '; code <= '~'; ++code) {
        ASSERT_NE(plan.Index(code), 0U);
        ASSERT_TRUE(cache.Find(plan.Checksum(), plan.FontGlyph(plan.Index(code)), size, value));
      }
      for (std::uint32_t index = 0; index < plan.Glyphs(); ++index) {
        const auto number = plan.FontGlyph(index);
        if (!cache.Find(plan.Checksum(), number, size, value)) {
          continue;
        }
        bn::fonts::Picture measured;
        ASSERT_EQ(bn::fonts::MeasureGlyph(source, number, !bn::fonts::IsItalic(source), measured, work, nullptr,
                                          plan.LightHint(number)),
                  bn::fonts::DrawStatus::kDrawn);
        EXPECT_EQ(value, (bn::fonts::GlyphMetrics{measured.advance, measured.width, measured.height, measured.left,
                                                  measured.top, measured.leftMoved, measured.rightMoved}));
      }
    }
    builtin.Close();
    EXPECT_FALSE(cache.Find(plan.Checksum(), 0, 30, value));
  }
  EXPECT_EQ(cache.Count(), 0U);
  EXPECT_FALSE(cache.Pending());
}

TEST_F(BuiltinPack, MeasuresAndDrawsEveryMappedGlyphInTheReaderWorkspace) {
  core::MemoryByteMap map(bytes_);
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> closeLibrary(library, FT_Done_FreeType);
  bn::fonts::RuntimeFace::Work work;
  bn::fonts::GlyphWork glyph;
  bn::fonts::Picture picture;
  work.BindForDrawing(glyph, picture);
  for (const auto id : BuiltinFace::kFiles) {
    BuiltinFace builtin;
    ASSERT_TRUE(builtin.Open(map, id));
    const auto& plan = builtin.Plan();
    const auto file = plan.Font();
    FT_Face source = nullptr;
    ASSERT_EQ(FT_New_Memory_Face(library, file.data(), static_cast<FT_Long>(file.size()), 0, &source), 0);
    const std::unique_ptr<FT_FaceRec_, decltype(&FT_Done_Face)> close(source, FT_Done_Face);
    ASSERT_TRUE(plan.HasHintMap());
    if (id.family.kind != FaceRole::kFallback) {
      EXPECT_TRUE(plan.LightHint(plan.FontGlyph(plan.Index('x'))));
      EXPECT_FALSE(plan.LightHint(plan.FontGlyph(plan.Index(U'Ж'))));
      EXPECT_FALSE(plan.LightHint(plan.FontGlyph(plan.Index(U'²'))));
    } else {
      constexpr std::array kSamples{U'∑', U'♈', U'☞'};
      const auto sample = plan.Index(kSamples[id.family.number]);
      ASSERT_NE(sample, 0U);
      EXPECT_FALSE(plan.LightHint(plan.FontGlyph(sample)));
    }
    const bool upright = !bn::fonts::IsItalic(source);
    for (const auto pixels : {18U, 30U, 47U}) {
      ASSERT_EQ(FT_Set_Pixel_Sizes(source, 0, pixels), 0);
      for (std::uint32_t i = 0; i < plan.Glyphs(); ++i) {
        const auto number = plan.FontGlyph(i);
        const bool light = plan.LightHint(number);
        bn::fonts::Picture measured;
        const auto status = bn::fonts::MeasureGlyph(source, number, upright, measured, glyph, nullptr, light);
        const auto drawn = bn::fonts::DrawGlyph(source, number, upright, picture, glyph, nullptr, light);
        if (status != bn::fonts::DrawStatus::kDrawn || drawn != bn::fonts::DrawStatus::kDrawn ||
            measured.width != picture.width || measured.height != picture.height || measured.top != picture.top ||
            measured.left != picture.left || measured.advance != picture.advance ||
            measured.leftMoved != picture.leftMoved || measured.rightMoved != picture.rightMoved) {
          ADD_FAILURE() << source->family_name << " " << source->style_name << " " << pixels << " px U+" << std::hex
                        << plan.Character(i) << std::dec << " glyph " << number << " status "
                        << static_cast<int>(status) << " drawn " << static_cast<int>(drawn) << " size "
                        << static_cast<int>(measured.width) << "x" << static_cast<int>(measured.height) << " points "
                        << source->glyph->outline.n_points;
        }
      }
    }
  }
}

TEST_F(BuiltinPack, MapsEveryCharacterInEachTrueTypeFile) {
  core::MemoryByteMap map(bytes_);
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> closeLibrary(library, FT_Done_FreeType);
  for (const auto id : BuiltinFace::kFiles) {
    BuiltinFace builtin;
    ASSERT_TRUE(builtin.Open(map, id));
    const auto& plan = builtin.Plan();
    const auto file = plan.Font();
    FT_Face source = nullptr;
    ASSERT_EQ(FT_New_Memory_Face(library, file.data(), static_cast<FT_Long>(file.size()), 0, &source), 0);
    const std::unique_ptr<FT_FaceRec_, decltype(&FT_Done_Face)> close(source, FT_Done_Face);
    FT_UInt glyph = 0;
    std::size_t count = 0;
    for (auto code = FT_Get_First_Char(source, &glyph); glyph != 0; code = FT_Get_Next_Char(source, code, &glyph)) {
      EXPECT_EQ(plan.FontGlyph(plan.Index(static_cast<std::uint32_t>(code))), glyph) << code;
      ++count;
    }
    EXPECT_GT(count, id.family.kind == FaceRole::kFallback ? 100U : 2900U);
  }
}

TEST_F(BuiltinPack, CoversAWordOnlyWithItsLigaturesQuotesAndFigures) {
  core::MemoryByteMap map(bytes_);
  constexpr draw::FaceId kSerif{{FaceRole::kSerif}};
  BuiltinFace builtin;
  ASSERT_TRUE(builtin.Open(map, kSerif));
  // The sample has every letter of "office", but not its ligature.
  bn::fonts::RuntimeSelection selection;
  ASSERT_TRUE(selection.Select(builtin.Plan(), "‘of ice’", kSerif));
  for (const auto* word : {"of", "if", "foe", "‘ice’", "ice\u2010foe", "fo\u00ADe"}) {
    EXPECT_TRUE(selection.Covers(word)) << word;
  }
  for (const auto* word : {"", "office", "fie", "oz", "ice-foe", "“ice”", "icé", "of\xE2\x80"}) {
    EXPECT_FALSE(selection.Covers(word)) << word;
  }
  constexpr draw::LetterForms kOldstyle{.oldstyleFigures = true};
  bn::fonts::RuntimeSelection figures;
  ASSERT_TRUE(figures.Select(builtin.Plan(), "in 1914", kSerif, nullptr, 40, kOldstyle));
  EXPECT_TRUE(figures.Covers("1914", kOldstyle));
  EXPECT_FALSE(figures.Covers("1914"));
  EXPECT_TRUE(figures.Covers("in"));
}

// Returns a random word of up to `most` parts. Four in five are lowercase
// letters. The others are letters that form a ligature, capitals, digits,
// punctuation, uncommon characters, and invalid UTF-8.
std::string Word(std::mt19937& random, std::size_t most) {
  constexpr std::string_view kLetters = "eeettaaooiinnsshhrrddllucmfwyp";
  constexpr std::array<std::string_view, 20> kOthers{"fi", "fl", "ff",     "ffi", "A", "x",       "7",
                                                     "-",  " ",  "~",      "’",   "“", "—",       "\u202F",
                                                     "‰",  "é",  "\u00AD", "\n",  "→", "\xE2\x80"};
  const auto below = [&random](std::size_t end) { return static_cast<std::size_t>(random()) % end; };
  std::string word;
  const auto parts = 1 + below(most);
  for (std::size_t part = 0; part < parts; ++part) {
    if (below(5) == 0) {
      word += kOthers[below(kOthers.size())];
    } else {
      word += kLetters[below(kLetters.size())];
    }
  }
  return word;
}

TEST_F(BuiltinPack, CoversAWordExactlyWhenItHoldsEveryGlyphThatTheWordNeeds) {
  core::MemoryByteMap map(bytes_);
  std::mt19937 random(20261231);  // NOLINT(bugprone-random-generator-seed)
  std::size_t asked = 0;
  std::size_t covered = 0;
  for (const auto id : BuiltinFace::kFiles) {
    BuiltinFace builtin;
    ASSERT_TRUE(builtin.Open(map, id));
    const auto& plan = builtin.Plan();
    for (int turn = 0; turn < 60; ++turn) {
      const draw::LetterForms forms{.smallCapitals = turn % 3 == 1, .oldstyleFigures = turn % 3 == 2};
      bn::fonts::RuntimeSelection first;
      ASSERT_TRUE(first.Select(plan, Word(random, 20), id, nullptr, 40, forms));
      bn::fonts::RuntimeSelection grown;
      const bool grew = grown.Select(plan, Word(random, 6), id, &first, 40, forms);
      const auto& selection = grew ? grown : first;
      const auto held = [&](std::uint32_t index) { return std::ranges::contains(selection.Indices(), index); };
      for (int i = 0; i < 40; ++i) {
        const auto word = Word(random, 5);
        const bool expected = bn::fonts::CollectParagraph(plan, word, held, true, forms);
        EXPECT_EQ(selection.Covers(word, forms), expected) << testing::PrintToString(word);
        ++asked;
        covered += expected ? 1 : 0;
      }
    }
  }
  // Check that at least a tenth of the words get each answer.
  EXPECT_GT(covered, asked / 10);
  EXPECT_LT(covered, asked - asked / 10);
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
  bn::fonts::RuntimeFace::Work work;
  std::array<std::uint8_t, 2048> tables{};
  for (const bool warm : {false, true}) {
    draw::GlyphStore store;
    ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
    for (const auto id : BuiltinFace::kFaces) {
      const auto role = id.family.kind;
      BuiltinFace builtin;
      ASSERT_TRUE(builtin.Open(map, id));
      const auto file = builtin.Plan().Font();
      FT_Face source = nullptr;
      ASSERT_EQ(FT_New_Memory_Face(library, file.data(), static_cast<FT_Long>(file.size()), 0, &source), 0);
      const std::unique_ptr<FT_FaceRec_, decltype(&FT_Done_Face)> close(source, FT_Done_Face);
      bn::fonts::RuntimeSelection selection;
      ASSERT_TRUE(selection.Select(builtin.Plan(), bn::trials::kRuntimeSample, id));
      bn::fonts::RuntimeFace face;
      ASSERT_TRUE(face.Measure(source, selection, work, tables, 30));
      constexpr std::string_view kText = "AVWoffice";
      const auto measured = face.For(kText, 30);
      ASSERT_EQ(measured.Role(), role);
      ASSERT_EQ(measured.Style(), id.style);
      auto control = image.Find(role, id.style, 30);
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
