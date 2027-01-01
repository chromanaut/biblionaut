#include <ft2build.h>  // IWYU pragma: keep (it defines FT_FREETYPE_H)
#include <gtest/gtest.h>
#include FT_FREETYPE_H
#include FT_TRUETYPE_TABLES_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/checksum.h"
#include "core/endian.h"
#include "core/nor_flash.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "draw/kerning_table.h"
#include "font/build.h"
#include "font/face_plan.h"
#include "font/kerning.h"
#include "font/paragraph_trial.h"
#include "font/preset.h"
#include "font/reader_measure.h"
#include "font/size_metrics.h"
#include "fonts/glyph.h"
#include "layout/face_measure.h"
#include "layout/line_breaker.h"
#include "layout/line_placer.h"
#include "layout/paragraph_setter.h"

namespace {
namespace core = bn::core;
namespace draw = bn::draw;
namespace font_tool = bn::font_tool;
namespace layout = bn::layout;
using font_tool::SizeMetrics;
using Preparation = SizeMetrics::Preparation;
using Coverage = SizeMetrics::Coverage;
using Result = SizeMetrics::Result;
using StoreStatus = draw::GlyphStoreStatus;

constexpr std::array<font_tool::CodePoints, 1> kAscii = {{{32, 126}}};
constexpr std::uint16_t kSize = 31;
constexpr std::string_view kText =
    "AV pairs and office life, for, after and before. An efficient fleet of ships took off. "
    "First  leave the office, then look for the flowers.";

std::vector<std::uint8_t> ReadFont(const std::string& name) {
  std::ifstream input(std::string(BN_TEST_NOTO_DIR) + "/" + name, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

struct Placed {
  std::uint32_t index;
  std::int32_t pen;
  bool operator==(const Placed&) const = default;
};

class Paragraph final : public layout::TextLineSink, public layout::GlyphSink {
 public:
  void OnLine(const layout::TextLine& line) noexcept override { lines.push_back(line); }
  void OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t /*rise*/) noexcept override {
    placed.push_back({glyph.index, pen});
  }
  void OnStep(const Step& /*step*/) noexcept override {}
  void OnPicture(std::int32_t /*pen*/, std::uint16_t /*width*/) noexcept override { ADD_FAILURE(); }

  void Layout(draw::Face face, std::int16_t spacing) {
    layout::FaceMeasure measure;
    measure.SetFace(0, face);
    measure.SetLetterSpacing(0, spacing);
    Layout(measure, measure, 0);
  }

  void Layout(layout::TextMeasure& widths, layout::FaceMeasure& installed, std::uint16_t style) {
    std::vector<layout::LineBreaker::Node> nodes(layout::LineBreaker::kUsualNodes);
    std::vector<layout::ParagraphSetter::Record> records(layout::ParagraphSetter::kUsualRecords);
    layout::ParagraphSetter setter(nodes, records);
    ASSERT_EQ(setter.Begin({.widths = {.first = {}, .rest = 270 * layout::FaceMeasure::kUnitsToAPixel},
                            .hyphenPenalty = 0,
                            .hyphenCosts = {}},
                           widths, *this),
              layout::ParagraphStatus::kOk);
    auto rest = kText;
    for (int i = 0; !rest.empty() && i < 1000; ++i) {
      rest.remove_prefix(setter.AddText(rest, style));
    }
    ASSERT_TRUE(rest.empty());
    bool done = false;
    for (int i = 0; !done && i < 1000; ++i) {
      done = setter.Finish();
    }
    ASSERT_TRUE(done);
    ASSERT_GT(lines.size(), 3U);
    layout::LinePlacer placer(installed);
    for (const auto& line : lines) {
      placer.Begin(*this, 0, 0, line.spaces);
      placer.Add(kText.substr(line.begin, line.end - line.begin), style);
      EXPECT_EQ(placer.End(line.hyphen) * layout::FaceMeasure::kUnitsToAPixel, static_cast<std::int32_t>(line.width));
    }
  }

  std::vector<layout::TextLine> lines;
  std::vector<Placed> placed;
};

void CompareLines(const Paragraph& expected, const Paragraph& actual) {
  ASSERT_EQ(actual.lines.size(), expected.lines.size());
  for (std::size_t i = 0; i < expected.lines.size(); ++i) {
    EXPECT_EQ(actual.lines[i].begin, expected.lines[i].begin);
    EXPECT_EQ(actual.lines[i].end, expected.lines[i].end);
    EXPECT_EQ(actual.lines[i].width, expected.lines[i].width);
    EXPECT_EQ(actual.lines[i].hyphen, expected.lines[i].hyphen);
  }
}

void CompareLayout(const Paragraph& expected, const Paragraph& actual) {
  CompareLines(expected, actual);
  EXPECT_EQ(actual.placed, expected.placed);
}

void CompareGlyph(const draw::Glyph& expected, const draw::StoredGlyph& actual) {
  EXPECT_EQ(actual.advance, expected.advance);
  EXPECT_EQ(actual.leftMoved, expected.leftMoved);
  EXPECT_EQ(actual.rightMoved, expected.rightMoved);
  EXPECT_EQ(actual.left, expected.left);
  EXPECT_EQ(actual.top, expected.top);
  EXPECT_EQ(actual.width, expected.width);
  EXPECT_EQ(actual.height, expected.height);
  EXPECT_TRUE(std::ranges::equal(actual.picture, expected.picture));
}

TEST(SizeMetrics, LaysOutAndDrawsANewSizeWithColdWarmAndEvictedGlyphs) {
  const auto bytes = ReadFont("NotoSans-Regular.ttf");
  SizeMetrics font;
  ASSERT_TRUE(font.Open(bytes, draw::FaceRole::kSans, kAscii));
  EXPECT_FALSE(font.Face().Valid());
  EXPECT_EQ(font.TableBytes(), 0U);
  ASSERT_TRUE(font.Choose(kSize));
  const auto actual = font.Face();
  ASSERT_TRUE(actual.Valid());
  const auto built = font_tool::BuildImage(font_tool::ReadPreset(
      "sizes 31\ncharacters U+0020-U+007E\nsans regular NotoSans-Regular.ttf\n", BN_TEST_NOTO_DIR));
  ASSERT_TRUE(built.ok) << built.error;
  draw::FontImage image;
  ASSERT_EQ(image.Open(built.image), draw::FontStatus::kOk);
  const auto expected = image.FaceAt(0);
  ASSERT_EQ(expected.Size(), actual.Size());
  EXPECT_EQ(expected.Ascent(), actual.Ascent());
  EXPECT_EQ(expected.Descent(), actual.Descent());
  EXPECT_EQ(expected.XHeight(), actual.XHeight());
  EXPECT_EQ(expected.LineHeight(), actual.LineHeight());
  EXPECT_EQ(image.Lines(expected).underline, font.Lines().underline);
  EXPECT_EQ(image.Lines(expected).strikeout, font.Lines().strikeout);
  ASSERT_EQ(expected.Glyphs(), actual.Glyphs());
  EXPECT_LT(font.TableBytes(), built.image.size());
  RecordProperty("table_bytes", static_cast<int>(font.TableBytes()));
  RecordProperty("image_bytes", static_cast<int>(built.image.size()));

  // The font must kern these letters, and have a ligature whose glyph has no
  // character in the requested range. The pairs below include the ligatures'
  // glyphs.
  draw::Glyph r;
  draw::Glyph comma;
  ASSERT_TRUE(actual.Find('r', r) && actual.Find(',', comma));
  ASSERT_NE(actual.Kern(r, comma), 0);
  ASSERT_GT(actual.Ligatures(), 0);
  bool moved = false;
  for (std::uint32_t i = 0; i < expected.Glyphs(); ++i) {
    draw::Glyph a;
    draw::Glyph b;
    ASSERT_TRUE(expected.GlyphAt(i, a) && actual.GlyphAt(i, b));
    EXPECT_EQ(a.advance, b.advance);
    EXPECT_EQ(a.leftMoved, b.leftMoved);
    EXPECT_EQ(a.rightMoved, b.rightMoved);
    moved |= b.leftMoved != 0 || b.rightMoved != 0;
    for (std::uint32_t j = 0; j < expected.Glyphs(); ++j) {
      draw::Glyph next;
      draw::Glyph other;
      ASSERT_TRUE(expected.GlyphAt(j, next) && actual.GlyphAt(j, other));
      EXPECT_EQ(expected.Kern(a, next), actual.Kern(b, other));
    }
  }
  EXPECT_TRUE(moved);
  Paragraph reference;
  reference.Layout(expected, 0);
  ASSERT_TRUE(std::ranges::any_of(reference.placed, [](const Placed& glyph) { return glyph.index > 95; }));
  Paragraph spaced;
  Paragraph measured;
  spaced.Layout(expected, 2);
  measured.Layout(actual, 2);
  CompareLayout(spaced, measured);

  std::vector<std::uint8_t> memory(8 * core::NorFlash::kSectorBytes, 0xff);
  core::MemoryNorFlash flash(memory);
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), StoreStatus::kOk);
  for (int pass = 0; pass < 3; ++pass) {
    SCOPED_TRACE(pass);
    if (pass == 2) {
      StoreStatus status = StoreStatus::kMore;
      while (status == StoreStatus::kMore) {
        status = store.EraseStep(0);
      }
      ASSERT_EQ(status, StoreStatus::kOk);
      ASSERT_GT(flash.Erases(), 0U);
    }
    const auto writes = flash.Writes();
    Paragraph paragraph;
    paragraph.Layout(font.Face(), 0);
    CompareLayout(reference, paragraph);
    EXPECT_EQ(flash.Writes(), writes);
    std::vector<bool> seen(actual.Glyphs());
    int misses = 0;
    for (const auto& placed : paragraph.placed) {
      draw::Glyph glyph;
      ASSERT_TRUE(expected.GlyphAt(placed.index, glyph));
      draw::StoredGlyph picture;
      const auto result = font.PictureFor(placed.index, store, picture);
      ASSERT_EQ(result, pass == 1 || seen[placed.index] ? Result::kHit : Result::kDrawn);
      seen[placed.index] = true;
      misses += result == Result::kDrawn ? 1 : 0;
      CompareGlyph(glyph, picture);
    }
    RecordProperty("misses_" + std::to_string(pass), misses);
    if (pass == 1) {
      EXPECT_EQ(flash.Writes(), writes);
    } else {
      EXPECT_GT(misses, 0);
    }
  }
}

