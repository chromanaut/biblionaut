#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "core/nor_flash.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "font/build.h"
#include "font/preset.h"
#include "font/size_metrics.h"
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
    std::vector<layout::LineBreaker::Node> nodes(layout::LineBreaker::kUsualNodes);
    std::vector<layout::ParagraphSetter::Record> records(layout::ParagraphSetter::kUsualRecords);
    layout::ParagraphSetter setter(nodes, records);
    ASSERT_EQ(setter.Begin({.widths = {.first = {}, .rest = 270 * layout::FaceMeasure::kUnitsToAPixel},
                            .hyphenPenalty = 0,
                            .hyphenCosts = {}},
                           measure, *this),
              layout::ParagraphStatus::kOk);
    auto rest = kText;
    for (int i = 0; !rest.empty() && i < 1000; ++i) {
      rest.remove_prefix(setter.AddText(rest, 0));
    }
    ASSERT_TRUE(rest.empty());
    bool done = false;
    for (int i = 0; !done && i < 1000; ++i) {
      done = setter.Finish();
    }
    ASSERT_TRUE(done);
    ASSERT_GT(lines.size(), 3U);
    layout::LinePlacer placer(measure);
    for (const auto& line : lines) {
      placer.Begin(*this, 0, 0, line.spaces);
      placer.Add(kText.substr(line.begin, line.end - line.begin), 0);
      EXPECT_EQ(placer.End(line.hyphen) * layout::FaceMeasure::kUnitsToAPixel, static_cast<std::int32_t>(line.width));
    }
  }

  std::vector<layout::TextLine> lines;
  std::vector<Placed> placed;
};

void CompareLayout(const Paragraph& expected, const Paragraph& actual) {
  ASSERT_EQ(actual.lines.size(), expected.lines.size());
  for (std::size_t i = 0; i < expected.lines.size(); ++i) {
    EXPECT_EQ(actual.lines[i].begin, expected.lines[i].begin);
    EXPECT_EQ(actual.lines[i].end, expected.lines[i].end);
    EXPECT_EQ(actual.lines[i].width, expected.lines[i].width);
    EXPECT_EQ(actual.lines[i].hyphen, expected.lines[i].hyphen);
  }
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

  // Exercise a real GPOS pair and a GSUB substitution with no character
  // in the requested range. Comparing all pairs includes ligature neighbors.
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

// The trial draws every glyph into one picture, so a space must not keep the
// moves of the letter drawn before it.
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