TEST(SizeMetrics, DrawsEveryGlyphIncludingSpacesAndItalicsWhenTheStoreIsFull) {
  const auto bytes = ReadFont("NotoSerif-Italic.ttf");
  SizeMetrics font;
  ASSERT_TRUE(font.Open(bytes, draw::FaceRole::kSerif, kAscii));
  ASSERT_TRUE(font.Choose(kSize));
  const auto built = font_tool::BuildImage(font_tool::ReadPreset(
      "sizes 31\ncharacters U+0020-U+007E\nserif italic NotoSerif-Italic.ttf\n", BN_TEST_NOTO_DIR));
  ASSERT_TRUE(built.ok) << built.error;
  draw::FontImage image;
  ASSERT_EQ(image.Open(built.image), draw::FontStatus::kOk);
  const auto reference = image.FaceAt(0);
  ASSERT_EQ(font.Face().Glyphs(), reference.Glyphs());
  std::vector<std::uint8_t> memory(core::NorFlash::kSectorBytes, 0xff);
  core::MemoryNorFlash flash(memory);
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash, {.groupSectors = 1, .slots = 1}), StoreStatus::kOk);
  for (std::uint32_t index = 0; index < reference.Glyphs(); ++index) {
    draw::Glyph glyph;
    ASSERT_TRUE(reference.GlyphAt(index, glyph));
    draw::StoredGlyph picture;
    ASSERT_EQ(font.PictureFor(index, store, picture), Result::kDrawn) << index;
    CompareGlyph(glyph, picture);
  }
  EXPECT_EQ(flash.Erases(), 0U);
  draw::StoredGlyph kept;
  EXPECT_EQ(font.PictureFor(0, store, kept), Result::kHit);
  EXPECT_EQ(font.PictureFor(reference.Glyphs(), store, kept), Result::kFailed);
}

TEST(SizeMetrics, MeasuresAParagraphOnceAndKeepsItsIndicesAsCoverageGrows) {
  const auto bytes = ReadFont("NotoSans-Regular.ttf");
  SizeMetrics font;
  ASSERT_TRUE(font.Open(bytes, draw::FaceRole::kSans, kAscii));
  ASSERT_EQ(font.PrepareParagraph(kSize, kText, 64), Preparation::kReady);
  const auto count = font.Face().Glyphs();
  EXPECT_EQ(font.LastMeasured(), count);
  RecordProperty("plan_bytes", static_cast<int>(font.PlanBytes()));
  RecordProperty("paragraph_measured", static_cast<int>(count));
  RecordProperty("paragraph_bytes", static_cast<int>(font.TableBytes()));

  SizeMetrics full;
  ASSERT_TRUE(full.Open(bytes, draw::FaceRole::kSans, kAscii));
  ASSERT_TRUE(full.Choose(kSize));
  EXPECT_LT(count, full.LastMeasured());
  EXPECT_LT(font.TableBytes(), full.TableBytes());
  RecordProperty("full_measured", static_cast<int>(full.LastMeasured()));
  RecordProperty("full_bytes", static_cast<int>(full.TableBytes()));
  EXPECT_EQ(font.Face().XHeight(), full.Face().XHeight());
  draw::Glyph hyphen;
  ASSERT_TRUE(font.Face().Find('-', hyphen));

  const auto built = font_tool::BuildImage(font_tool::ReadPreset(
      "sizes 31\ncharacters U+0020-U+007E\nsans regular NotoSans-Regular.ttf\n", BN_TEST_NOTO_DIR));
  ASSERT_TRUE(built.ok) << built.error;
  draw::FontImage image;
  ASSERT_EQ(image.Open(built.image), draw::FontStatus::kOk);
  std::vector<std::uint8_t> memory(8 * core::NorFlash::kSectorBytes, 0xff);
  core::MemoryNorFlash flash(memory);
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), StoreStatus::kOk);
  Paragraph original;
  original.Layout(font.Face(), 0);
  for (const std::int16_t spacing : {std::int16_t{0}, std::int16_t{2}}) {
    Paragraph reference;
    Paragraph paragraph;
    reference.Layout(image.FaceAt(0), spacing);
    paragraph.Layout(font.Face(), spacing);
    CompareLines(reference, paragraph);
    ASSERT_EQ(paragraph.placed.size(), reference.placed.size());
    for (std::size_t i = 0; i < reference.placed.size(); ++i) {
      EXPECT_EQ(paragraph.placed[i].pen, reference.placed[i].pen);
      draw::Glyph expected;
      ASSERT_TRUE(image.FaceAt(0).GlyphAt(reference.placed[i].index, expected));
      draw::StoredGlyph picture;
      ASSERT_NE(font.PictureFor(paragraph.placed[i].index, store, picture), Result::kFailed);
      CompareGlyph(expected, picture);
    }
  }

  ASSERT_EQ(font.PrepareParagraph(kSize, kText, count), Preparation::kReady);
  EXPECT_EQ(font.LastMeasured(), 0U);
  ASSERT_EQ(font.PrepareParagraph(kSize, "!123", count), Preparation::kLimit);
  ASSERT_EQ(font.PrepareParagraph(32, kText, 1), Preparation::kLimit);
  EXPECT_EQ(font.LastMeasured(), 0U);
  EXPECT_EQ(font.Face().Size(), kSize);
  EXPECT_EQ(font.Face().Glyphs(), count);
  draw::Glyph added;
  EXPECT_FALSE(font.Face().Find('!', added));

  // These characters come before the letters in the font's plan, including the
  // letters of ligatures whose glyph has no ASCII character.
  ASSERT_EQ(font.PrepareParagraph(kSize, "!123", count + 4), Preparation::kReady);
  EXPECT_EQ(font.LastMeasured(), 4U);
  ASSERT_TRUE(font.Face().Find('!', added));
  EXPECT_GE(added.index, count);
  Paragraph grown;
  grown.Layout(font.Face(), 0);
  CompareLayout(original, grown);
  for (const auto& placed : grown.placed) {
    draw::StoredGlyph picture;
    EXPECT_EQ(font.PictureFor(placed.index, store, picture), Result::kHit);
  }
  ASSERT_TRUE(font.Choose(kSize));
  EXPECT_EQ(font.LastMeasured(), full.Face().Glyphs() - count - 4);
  Paragraph expanded;
  expanded.Layout(font.Face(), 0);
  CompareLayout(original, expanded);
}

TEST(SizeMetrics, MatchesTheDefaultCharacterSetAcrossSizes) {
  const auto bytes = ReadFont("NotoSans-Regular.ttf");
  SizeMetrics font;
  SizeMetrics full;
  ASSERT_TRUE(font.Open(bytes, draw::FaceRole::kSans, font_tool::DefaultCharacters()));
  RecordProperty("plan_bytes", static_cast<int>(font.PlanBytes()));
  ASSERT_TRUE(full.Open(bytes, draw::FaceRole::kSans, font_tool::DefaultCharacters()));
  std::vector<std::uint8_t> memory(8 * core::NorFlash::kSectorBytes, 0xff);
  core::MemoryNorFlash flash(memory);
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), StoreStatus::kOk);
  for (const std::uint16_t size : {kSize, std::uint16_t{30}}) {
    SCOPED_TRACE(size);
    ASSERT_TRUE(full.Choose(size));
    ASSERT_EQ(font.PrepareParagraph(size, kText, 64), Preparation::kReady);
    EXPECT_EQ(font.LastMeasured(), font.Face().Glyphs());
    EXPECT_LT(font.LastMeasured(), full.LastMeasured());
    EXPECT_EQ(font.PlanBytes(), full.PlanBytes());
    const auto prefix = std::to_string(size) + "px_";
    RecordProperty(prefix + "full_measured", static_cast<int>(full.LastMeasured()));
    RecordProperty(prefix + "paragraph_measured", static_cast<int>(font.LastMeasured()));
    RecordProperty(prefix + "full_bytes", static_cast<int>(full.TableBytes()));
    RecordProperty(prefix + "paragraph_bytes", static_cast<int>(font.TableBytes()));
    Paragraph reference;
    Paragraph paragraph;
    reference.Layout(full.Face(), 0);
    paragraph.Layout(font.Face(), 0);
    CompareLines(reference, paragraph);
    ASSERT_EQ(paragraph.placed.size(), reference.placed.size());
    for (std::size_t i = 0; i < reference.placed.size(); ++i) {
      EXPECT_EQ(paragraph.placed[i].pen, reference.placed[i].pen);
      draw::StoredGlyph picture;
      ASSERT_NE(full.PictureFor(reference.placed[i].index, store, picture), Result::kFailed);
      EXPECT_EQ(font.PictureFor(paragraph.placed[i].index, store, picture), Result::kHit);
    }
    ASSERT_EQ(font.PrepareParagraph(size, "\xC2\xAD\xFF", 64), Preparation::kReady);
    EXPECT_EQ(font.LastMeasured(), 1U);
    draw::Glyph replacement;
    EXPECT_TRUE(font.Face().Find(0xFFFD, replacement));
  }
}

TEST(SizeMetrics, UsesAMappedTableForTheSameParagraphWithoutKeepingTheIndex) {
  const auto bytes = ReadFont("NotoSans-Regular.ttf");
  const auto& ranges = font_tool::DefaultCharacters();
  SizeMetrics host;
  ASSERT_TRUE(host.Open(bytes, draw::FaceRole::kSans, ranges));
  const auto image = host.KerningImage();
  ASSERT_FALSE(image.empty());
  std::array<std::uint8_t, draw::KerningTable::WorkBytes(64)> work{};
  SizeMetrics mapped;
  ASSERT_TRUE(mapped.Open(bytes, draw::FaceRole::kSans, ranges, SizeMetrics::MappedKerning{image, work}));
  EXPECT_TRUE(mapped.KerningImage().empty());
  EXPECT_LT(mapped.PlanBytes(), host.PlanBytes());
  RecordProperty("mapped_plan_bytes", static_cast<int>(mapped.PlanBytes()));
  RecordProperty("mapped_image_bytes", static_cast<int>(image.size()));
  for (const std::uint16_t size : {kSize, std::uint16_t{30}}) {
    SCOPED_TRACE(size);
    for (const auto text : {kText, std::string_view("!123 fjord")}) {
      work.fill(0xAA);
      ASSERT_EQ(host.PrepareParagraph(size, text, 64), Preparation::kReady);
      ASSERT_EQ(mapped.PrepareParagraph(size, text, 64), Preparation::kReady);
      EXPECT_EQ(mapped.LastMeasured(), host.LastMeasured());
      EXPECT_EQ(mapped.TableBytes(), host.TableBytes());
      const auto expected = host.Face();
      const auto actual = mapped.Face();
      ASSERT_EQ(expected.Glyphs(), actual.Glyphs());
      const auto used = draw::KerningTable::WorkBytes(actual.Glyphs());
      if (size == kSize && text == kText) {
        RecordProperty("paragraph_work_bytes", static_cast<int>(used));
      }
      EXPECT_TRUE(std::ranges::all_of(std::span(work).subspan(used), [](auto b) { return b == 0xAA; }));
      // The face must not refer to `work`.
      work.fill(0xAA);
      for (std::uint32_t i = 0; i < actual.Glyphs(); ++i) {
        draw::Glyph a;
        draw::Glyph b;
        ASSERT_TRUE(expected.GlyphAt(i, a) && actual.GlyphAt(i, b));
        EXPECT_EQ(a.kernFirst, b.kernFirst);
        EXPECT_EQ(a.kernSecond, b.kernSecond);
        for (std::uint32_t j = 0; j < actual.Glyphs(); ++j) {
          draw::Glyph c;
          draw::Glyph d;
          ASSERT_TRUE(expected.GlyphAt(j, c) && actual.GlyphAt(j, d));
          EXPECT_EQ(expected.Kern(a, c), actual.Kern(b, d));
        }
      }
      Paragraph reference;
      Paragraph paragraph;
      reference.Layout(expected, 0);
      paragraph.Layout(actual, 0);
      CompareLayout(reference, paragraph);
    }
  }
}

TEST(SizeMetrics, PreservesThePreviousSizeWhenMappedKerningRunsOutOfSpace) {
  const auto bytes = ReadFont("NotoSans-Regular.ttf");
  SizeMetrics host;
  ASSERT_TRUE(host.Open(bytes, draw::FaceRole::kSans, kAscii));
  const auto image = host.KerningImage();
  ASSERT_EQ(host.PrepareParagraph(kSize, kText, 64), Preparation::kReady);
  const auto needed = draw::KerningTable::WorkBytes(host.Face().Glyphs());
  ASSERT_GT(needed, 0U);
  std::vector<std::uint8_t> work(needed - 1);
  SizeMetrics mapped;
  const SizeMetrics::MappedKerning input{image, work};
  EXPECT_FALSE(mapped.Open(bytes, draw::FaceRole::kSans, font_tool::DefaultCharacters(), input));
  ASSERT_TRUE(mapped.Open(bytes, draw::FaceRole::kSans, kAscii, input));
  ASSERT_EQ(mapped.PrepareParagraph(30, "AV", 64), Preparation::kReady);
  const auto count = mapped.Face().Glyphs();
  const auto before = work;
  EXPECT_EQ(mapped.PrepareParagraph(kSize, kText, 64), Preparation::kLimit);
  EXPECT_EQ(mapped.Face().Size(), 30U);
  EXPECT_EQ(mapped.Face().Glyphs(), count);
  EXPECT_EQ(mapped.LastMeasured(), 0U);
  EXPECT_EQ(before, work);
  EXPECT_FALSE(mapped.Choose(kSize));
  EXPECT_FALSE(mapped.Face().Valid());
}

TEST(SizeMetrics, KeepsTheFaceWhenAMappedSelectionNeedsMoreThanTheMostGlyphs) {
  const auto bytes = ReadFont("NotoSans-Regular.ttf");
  SizeMetrics host;
  ASSERT_TRUE(host.Open(bytes, draw::FaceRole::kSans, kAscii));
  const auto image = host.KerningImage();
  // `work` has room for more glyphs, so only kMostGlyphs limits the face.
  constexpr auto kMost = draw::KerningTable::kMostGlyphs;
  std::vector<std::uint8_t> work(2 * draw::KerningTable::WorkBytes(kMost));
  SizeMetrics mapped;
  ASSERT_TRUE(mapped.Open(bytes, draw::FaceRole::kSans, kAscii, SizeMetrics::MappedKerning{image, work}));
  // These 61 characters, the missing glyph, the space, and the hyphen reach the
  // limit.
  constexpr std::string_view kFull = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz012345678";
  constexpr std::string_view kOver = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
  ASSERT_EQ(mapped.PrepareParagraph(kSize, kFull, 1000), Preparation::kReady);
  ASSERT_EQ(mapped.Face().Glyphs(), kMost);
  // One more glyph at this size, and too many glyphs at another size.
  EXPECT_EQ(mapped.PrepareParagraph(kSize, "9", 1000), Preparation::kLimit);
  EXPECT_EQ(mapped.PrepareParagraph(30, kOver, 1000), Preparation::kLimit);
  EXPECT_EQ(mapped.LastMeasured(), 0U);
  EXPECT_EQ(mapped.Face().Size(), kSize);
  EXPECT_EQ(mapped.Face().Glyphs(), kMost);
  EXPECT_EQ(mapped.PrepareParagraph(kSize, kFull, 1000), Preparation::kReady);
  EXPECT_EQ(mapped.LastMeasured(), 0U);
}

TEST(SizeMetrics, AddsLigaturesForNewSequencesAndPrefersTheTypographicHyphen) {
  const auto bytes = ReadFont("NotoSans-Regular.ttf");
  constexpr std::array<font_tool::CodePoints, 4> kCoverage = {
      {{32, 126}, {0xE9, 0xE9}, {0x2010, 0x2010}, {0xFB03, 0xFB03}}};
  SizeMetrics font;
  ASSERT_TRUE(font.Open(bytes, draw::FaceRole::kSans, kCoverage));
  ASSERT_EQ(font.PrepareParagraph(kSize, "f i", 6), Preparation::kReady);
  EXPECT_EQ(font.LastMeasured(), 6U);  // The missing glyph, space, x, hyphen, f, and i.
  draw::Glyph glyph;
  EXPECT_FALSE(font.Face().Find('-', glyph));
  ASSERT_TRUE(font.Face().Find(0x2010, glyph));
  layout::FaceMeasure measure;
  measure.SetFace(0, font.Face());
  draw::Glyph hyphen;
  ASSERT_TRUE(measure.HyphenGlyph(0, hyphen));
  EXPECT_EQ(hyphen.index, glyph.index);
  EXPECT_FALSE(font.Face().Find(0xFB03, glyph));
  ASSERT_EQ(font.PrepareParagraph(kSize, "ffi", 6), Preparation::kLimit);
  ASSERT_EQ(font.PrepareParagraph(kSize, "ffi", 16), Preparation::kReady);
  EXPECT_GT(font.LastMeasured(), 0U);
  std::array<draw::Glyph, 3> letters;
  ASSERT_TRUE(font.Face().Find('f', letters[0]));
  letters[1] = letters[0];
  ASSERT_TRUE(font.Face().Find('i', letters[2]));
  draw::Glyph joined;
  ASSERT_EQ(font.Face().Ligature(letters, joined), 3U);
  ASSERT_TRUE(font.Face().Find(0xFB03, glyph));
  EXPECT_EQ(joined.index, glyph.index);
  EXPECT_EQ(font.Face().Ligature(std::span(letters).first(2), joined), 2U);
  EXPECT_EQ(font.Face().Ligature(std::span(letters).last(2), joined), 2U);
  ASSERT_EQ(font.PrepareParagraph(kSize, "éé", 16), Preparation::kReady);
  EXPECT_EQ(font.LastMeasured(), 1U);
  EXPECT_TRUE(font.Face().Find(0xE9, glyph));
}

class OpenFont {
 public:
  explicit OpenFont(const std::string& name = "NotoSans-Regular.ttf") : bytes_(ReadFont(name)) {
    if (FT_Init_FreeType(&library_) == 0) {
      if (FT_New_Memory_Face(library_, bytes_.data(), static_cast<FT_Long>(bytes_.size()), 0, &face_) != 0) {
        face_ = nullptr;
      }
    }
  }
  OpenFont(const OpenFont&) = delete;
  OpenFont& operator=(const OpenFont&) = delete;
  ~OpenFont() {
    if (face_ != nullptr) {
      FT_Done_Face(face_);
    }
    if (library_ != nullptr) {
      FT_Done_FreeType(library_);
    }
  }
  FT_Face Face() const { return face_; }

 private:
  const std::vector<std::uint8_t> bytes_;
  FT_Library library_ = nullptr;
  FT_Face face_ = nullptr;
};

TEST(SizeMetrics, DistinguishesTheFirstHintFromTheSlowestOnACoarseClock) {
  bn::fonts::ParagraphTimes times;
  times.Add({.hinting = 0});
  times.Add({.hinting = 7, .stems = 2});
  times.Add({.hinting = 3, .stems = 1});
  EXPECT_EQ(times.loads, 3U);
  EXPECT_EQ(times.firstHint, 0U);
  EXPECT_EQ(times.laterHints, 10U);
  EXPECT_EQ(times.slowestHint, 7U);
  EXPECT_EQ(times.slowestAt, 2U);
  EXPECT_EQ(times.stems, 3U);
}

TEST(SizeMetrics, ChecksReaderWidthsAndFallsBackBeforeBreakingLines) {
  const auto bytes = ReadFont("NotoSerif-Regular.ttf");
  const OpenFont font("NotoSerif-Regular.ttf");
  ASSERT_NE(font.Face(), nullptr);
  SizeMetrics host;
  ASSERT_TRUE(host.Open(bytes, draw::FaceRole::kSerif, font_tool::DefaultCharacters()));
  const auto data = host.PlanImage();
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, data));
  const auto built = font_tool::BuildImage(font_tool::ReadPreset(
      "sizes 30\ncharacters U+0020-U+007E U+2010 U+2019\nserif regular NotoSerif-Regular.ttf\n", BN_TEST_NOTO_DIR));
  ASSERT_TRUE(built.ok) << built.error;
  draw::FontImage image;
  ASSERT_EQ(image.Open(built.image), draw::FontStatus::kOk);
  layout::FaceMeasure installed;
  installed.SetFace(2, image.FaceAt(0));
  using Trial = font_tool::ReaderMeasure;
  Trial trial(plan);
  Trial::Work work;
  EXPECT_TRUE(Trial::Eligible(installed, 2, kText));
  EXPECT_TRUE(Trial::Eligible(installed, 2, "AV\n\nA waffle."));
  EXPECT_FALSE(Trial::Eligible(installed, 2, "AV\ncafé"));
  EXPECT_FALSE(Trial::Eligible(installed, 2, "AV\tA"));
  EXPECT_FALSE(Trial::Eligible(installed, 2, "AV and Αθήνα"));
  EXPECT_FALSE(Trial::Eligible(installed, 2, "bad \xff"));
  installed.SetSmallCapitals(2, true);
  EXPECT_FALSE(Trial::Eligible(installed, 2, kText));
  installed.SetSmallCapitals(2, false);
  installed.SetLetterSpacing(2, 1);
  EXPECT_FALSE(Trial::Eligible(installed, 2, kText));
  installed.SetLetterSpacing(2, 0);
  // Old-style figures change only the widths of figures.
  installed.SetOldstyleFigures(2, true);
  EXPECT_TRUE(Trial::Eligible(installed, 2, "Five officers"));
  EXPECT_FALSE(Trial::Eligible(installed, 2, "5 officers"));
  installed.SetOldstyleFigures(2, false);
  EXPECT_TRUE(Trial::Eligible(installed, 2, "5 officers"));
  EXPECT_FALSE(trial.Prepare(font.Face(), "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789!?.,", work,
                             installed));
  const auto tick = []() noexcept {
    static std::uint64_t time = 0;
    return ++time;
  };
  bn::fonts::ParagraphTimes fresh{.now = tick};
  ASSERT_TRUE(trial.Prepare(font.Face(), kText, work, installed, &fresh));
  EXPECT_EQ(trial.measured, 31U);
  EXPECT_EQ(fresh.loads, trial.measured);
  EXPECT_EQ(fresh.selection, 1U);
  EXPECT_EQ(fresh.size, 1U);
  EXPECT_EQ(fresh.firstHint, 1U);
  EXPECT_EQ(fresh.laterHints, 30U);
  EXPECT_EQ(fresh.stems, 31U);
  EXPECT_EQ(fresh.tables, 2U);
  EXPECT_EQ(fresh.slowestHint, 1U);
  EXPECT_EQ(fresh.slowestAt, 1U);
  EXPECT_EQ(trial.SpaceWidth(2), installed.SpaceWidth(2));
  const std::array<std::uint8_t, 3> ends{2, 3, 6};
  std::array<std::uint16_t, 3> widths{}, hyphens{}, last{}, expected{}, breaks{}, finalWidths{};
  installed.Measure("office", 2, ends, expected, breaks, finalWidths);
  trial.Measure("office", 2, ends, widths, hyphens, last);
  EXPECT_EQ(widths, expected);
  EXPECT_EQ(hyphens, breaks);
  EXPECT_EQ(last, finalWidths);
  EXPECT_EQ(trial.checks, 2U);
  EXPECT_EQ(trial.differences, 0U);
  // The line breaks must not need `work` or the FreeType face.
  work = {};
  Paragraph control;
  control.Layout(installed, installed, 2);
  Paragraph actual;
  actual.Layout(trial, installed, 2);
  CompareLayout(control, actual);
  EXPECT_GT(trial.checks, 2U);
  EXPECT_EQ(trial.differences, 0U);
  // No pixel size is set in the reopened face. Only the 9 has no measurement.
  const OpenFont reopened("NotoSerif-Regular.ttf");
  ASSERT_NE(reopened.Face(), nullptr);
  EXPECT_FALSE(trial.Reuse("office 9", installed));
  bn::fonts::ParagraphTimes partial{.now = tick};
  ASSERT_TRUE(trial.Prepare(reopened.Face(), "office 9", work, installed, &partial));
  EXPECT_EQ(trial.measured, 1U);
  EXPECT_EQ(partial.loads, 1U);
  EXPECT_EQ(partial.size, 1U);
  EXPECT_EQ(partial.firstHint, 1U);
  EXPECT_EQ(partial.laterHints, 0U);
  EXPECT_EQ(partial.stems, 1U);
  EXPECT_EQ(partial.tables, 2U);
  work = {};
  ASSERT_TRUE(trial.Reuse(kText, installed));
  EXPECT_EQ(trial.measured, 0U);
  Paragraph reused;
  reused.Layout(trial, installed, 2);
  CompareLayout(control, reused);
  EXPECT_EQ(trial.differences, 0U);
  ASSERT_TRUE(trial.Reuse("office 9", installed));
  const std::array<std::uint8_t, 1> end{1};
  std::array<std::uint16_t, 1> digit{}, hyphen{}, lineEnd{};
  trial.Measure("9", 2, end, digit, hyphen, lineEnd);
  EXPECT_EQ(trial.differences, 0U);
  // If the widths differ, the trial returns the installed face's width.
  installed.SetLetterSpacing(2, 3);
  installed.Measure("office", 2, ends, expected, breaks, finalWidths);
  trial.Measure("office", 2, ends, widths, hyphens, last);
  EXPECT_EQ(trial.differences, 1U);
  EXPECT_EQ(widths, expected);
  EXPECT_EQ(hyphens, breaks);
  EXPECT_EQ(last, finalWidths);
  // These glyphs do not fit together with the earlier ones, so Prepare()
  // selects them again alone. The times include both attempts.
  bn::fonts::ParagraphTimes retried{.now = tick};
  ASSERT_TRUE(trial.Prepare(reopened.Face(), "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!?;:", work, installed, &retried));
  EXPECT_EQ(retried.loads, trial.measured);
  EXPECT_EQ(retried.selection, 2U);
  EXPECT_EQ(retried.size, 1U);
  EXPECT_EQ(retried.tables, 2U);
}

TEST(SizeMetrics, KeepsReaderSelectionsWithinTheAvailableMemoryBudget) {
  using Trial = font_tool::ReaderMeasure;
  const auto bytes = ReadFont("NotoSerif-Regular.ttf");
  const OpenFont font("NotoSerif-Regular.ttf");
  ASSERT_NE(font.Face(), nullptr);
  SizeMetrics host;
  ASSERT_TRUE(host.Open(bytes, draw::FaceRole::kSerif, font_tool::DefaultCharacters()));
  const auto data = host.PlanImage();
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, data));
  layout::FaceMeasure installed;
  Trial::Work work;
  constexpr std::size_t kPsram = std::size_t{2} * 1024 * 1024;
  for (const std::size_t memory : {kPsram - 1, kPsram}) {
    SCOPED_TRACE(memory);
    Trial trial(plan, memory);
    EXPECT_EQ(trial.Slots(), memory < kPsram ? 1U : 8U);
    // Without the ligature's glyph, its letters are not enough.
    ASSERT_TRUE(trial.Prepare(font.Face(), "f i", work, installed));
    EXPECT_FALSE(trial.Reuse("ffi", installed));
    ASSERT_TRUE(trial.Prepare(font.Face(), "ffi", work, installed));
    EXPECT_GT(trial.measured, 0U);
    EXPECT_TRUE(trial.Reuse("ffi", installed));
    // Each text fits alone, but both together exceed the limit of 64 glyphs.
    constexpr std::string_view kFirst = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    constexpr std::string_view kSecond = "abcdefghijklmnopqrstuvwxyz!?.,;:";
    ASSERT_TRUE(trial.Prepare(font.Face(), kFirst, work, installed));
    EXPECT_FALSE(trial.Prepare(font.Face(), std::string(kFirst) + std::string(kSecond), work, installed));
    EXPECT_TRUE(trial.Reuse(kFirst, installed));
    ASSERT_TRUE(trial.Prepare(font.Face(), kSecond, work, installed));
    EXPECT_TRUE(trial.Reuse(kSecond, installed));
    EXPECT_EQ(trial.Reuse(kFirst, installed), memory >= kPsram);
    trial.Forget();
    EXPECT_FALSE(trial.Reuse(kFirst, installed));
    EXPECT_FALSE(trial.Reuse(kSecond, installed));
  }
}

TEST(SizeMetrics, KeepsReaderWidthsWhenItReplacesOrSwitchesSelections) {
  using Trial = font_tool::ReaderMeasure;
  const auto bytes = ReadFont("NotoSerif-Regular.ttf");
  const OpenFont font("NotoSerif-Regular.ttf");
  ASSERT_NE(font.Face(), nullptr);
  SizeMetrics host;
  ASSERT_TRUE(host.Open(bytes, draw::FaceRole::kSerif, font_tool::DefaultCharacters()));
  const auto data = host.PlanImage();
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, data));
  const auto built = font_tool::BuildImage(font_tool::ReadPreset(
      "sizes 30\ncharacters U+0020-U+007E U+2010\nserif regular NotoSerif-Regular.ttf\n", BN_TEST_NOTO_DIR));
  ASSERT_TRUE(built.ok) << built.error;
  draw::FontImage image;
  ASSERT_EQ(image.Open(built.image), draw::FontStatus::kOk);
  layout::FaceMeasure installed;
  installed.SetFace(0, image.FaceAt(0));
  Trial::Work work;
  // The glyphs of both texts do not fit in one selection. Both have the letters
  // of the last word, at different indices.
  constexpr std::string_view kFirst = "ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789 dog";
  constexpr std::string_view kSecond = "a lazy cat naps; quick brown foxes jump over the dog";
  for (const std::size_t memory : {std::size_t{0}, std::size_t{2} * 1024 * 1024}) {
    SCOPED_TRACE(memory);
    Trial trial(plan, memory);
    // The trial compares each width with the installed face's, and counts the
    // differences.
    const auto compare = [&](std::string_view text) {
      std::array<std::uint8_t, 64> ends{};
      std::array<std::uint16_t, 64> widths{};
      std::array<std::uint16_t, 64> hyphens{};
      std::array<std::uint16_t, 64> last{};
      const auto count = text.size();
      for (std::size_t i = 0; i < count; ++i) {
        ends[i] = static_cast<std::uint8_t>(i + 1);
      }
      const auto before = trial.checks;
      trial.Measure(text, 0, std::span(ends).first(count), std::span(widths).first(count),
                    std::span(hyphens).first(count), std::span(last).first(count));
      EXPECT_GT(trial.checks, before);
      EXPECT_EQ(trial.differences, 0U) << text;
    };
    ASSERT_TRUE(trial.Prepare(font.Face(), kFirst, work, installed));
    compare(kFirst);
    ASSERT_TRUE(trial.Prepare(font.Face(), kSecond, work, installed));
    EXPECT_FALSE(trial.Slots() == 1 && trial.Reuse(kFirst, installed));
    compare(kSecond);
    if (trial.Slots() > 1) {
      ASSERT_TRUE(trial.Reuse(kFirst, installed));
      compare(kFirst);
      ASSERT_TRUE(trial.Reuse(kSecond, installed));
      compare(kSecond);
    }
  }
}

TEST(SizeMetrics, RejectsShortGlyphBuffersAndCanReuseThem) {
  const OpenFont font;
  auto* face = font.Face();
  ASSERT_NE(face, nullptr);
  ASSERT_EQ(FT_Set_Pixel_Sizes(face, 0, 31), 0);
  const auto index = FT_Get_Char_Index(face, 'H');
  ASSERT_NE(index, 0U);
  font_tool::ParagraphBuffers buffers;
  font_tool::ParagraphTrial trial;
  auto& work = trial.work;
  auto& picture = trial.picture;
  const auto draw = [&] { return bn::fonts::DrawGlyph(face, index, true, picture, work); };
  const auto measure = [&] { return bn::fonts::MeasureGlyph(face, index, true, picture, work); };
  bn::fonts::GlyphBatch batch;
  const auto drawInBatch = [&] {
    batch.Clear();
    batch.Hint(face, index);
    batch.LineUpStems(work);
    return batch.Render(face->glyph->library, 0, picture);
  };
  ASSERT_EQ(draw(), bn::fonts::DrawStatus::kDrawn);
  ASSERT_TRUE(picture.stemsLinedUp);
  const auto sum = bn::fonts::ChecksumOf(picture);
  const auto check = [&](auto& buffer) {
    buffer.Bind({});
    EXPECT_EQ(draw(), bn::fonts::DrawStatus::kTooLarge);
    EXPECT_TRUE(buffer.Overflowed());
    EXPECT_EQ(drawInBatch(), bn::fonts::DrawStatus::kTooLarge);
    // Measuring a glyph needs no buffer for pixels.
    const bool pixels = static_cast<const void*>(&buffer) == &picture.bytes;
    EXPECT_EQ(measure(), pixels ? bn::fonts::DrawStatus::kDrawn : bn::fonts::DrawStatus::kTooLarge);
    buffers.Bind(trial);
    EXPECT_EQ(drawInBatch(), bn::fonts::DrawStatus::kDrawn);
    EXPECT_EQ(bn::fonts::ChecksumOf(picture), sum);
    EXPECT_EQ(draw(), bn::fonts::DrawStatus::kDrawn);
    EXPECT_EQ(bn::fonts::ChecksumOf(picture), sum);
  };
  buffers.Bind(trial);
  check(work.points);
  check(work.stems.edges);
  check(work.stems.crossings);
  check(work.stems.stems);
  check(work.stems.merged);
  check(work.stems.moves);
  check(picture.bytes);
  EXPECT_EQ(work.Bytes() + picture.bytes.Capacity(), sizeof(buffers));
}

TEST(SizeMetrics, MapsEveryCharacterAndLigatureInTheOriginalOrder) {
  const auto bytes = ReadFont("NotoSans-Regular.ttf");
  const OpenFont fontFile;
  ASSERT_NE(fontFile.Face(), nullptr);
  for (const auto ranges : {std::span<const font_tool::CodePoints>(kAscii),
                            std::span<const font_tool::CodePoints>(font_tool::DefaultCharacters())}) {
    SCOPED_TRACE(ranges.size());
    SizeMetrics host;
    ASSERT_TRUE(host.Open(bytes, draw::FaceRole::kSans, ranges));
    const auto reference = font_tool::PlanMeasurements(fontFile.Face(), ranges);
    const auto image = host.PlanImage();
    draw::FacePlan plan;
    ASSERT_TRUE(plan.Bind(bytes, image));
    EXPECT_EQ(plan.Font().data(), bytes.data());
    EXPECT_EQ(plan.Checksum(), core::Crc32(bytes));
    ASSERT_EQ(plan.Glyphs(), reference.fontGlyphs.size());
    EXPECT_EQ(plan.Index(0x10FFFF), 0U);
    for (std::uint32_t i = 0; i < plan.Glyphs(); ++i) {
      EXPECT_EQ(plan.FontGlyph(i), reference.fontGlyphs[i]);
      if (i != 0 && i <= reference.characters.size()) {
        const auto code = reference.characters[i - 1];
        EXPECT_EQ(plan.Index(code), i);
        EXPECT_EQ(plan.Character(i), code);
      } else {
        EXPECT_EQ(plan.Character(i), draw::FacePlan::kUnencoded);
      }
    }
    ASSERT_EQ(plan.Ligatures(), reference.ligatures.ligatures.size());
    ASSERT_GT(plan.Ligatures(), 0U);
    for (std::size_t i = 0; i < plan.Ligatures(); ++i) {
      EXPECT_EQ(plan.LigatureAt(i), reference.ligatures.ligatures[i]);
    }
    RecordProperty(ranges.size() == 1 ? "ascii_image_bytes" : "default_image_bytes", static_cast<int>(image.size()));
  }
}

TEST(SizeMetrics, ChoosesACompleteMappedFaceThatFitsTheWorkspace) {
  constexpr std::array<font_tool::CodePoints, 4> kRanges = {{{' ', ' '}, {',', '.'}, {'A', 'V'}, {'a', 'z'}}};
  const auto bytes = ReadFont("NotoSans-Regular.ttf");
  SizeMetrics host;
  ASSERT_TRUE(host.Open(bytes, draw::FaceRole::kSans, kRanges));
  const auto image = host.PlanImage();
  std::array<std::uint8_t, 8192> scratch{};
  std::array<std::uint8_t, 4096> tables{};
  const SizeMetrics::Workspace work{scratch, tables};
  SizeMetrics mapped;
  {
    draw::FacePlan plan;
    ASSERT_TRUE(plan.Bind(bytes, image));
    ASSERT_TRUE(mapped.OpenMapped(plan, draw::FaceRole::kSans, work));
  }
  ASSERT_TRUE(host.Choose(kSize));
  ASSERT_TRUE(mapped.Choose(kSize));
  ASSERT_GT(host.Face().Ligatures(), 0U);
  EXPECT_EQ(mapped.Face().Ligatures(), host.Face().Ligatures());
  EXPECT_EQ(mapped.Face().Glyphs(), host.Face().Glyphs());
  Paragraph expected;
  Paragraph actual;
  expected.Layout(host.Face(), 0);
  actual.Layout(mapped.Face(), 0);
  CompareLayout(expected, actual);
}

TEST(SizeMetrics, ReopensABoundFaceAndKeepsLayoutAndCachedPicturesAcrossGrowth) {
  const auto bytes = ReadFont("NotoSans-Regular.ttf");
  SizeMetrics host;
  ASSERT_TRUE(host.Open(bytes, draw::FaceRole::kSans, font_tool::DefaultCharacters()));
  const auto image = host.PlanImage();
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, image));
  std::array<std::uint8_t, 8192> scratch{};
  std::array<std::uint8_t, 4096> tables{};
  const SizeMetrics::Workspace work{scratch, tables};
  SizeMetrics mapped;
  std::vector<std::uint8_t> memory(8 * core::NorFlash::kSectorBytes, 0xff);
  core::MemoryNorFlash flash(memory);
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), StoreStatus::kOk);
  for (const std::uint16_t size : {kSize, std::uint16_t{30}}) {
    SCOPED_TRACE(size);
    ASSERT_TRUE(mapped.OpenMapped(plan, draw::FaceRole::kSans, work));
    EXPECT_EQ(mapped.PlanBytes(), 0U);
    EXPECT_TRUE(mapped.PlanImage().empty());
    for (const auto text : {kText, std::string_view("!123 fjord été")}) {
      ASSERT_EQ(host.PrepareParagraph(size, text, 64), Preparation::kReady);
      ASSERT_EQ(mapped.PrepareParagraph(size, text, 64), Preparation::kReady);
      EXPECT_EQ(mapped.LastMeasured(), host.LastMeasured());
      EXPECT_EQ(mapped.TableBytes(), host.TableBytes());
      Paragraph expected;
      Paragraph actual;
      expected.Layout(host.Face(), 0);
      actual.Layout(mapped.Face(), 0);
      CompareLayout(expected, actual);
      for (const auto& glyph : actual.placed) {
        draw::StoredGlyph picture;
        ASSERT_NE(host.PictureFor(glyph.index, store, picture), Result::kFailed);
        EXPECT_EQ(mapped.PictureFor(glyph.index, store, picture), Result::kHit);
      }
    }
  }
  RecordProperty("owned_plan_bytes", static_cast<int>(mapped.PlanBytes()));
  RecordProperty("bound_view_bytes", static_cast<int>(sizeof(plan)));
}

TEST(SizeMetrics, ReusesUnencodedLigaturesWhenReplacingASelectionWithoutReopening) {
  const auto bytes = ReadFont("NotoSans-Regular.ttf");
  SizeMetrics host;
  ASSERT_TRUE(host.Open(bytes, draw::FaceRole::kSans, kAscii));
  const auto image = host.PlanImage();
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, image));
  std::array<std::uint8_t, 8192> scratch{};
  std::array<std::uint8_t, 4096> tables{};
  const SizeMetrics::Workspace work{scratch, tables};
  SizeMetrics mapped;
  std::vector<std::uint8_t> memory(8 * core::NorFlash::kSectorBytes, 0xff);
  core::MemoryNorFlash flash(memory);
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), StoreStatus::kOk);
  draw::StoredGlyph picture;
  ASSERT_TRUE(mapped.OpenMapped(plan, draw::FaceRole::kSans, work));
  std::uint32_t original = 0;
  for (const auto text : {std::string_view("9ffi"), std::string_view("!? ffi")}) {
    if (original != 0) {
      EXPECT_EQ(mapped.PrepareParagraph(kSize, text, mapped.Face().Glyphs()), Preparation::kLimit);
    }
    ASSERT_EQ(mapped.PrepareParagraph(kSize, text, 64, Coverage::kReplace), Preparation::kReady);
    if (original != 0) {
      EXPECT_EQ(mapped.LastMeasured(), 2U);
      draw::Glyph dropped;
      EXPECT_FALSE(mapped.Face().Find('9', dropped));
    }
    std::array<draw::Glyph, 3> letters;
    ASSERT_TRUE(mapped.Face().Find('f', letters[0]));
    letters[1] = letters[0];
    ASSERT_TRUE(mapped.Face().Find('i', letters[2]));
    draw::Glyph joined;
    ASSERT_EQ(mapped.Face().Ligature(letters, joined), 3U);
    EXPECT_NE(joined.index, original);
    EXPECT_EQ(mapped.PictureFor(joined.index, store, picture), original == 0 ? Result::kDrawn : Result::kHit);
    original = joined.index;
  }
}

TEST(SizeMetrics, ReplacesAFullSelectionAndDeclinesAnOversizedParagraph) {
  const auto bytes = ReadFont("NotoSans-Regular.ttf");
  SizeMetrics host;
  ASSERT_TRUE(host.Open(bytes, draw::FaceRole::kSans, font_tool::DefaultCharacters()));
  const auto image = host.PlanImage();
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, image));
  std::array<std::uint8_t, 8192> scratch{};
  std::array<std::uint8_t, 4096> tables{};
  SizeMetrics mapped;
  ASSERT_TRUE(mapped.OpenMapped(plan, draw::FaceRole::kSans, {scratch, tables}));
  constexpr std::string_view kFull = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz012345678";
  const auto over = std::string(kFull) + "9";
  ASSERT_EQ(mapped.PrepareParagraph(kSize, kFull, 1000), Preparation::kReady);
  ASSERT_EQ(mapped.Face().Glyphs(), 64U);
  RecordProperty("full_selection_scratch", static_cast<int>(mapped.ScratchBytes()));
  RecordProperty("full_selection_tables", static_cast<int>(mapped.TableBytes()));
  EXPECT_EQ(mapped.PrepareParagraph(kSize, kText, 1000), Preparation::kLimit);
  ASSERT_EQ(mapped.PrepareParagraph(kSize, kText, 1000, Coverage::kReplace), Preparation::kReady);
  EXPECT_LT(mapped.LastMeasured(), mapped.Face().Glyphs());
  RecordProperty("replacement_measured", static_cast<int>(mapped.LastMeasured()));
  RecordProperty("replacement_scratch", static_cast<int>(mapped.ScratchBytes()));
  RecordProperty("replacement_tables", static_cast<int>(mapped.TableBytes()));
  const auto before = tables;
  EXPECT_EQ(mapped.PrepareParagraph(kSize, over, 1000, Coverage::kReplace), Preparation::kLimit);
  EXPECT_EQ(mapped.LastMeasured(), 0U);
  EXPECT_EQ(tables, before);
  scratch.fill(0xAA);
  ASSERT_EQ(host.PrepareParagraph(kSize, kText, 64), Preparation::kReady);
  Paragraph expected;
  Paragraph actual;
  expected.Layout(host.Face(), 0);
  actual.Layout(mapped.Face(), 0);
  CompareLayout(expected, actual);
  ASSERT_EQ(mapped.PrepareParagraph(kSize, std::string(10000, 'A'), 5, Coverage::kReplace), Preparation::kReady);
  EXPECT_EQ(mapped.Face().Glyphs(), 5U);
  EXPECT_EQ(mapped.LastMeasured(), 0U);
}

TEST(SizeMetrics, PreservesDrawingAtTheOldSizeWhenEitherBufferIsOneByteShort) {
  const auto bytes = ReadFont("NotoSans-Regular.ttf");
  SizeMetrics host;
  ASSERT_TRUE(host.Open(bytes, draw::FaceRole::kSans, kAscii));
  const auto image = host.PlanImage();
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, image));
  std::array<std::uint8_t, 8192> scratch{};
  std::array<std::uint8_t, 4096> tables{};
  SizeMetrics mapped;
  ASSERT_TRUE(mapped.OpenMapped(plan, draw::FaceRole::kSans, {scratch, tables}));
  ASSERT_EQ(mapped.PrepareParagraph(kSize, kText, 64), Preparation::kReady);
  const auto scratchBytes = mapped.ScratchBytes();
  const auto layoutBytes = mapped.TableBytes() - sizeof(std::uint32_t) * mapped.Face().Glyphs();
  ASSERT_GT(scratchBytes, 1U);
  ASSERT_GT(layoutBytes, 1U);
  for (const bool shortScratch : {true, false}) {
    SCOPED_TRACE(shortScratch);
    const SizeMetrics::Workspace small{std::span(scratch).first(scratchBytes - (shortScratch ? 1 : 0)),
                                       std::span(tables).first(layoutBytes - (shortScratch ? 0 : 1))};
    ASSERT_TRUE(mapped.OpenMapped(plan, draw::FaceRole::kSans, small));
    ASSERT_EQ(mapped.PrepareParagraph(20, "AV", 64), Preparation::kReady);
    const auto before = tables;
    EXPECT_EQ(mapped.PrepareParagraph(kSize, kText, 64, Coverage::kReplace), Preparation::kLimit);
    EXPECT_EQ(mapped.Face().Size(), 20);
    EXPECT_EQ(tables, before);
    EXPECT_EQ(mapped.LastMeasured() == 0, shortScratch);
    std::vector<std::uint8_t> memory(8 * core::NorFlash::kSectorBytes, 0xff);
    core::MemoryNorFlash flash(memory);
    draw::GlyphStore store;
    ASSERT_EQ(store.Open(flash), StoreStatus::kOk);
    draw::Glyph a;
    ASSERT_TRUE(mapped.Face().Find('A', a));
    draw::StoredGlyph picture;
    EXPECT_EQ(mapped.PictureFor(a.index, store, picture), Result::kDrawn);
  }
  ASSERT_TRUE(mapped.OpenMapped(plan, draw::FaceRole::kSans,
                                {std::span(scratch).first(scratchBytes), std::span(tables).first(layoutBytes)}));
  ASSERT_EQ(mapped.PrepareParagraph(kSize, kText, 64), Preparation::kReady);
}

TEST(SizeMetrics, MatchesAFreshFaceWhenReplacingAcrossSizesInUprightAndItalic) {
  struct Step {
    std::uint16_t size;
    std::string_view text;
  };
  // Change the size with the same text, then the text, and then both.
  constexpr std::array<Step, 4> kSteps = {{{20, "AV office"}, {kSize, "AV office"}, {kSize, "fleet, Ax!"}, {20, "AV"}}};
  for (const std::string name : {"NotoSans-Regular.ttf", "NotoSerif-Italic.ttf"}) {
    SCOPED_TRACE(name);
    const auto bytes = ReadFont(name);
    SizeMetrics host;
    ASSERT_TRUE(host.Open(bytes, draw::FaceRole::kSans, kAscii));
    const auto image = host.PlanImage();
    draw::FacePlan plan;
    ASSERT_TRUE(plan.Bind(bytes, image));
    std::array<std::uint8_t, 8192> scratch{};
    std::array<std::uint8_t, 4096> tables{};
    SizeMetrics mapped;
    ASSERT_TRUE(mapped.OpenMapped(plan, draw::FaceRole::kSans, {scratch, tables}));
    for (const auto& step : kSteps) {
      SCOPED_TRACE(step.text);
      SizeMetrics fresh;
      ASSERT_TRUE(fresh.Open(bytes, draw::FaceRole::kSans, kAscii));
      ASSERT_EQ(fresh.PrepareParagraph(step.size, step.text, 64), Preparation::kReady);
      for (auto* font : {&host, &mapped}) {
        SCOPED_TRACE(font == &mapped);
        ASSERT_EQ(font->PrepareParagraph(step.size, step.text, 64, Coverage::kReplace), Preparation::kReady);
        ASSERT_EQ(font->Face().Size(), step.size);
        ASSERT_EQ(font->Face().Glyphs(), fresh.Face().Glyphs());
        EXPECT_EQ(font->Face().XHeight(), fresh.Face().XHeight());
        EXPECT_EQ(font->Lines().underline, fresh.Lines().underline);
        for (std::uint32_t i = 0; i < fresh.Face().Glyphs(); ++i) {
          draw::Glyph expected;
          draw::Glyph actual;
          ASSERT_TRUE(fresh.Face().GlyphAt(i, expected) && font->Face().GlyphAt(i, actual));
          EXPECT_EQ(actual.advance, expected.advance);
          EXPECT_EQ(actual.width, expected.width);
          EXPECT_EQ(actual.height, expected.height);
          EXPECT_EQ(actual.left, expected.left);
          EXPECT_EQ(actual.top, expected.top);
          EXPECT_EQ(actual.leftMoved, expected.leftMoved);
          EXPECT_EQ(actual.rightMoved, expected.rightMoved);
        }
      }
    }
  }
}

TEST(SizeMetrics, RejectsAPlanForAnotherFontOrInconsistentTables) {
  const auto bytes = ReadFont("NotoSans-Regular.ttf");
  SizeMetrics host;
  ASSERT_TRUE(host.Open(bytes, draw::FaceRole::kSans, kAscii));
  const auto image = host.PlanImage();
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, image));
  EXPECT_FALSE(plan.Bind(std::span(bytes).first(bytes.size() - 1), image));
  EXPECT_FALSE(plan.IsBound());
  // OpenMapped() closes the earlier face even if it fails.
  ASSERT_EQ(host.PrepareParagraph(kSize, "AV", 64), Preparation::kReady);
  ASSERT_TRUE(host.Face().Valid());
  EXPECT_FALSE(host.OpenMapped(plan, draw::FaceRole::kSans, {}));
  EXPECT_FALSE(host.Face().Valid());
  const auto first = draw::FacePlan::kHeaderBytes;
  const auto glyphs = first + std::size_t{4} * core::LoadLe32(image, 8);
  const auto substitutions = glyphs + std::size_t{4} * core::LoadLe32(image, 12);
  ASSERT_GT(core::LoadLe32(image, 16), 0U);
  const auto kerning = substitutions + std::size_t{8} * core::LoadLe32(image, 16);
  auto changed = image;
  changed[first] ^= 1U;
  EXPECT_FALSE(plan.Bind(bytes, changed));
  for (const auto offset : {first, glyphs, glyphs + 4, substitutions, substitutions + 6, kerning}) {
    SCOPED_TRACE(offset);
    changed = image;
    core::StoreLe16(changed, offset, UINT16_MAX);
    core::StoreLe32(changed, changed.size() - 4, core::Crc32(std::span(changed).first(changed.size() - 4)));
    EXPECT_FALSE(plan.Bind(bytes, changed));
    EXPECT_EQ(plan.Glyphs(), 0U);
    EXPECT_FALSE(plan.Kerning().IsOpen());
  }
}

TEST(SizeMetrics, MatchesTheFullKerningTablesForTheDefaultCharacterSet) {
  const OpenFont fontFile;
  const auto face = fontFile.Face();
  ASSERT_NE(face, nullptr);
  const auto plan = font_tool::PlanMeasurements(face, font_tool::DefaultCharacters());
  const auto table = [face](FT_ULong tag) {
    FT_ULong length = 0;
    EXPECT_EQ(FT_Load_Sfnt_Table(face, tag, 0, nullptr, &length), 0);
    std::vector<std::uint8_t> data(length);
    EXPECT_EQ(FT_Load_Sfnt_Table(face, tag, 0, data.data(), &length), 0);
    return data;
  };
  std::vector<std::uint16_t> glyphs;
  for (const auto glyph : std::span(plan.fontGlyphs).subspan(1)) {
    glyphs.push_back(static_cast<std::uint16_t>(glyph));
  }
  std::ranges::sort(glyphs);
  glyphs.erase(std::ranges::unique(glyphs).begin(), glyphs.end());
  const auto full =
      font_tool::ReadKerning(table(FT_MAKE_TAG('G', 'P', 'O', 'S')), table(FT_MAKE_TAG('G', 'D', 'E', 'F')), glyphs);
  const auto units = face->units_per_EM;
  const auto expanded = std::span(full.pairs).size_bytes();
  EXPECT_GT(plan.kerning.Bytes(), 0U);
  EXPECT_LT(plan.kerning.Bytes(), expanded);
  RecordProperty("pair_bytes", static_cast<int>(expanded));
  RecordProperty("index_bytes", static_cast<int>(plan.kerning.Bytes()));
  const auto pairs = font_tool::FacePairsOf(full, plan.fontGlyphs, kSize, units);
  const auto expected = font_tool::MakeKerningClasses(plan.fontGlyphs.size(), pairs);
  const auto actual = plan.kerning.ClassesFor(plan.fontGlyphs, kSize, units);
  ASSERT_TRUE(expected.fits && actual.fits);
  EXPECT_EQ(actual.firstOf, expected.firstOf);
  EXPECT_EQ(actual.secondOf, expected.secondOf);
  EXPECT_EQ(actual.table, expected.table);
  EXPECT_EQ(actual.pairs, expected.pairs);
  EXPECT_EQ(actual.clipped, expected.clipped);
}

TEST(SizeMetrics, KernsBothSidesOfAnUnencodedLigatureAsTheFaceGrows) {
  const OpenFont fontFile;
  const auto face = fontFile.Face();
  ASSERT_NE(face, nullptr);
  auto plan = font_tool::PlanMeasurements(face, kAscii);
  const auto letter = [](char ch) { return static_cast<std::uint32_t>(ch - ' ' + 1); };
  const auto joined = std::ranges::find_if(plan.ligatures.ligatures, [&](const auto& row) {
    return row.first == letter('f') && row.second == letter('i') && row.third == 0;
  });
  ASSERT_NE(joined, plan.ligatures.ligatures.end());
  ASSERT_GT(joined->glyph, plan.characters.size());
  // The font may have no kerning for these glyphs, so add it.
  const auto ligature = static_cast<std::uint16_t>(plan.fontGlyphs[joined->glyph]);
  const auto left = static_cast<std::uint16_t>(plan.fontGlyphs[letter('r')]);
  const auto right = static_cast<std::uint16_t>(plan.fontGlyphs[letter(',')]);
  font_tool::FontKerning font;
  font.pairs = {{left, ligature, -50}, {ligature, right, 30}};
  std::ranges::sort(font.pairs, {}, &font_tool::KernedPair::first);
  plan.kerning = font_tool::KerningIndex(font);
  const std::array<std::uint32_t, 6> selected = {0, letter('r'), letter('f'), letter('i'), joined->glyph, letter(',')};
  font_tool::MeasuredFace initial;
  ASSERT_TRUE(font_tool::MeasureFace(face, {}, plan, std::span(selected).first(5), {}, kSize, initial));
  draw::FontImage image;
  ASSERT_EQ(image.Open(initial.tables), draw::FontStatus::kOk);
  font_tool::MeasuredFace grown;
  grown.kerningFits = initial.kerningFits;
  ASSERT_TRUE(font_tool::MeasureFace(face, {}, plan, selected, image.FaceAt(0), kSize, grown));
  EXPECT_EQ(grown.measured, 1U);
  draw::FontImage next;
  ASSERT_EQ(next.Open(grown.tables), draw::FontStatus::kOk);
  for (const auto measured : {image.FaceAt(0), next.FaceAt(0)}) {
    std::array<draw::Glyph, 2> fi;
    ASSERT_TRUE(measured.Find('f', fi[0]) && measured.Find('i', fi[1]));
    draw::Glyph glyph;
    ASSERT_EQ(measured.Ligature(fi, glyph), 2U);
    EXPECT_EQ(glyph.index, 4U);
    draw::Glyph neighbor;
    ASSERT_TRUE(measured.Find('r', neighbor));
    EXPECT_EQ(measured.Kern(neighbor, glyph), -6);
    if (measured.Glyphs() == selected.size()) {
      ASSERT_TRUE(measured.Find(',', neighbor));
      EXPECT_EQ(measured.Kern(glyph, neighbor), 4);
    }
  }
}

// An image stores no kerning for a face that needs more than 255 classes. A
// selection of its glyphs needs fewer, but must have no kerning either.
TEST(SizeMetrics, KernsAFewGlyphsOnlyWhereTheWholeFaceFitsTheClassLimit) {
  const OpenFont fontFile;
  const auto face = fontFile.Face();
  ASSERT_NE(face, nullptr);
  auto plan = font_tool::PlanMeasurements(face, font_tool::DefaultCharacters());
  EXPECT_TRUE(plan.kerning.FitsAtEverySize());
  const std::set<std::uint32_t> glyphs(plan.fontGlyphs.begin() + 1, plan.fontGlyphs.end());
  // In the first two cases, each glyph kerns only with itself, so each needs
  // its own class. In the third, every glyph kerns with the same glyph, by
  // amounts that differ only in the font's units, so the glyphs share classes
  // at this size.
  struct Case {
    std::size_t classes;
    bool share;
    bool fitsAtEverySize;
    bool kerned;
  };
  for (const Case& made :
       {Case{255, false, true, true}, Case{256, false, false, false}, Case{256, true, false, true}}) {
    SCOPED_TRACE(testing::Message() << made.classes << (made.share ? " that share" : " apart"));
    const auto one = static_cast<std::uint16_t>(plan.fontGlyphs[1]);
    font_tool::FontKerning kerning;
    for (const auto glyph : glyphs) {
      if (kerning.pairs.size() < made.classes) {
        const auto first = static_cast<std::uint16_t>(glyph);
        const auto units = made.share ? -200 - static_cast<std::int32_t>(kerning.pairs.size()) : -200;
        kerning.pairs.push_back({.first = first, .second = made.share ? one : first, .units = units});
      }
    }
    ASSERT_EQ(kerning.pairs.size(), made.classes);
    plan.kerning = font_tool::KerningIndex(kerning);
    EXPECT_EQ(plan.kerning.FitsAtEverySize(), made.fitsAtEverySize);
    constexpr std::array<std::uint32_t, 4> kSelected = {0, 1, 2, 3};
    font_tool::MeasuredFace measured;
    ASSERT_TRUE(font_tool::MeasureFace(face, {}, plan, kSelected, {}, kSize, measured));
    draw::FontImage image;
    ASSERT_EQ(image.Open(measured.tables), draw::FontStatus::kOk);
    EXPECT_EQ(image.FaceAt(0).KernFirsts() != 0, made.kerned);
  }
}

TEST(SizeMetrics, CacheKeysFollowTheFontGlyphAndSizeAcrossCharacterSets) {
  const auto bytes = ReadFont("NotoSans-Regular.ttf");
  std::vector<std::uint8_t> memory(8 * core::NorFlash::kSectorBytes, 0xff);
  core::MemoryNorFlash flash(memory);
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), StoreStatus::kOk);
  SizeMetrics font;
  draw::StoredGlyph picture;
  ASSERT_TRUE(font.Open(bytes, draw::FaceRole::kSans, kAscii));
  ASSERT_TRUE(font.Choose(kSize));
  draw::Glyph first;
  ASSERT_TRUE(font.Face().Find('x', first));
  EXPECT_EQ(font.PictureFor(first.index, store, picture), Result::kDrawn);
  constexpr std::array<font_tool::CodePoints, 1> kLetters = {{{'a', 'z'}}};
  ASSERT_TRUE(font.Open(bytes, draw::FaceRole::kSans, kLetters));
  ASSERT_TRUE(font.Choose(kSize));
  draw::Glyph second;
  ASSERT_TRUE(font.Face().Find('x', second));
  ASSERT_NE(first.index, second.index);
  EXPECT_EQ(font.PictureFor(second.index, store, picture), Result::kHit);
  ASSERT_TRUE(font.Choose(30));
  EXPECT_EQ(font.PictureFor(second.index, store, picture), Result::kDrawn);
  ASSERT_TRUE(font.Choose(kSize));
  EXPECT_EQ(font.PictureFor(second.index, store, picture), Result::kHit);
  EXPECT_FALSE(font.Choose(0));
  EXPECT_FALSE(font.Face().Valid());
  EXPECT_EQ(font.PictureFor(0, store, picture), Result::kFailed);
  EXPECT_FALSE(font.Open({}, draw::FaceRole::kSans, kAscii));
  EXPECT_FALSE(font.Choose(kSize));
}

// SizeMetrics draws every glyph into the same bitmap, so a space must not have
// the moves of the letter before it.
TEST(SizeMetrics, DrawsASpaceAfterALetterWhoseStemsMovedAndFindsBothAgainAtEachSize) {
  const auto bytes = ReadFont("NotoSans-Regular.ttf");
  std::vector<std::uint8_t> memory(8 * core::NorFlash::kSectorBytes, 0xff);
  core::MemoryNorFlash flash(memory);
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), StoreStatus::kOk);
  SizeMetrics font;
  ASSERT_TRUE(font.Open(bytes, draw::FaceRole::kSans, kAscii));
  for (const std::uint16_t size : {kSize, std::uint16_t{30}}) {
    SCOPED_TRACE(size);
    ASSERT_TRUE(font.Choose(size));
    draw::Glyph letter;
    draw::Glyph space;
    ASSERT_TRUE(font.Face().Find('n', letter) && font.Face().Find(' ', space));
    ASSERT_TRUE(letter.leftMoved != 0 || letter.rightMoved != 0);
    for (const auto expected : {Result::kDrawn, Result::kHit}) {
      draw::StoredGlyph picture;
      EXPECT_EQ(font.PictureFor(letter.index, store, picture), expected);
      EXPECT_EQ(font.PictureFor(space.index, store, picture), expected);
      EXPECT_EQ(picture.leftMoved, 0);
      EXPECT_EQ(picture.rightMoved, 0);
    }
  }
}
}  // namespace
