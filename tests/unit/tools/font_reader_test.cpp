#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include <gtest/gtest.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/nor_flash.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "font/build.h"
#include "font/preset.h"
#include "font/reader_measure.h"
#include "font/size_metrics.h"
#include "font_image.h"
#include "layout/chapter_pager.h"
#include "reader/workspace.h"
#include "ui/glyph_panel.h"
#include "viewer_fixture.h"

namespace {
namespace core = bn::core;
namespace draw = bn::draw;
namespace font_tool = bn::font_tool;
namespace layout = bn::layout;
namespace reader = bn::reader;
namespace test = bn::test;
namespace ui = bn::ui;
using font_tool::ReaderMeasure;
using font_tool::SizeMetrics;
using test::viewer::Fixture;
using Placed = ui::GlyphPanel::Placed;

// The device opens the font in a separate task. On the host keep it
// open and borrow the reader's workspace just for paragraph preparation.
class Source final : public layout::ParagraphSource, public ui::GlyphPanel::GlyphSource {
 public:
  Source(FT_Face face, const draw::FacePlan& plan, SizeMetrics& pictures, draw::GlyphStore& store)
      : measure(plan), face_(face), pictures_(pictures), store_(store) {}

  void Attach(Fixture& fixture) {
    installed_ = &fixture.viewer->UseParagraphSource(*this);
    workspace_ = &fixture.shell->UseGlyphSource(*this);
  }

  layout::TextMeasure* Prepare(std::string_view text, std::uint16_t style) noexcept override {
    if (!ReaderMeasure::Eligible(*installed_, style, text)) {
      ++declined;
      return nullptr;
    }
    if (measure.Reuse(text, *installed_)) {
      if (ready == 0) {
        firstHit = true;
      }
      ++ready;
      ++hits;
      if (!workspace_->Empty()) {
        ++busyHits;
      }
      return &measure;
    }
    if (!workspace_->Empty()) {
      busy.emplace_back(text);
      return nullptr;
    }
    auto work = reader::MakeIn<ReaderMeasure::Work>(workspace_);
    if (!work || !measure.Prepare(face_, text, *work, *installed_)) {
      ADD_FAILURE() << "Could not prepare " << text;
      return nullptr;
    }
    ++ready;
    return &measure;
  }

  // Replace printable ASCII as the device does. Other pictures, including
  // ligatures, stay in the image. Keep the new bytes through both passes.
  void Resolve(const draw::FontImage& fonts, std::span<Placed> page) noexcept override {
    const auto face = fonts.FaceAt(0);
    buffers_.clear();
    for (std::uint32_t code = 33; code <= 126; ++code) {
      draw::Glyph glyph;
      ASSERT_TRUE(face.Find(code, glyph));
      const auto matches = [&](const Placed& p) {
        return p.kind == Placed::Kind::kGlyph && p.picture == glyph.pictureAt;
      };
      if (std::ranges::none_of(page, matches)) {
        continue;
      }
      draw::Glyph raster;
      ASSERT_TRUE(pictures_.Face().Find(code, raster));
      draw::StoredGlyph picture;
      const auto result = pictures_.PictureFor(raster.index, store_, picture);
      ASSERT_NE(result, SizeMetrics::Result::kFailed);
      drawn += result == SizeMetrics::Result::kDrawn ? 1U : 0U;
      EXPECT_TRUE(std::ranges::equal(picture.picture, glyph.picture));
      ++resolved;
      const auto handle = static_cast<std::uint32_t>(buffers_.size());
      buffers_.emplace_back(picture.picture.begin(), picture.picture.end());
      for (auto& placed : page) {
        if (matches(placed)) {
          placed.kind = Placed::Kind::kStored;
          placed.picture = handle;
        }
      }
    }
  }

  std::span<const std::uint8_t> Picture(std::uint32_t handle) const noexcept override { return buffers_.at(handle); }

  ReaderMeasure measure;
  bool firstHit = false;
  unsigned hits = 0;
  unsigned busyHits = 0;
  std::vector<std::string> busy;
  unsigned ready = 0;
  unsigned declined = 0;
  unsigned resolved = 0;
  unsigned drawn = 0;

 private:
  FT_Face face_;
  SizeMetrics& pictures_;
  draw::GlyphStore& store_;
  layout::FaceMeasure* installed_ = nullptr;
  reader::WorkspaceRegion* workspace_ = nullptr;
  std::vector<std::vector<std::uint8_t>> buffers_;
};

void ComparePage(Fixture& control, Fixture& trial) {
  ASSERT_TRUE(control.viewer->HasPage()) << control.AllLines();
  ASSERT_TRUE(trial.viewer->HasPage()) << trial.AllLines();
  EXPECT_EQ(trial.Where(), control.Where());
  EXPECT_EQ(trial.viewer->Next(), control.viewer->Next());
  const auto expected = control.viewer->Lines();
  const auto actual = trial.viewer->Lines();
  ASSERT_FALSE(expected.empty());
  ASSERT_EQ(actual.size(), expected.size());
  for (std::size_t i = 0; i < expected.size(); ++i) {
    EXPECT_EQ(actual[i].Place(), expected[i].Place());
    EXPECT_EQ(actual[i].end, expected[i].end);
    EXPECT_EQ(actual[i].width, expected[i].width);
    EXPECT_EQ(actual[i].flags, expected[i].flags);
  }
  EXPECT_EQ(trial.display.shownLevels, control.display.shownLevels);
}

std::vector<std::uint8_t> ReadBytes(const std::string& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

TEST(FontReader, UsesTheSeedOnlyWithTheMatchingPlanAndCompleteCoverage) {
  const auto bytes = ReadBytes(std::string(BN_TEST_NOTO_DIR) + "/NotoSerif-Regular.ttf");
  const auto data = ReadBytes(BN_TEST_READER_PLAN);
  auto seed = ReadBytes(BN_TEST_READER_SEED);
  ASSERT_GT(seed.size(), 4U);
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, data));
  ReaderMeasure measure(plan);
  layout::FaceMeasure installed;
  EXPECT_EQ(measure.Seed({}), 0U);
  EXPECT_EQ(measure.Seed(std::span(seed).first(seed.size() - 1)), 0U);
  // Change the last byte of the picture area, which the image does not check.
  auto& last = seed[seed.size() - 5];
  last ^= 1U;
  EXPECT_EQ(measure.Seed(seed), 0U);
  last ^= 1U;
  EXPECT_FALSE(measure.Reuse("office", installed));

  // Same file, size and sampled characters, different numbering and
  // kerning plan. Only the checksum can tell the two plans apart.
  constexpr std::array<font_tool::CodePoints, 5> kSampled = {
      {{32, 126}, {0x2010, 0x2010}, {0x2013, 0x2014}, {0x2018, 0x2019}, {0x201C, 0x201D}}};
  SizeMetrics subset;
  ASSERT_TRUE(subset.Open(bytes, draw::FaceRole::kSerif, kSampled));
  const auto other = subset.PlanImage();
  draw::FacePlan smaller;
  ASSERT_TRUE(smaller.Bind(bytes, other));
  ASSERT_EQ(smaller.Checksum(), plan.Checksum());
  ReaderMeasure different(smaller);
  EXPECT_EQ(different.Seed(seed), 0U);

  ASSERT_GT(measure.Seed(seed), 0U);
  EXPECT_EQ(measure.Seed(seed), 0U) << "a seed must not replace a selection";
  std::ranges::fill(seed, std::uint8_t{0});
  // The measure keeps its own copy of the widths.
  ASSERT_TRUE(subset.Choose(30));
  installed.SetFace(0, subset.Face());
  ASSERT_TRUE(measure.Reuse("office", installed));
  constexpr std::array<std::uint8_t, 1> kEnd = {6};
  std::array<std::uint16_t, 1> width{}, hyphen{}, lineEnd{};
  measure.Measure("office", 0, kEnd, width, hyphen, lineEnd);
  EXPECT_GT(width.front(), 0U);
  EXPECT_EQ(measure.differences, 0U);
  EXPECT_TRUE(measure.Reuse("The office flight.", installed));
  EXPECT_EQ(measure.measured, 0U);
  EXPECT_FALSE(measure.Reuse("The office flight 9.", installed));
  // ff and fl are present, but their three-letter substitution is not.
  EXPECT_TRUE(measure.Reuse("ff fl", installed));
  EXPECT_FALSE(measure.Reuse("ffl", installed));
  EXPECT_TRUE(measure.Reuse("office", installed));
  measure.Forget();
  EXPECT_FALSE(measure.Reuse("office", installed));
}

TEST(FontReader, ReportsTheFirstRestrictionOnAParagraph) {
  using Reason = ReaderMeasure::Eligibility;
  layout::FaceMeasure installed;
  EXPECT_EQ(ReaderMeasure::Check(installed, 0, ""), Reason::kEmpty);
  EXPECT_EQ(ReaderMeasure::Check(installed, 0, "abc"), Reason::kFace);
  const auto bytes = ReadBytes(std::string(BN_TEST_NOTO_DIR) + "/NotoSerif-Regular.ttf");
  constexpr std::array<font_tool::CodePoints, 1> kCodes = {{{32, 126}}};
  SizeMetrics pictures;
  ASSERT_TRUE(pictures.Open(bytes, draw::FaceRole::kSerif, kCodes));
  ASSERT_TRUE(pictures.Choose(31));
  installed.SetFace(0, pictures.Face());
  EXPECT_EQ(ReaderMeasure::Check(installed, 0, "abc"), Reason::kSize);
  // Bold at the right size.
  const auto bold = test::FontImageBytes({test::EmptyFace(0, 1, ReaderMeasure::kSize)});
  draw::FontImage image;
  ASSERT_EQ(image.Open(bold), draw::FontStatus::kOk);
  installed.SetFace(0, image.FaceAt(0));
  EXPECT_EQ(ReaderMeasure::Check(installed, 0, "abc"), Reason::kStyle);
  ASSERT_TRUE(pictures.Choose(30));
  installed.SetFace(0, pictures.Face());
  installed.SetOldstyleFigures(0, true);
  EXPECT_EQ(ReaderMeasure::Check(installed, 0, "“abc”"), Reason::kEligible);
  EXPECT_EQ(ReaderMeasure::Check(installed, 0, "abc1"), Reason::kOldstyleFigures);
  EXPECT_EQ(ReaderMeasure::Check(installed, 0, "café"), Reason::kCharacter);
  installed.SetLetterSpacing(0, 1);
  EXPECT_EQ(ReaderMeasure::Check(installed, 0, "abc1"), Reason::kSpacing);
  installed.SetSmallCapitals(0, true);
  EXPECT_EQ(ReaderMeasure::Check(installed, 0, "abc1"), Reason::kSmallCapitals);
}

TEST(FontReader, PreservesPixelsAndPositionAcrossPicturesImportsAndGlyphEviction) {
  const auto bytes = ReadBytes(std::string(BN_TEST_NOTO_DIR) + "/NotoSerif-Regular.ttf");
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> closeLibrary(library, FT_Done_FreeType);
  FT_Face face = nullptr;
  ASSERT_EQ(FT_New_Memory_Face(library, bytes.data(), static_cast<FT_Long>(bytes.size()), 0, &face), 0);
  const std::unique_ptr<FT_FaceRec_, decltype(&FT_Done_Face)> closeFace(face, FT_Done_Face);

  constexpr std::array<font_tool::CodePoints, 3> kCodes = {{{32, 126}, {0xE9, 0xE9}, {0x2010, 0x2010}}};
  SizeMetrics pictures;
  ASSERT_TRUE(pictures.Open(bytes, draw::FaceRole::kSerif, kCodes));
  const auto data = ReadBytes(BN_TEST_READER_PLAN);
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, data));
  ASSERT_TRUE(pictures.Choose(30));
  const auto built = font_tool::BuildImage(font_tool::ReadPreset(
      "sizes 30\ncharacters U+0020-U+007E U+00E9 U+2010\nserif regular NotoSerif-Regular.ttf\n", BN_TEST_NOTO_DIR));
  ASSERT_TRUE(built.ok) << built.error;
  // A single missing character or ligature must take the worker path,
  // reusing the seed's other metrics even if it has to replace the set.
  const auto seed = ReadBytes(BN_TEST_READER_SEED);
  for (const std::string_view text : {"office9", "ffl"}) {
    ReaderMeasure measure(plan);
    layout::FaceMeasure installed;
    installed.SetFace(0, pictures.Face());
    ReaderMeasure::Work work;
    ASSERT_GT(measure.Seed(seed), 0U);
    ASSERT_FALSE(measure.Reuse(text, installed));
    ASSERT_TRUE(measure.Prepare(face, text, work, installed));
    EXPECT_EQ(measure.measured, 1U);
    ASSERT_TRUE(measure.Reuse(text, installed));
    const std::array<std::uint8_t, 1> end{static_cast<std::uint8_t>(text.size())};
    std::array<std::uint16_t, 1> width{}, hyphen{}, lineEnd{};
    measure.Measure(text, 0, end, width, hyphen, lineEnd);
    EXPECT_EQ(measure.differences, 0U);
  }
  const auto book = ReadBytes(BN_TEST_READER_BOOK);
  ASSERT_FALSE(book.empty());
  std::vector<std::uint8_t> memory(8 * core::NorFlash::kSectorBytes, 0xff);
  core::MemoryNorFlash flash(memory);
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
  for (int pass = 0; pass < 3; ++pass) {
    SCOPED_TRACE(pass);
    if (pass == 2) {
      auto status = draw::GlyphStoreStatus::kMore;
      while (status == draw::GlyphStoreStatus::kMore) {
        status = store.EraseStep(0);
      }
      ASSERT_EQ(status, draw::GlyphStoreStatus::kOk);
    }
    Source source(face, plan, pictures, store);
    if (pass == 1) {
      ASSERT_GT(source.measure.Seed(seed), 0U);
    }
    Fixture control;
    Fixture trial;
    for (auto* fixture : {&control, &trial}) {
      fixture->giveUpMemory = true;
      fixture->image = built.image;
      fixture->storage.Put(Fixture::EpubOf("book"), book);
      fixture->Start();
    }
    source.Attach(trial);
    control.Settle();
    trial.Settle();
    ComparePage(control, trial);
    ASSERT_GE(test::viewer::PictureTop(trial, test::viewer::kMargin, 40, 30), 0) << trial.AllLines();
    EXPECT_EQ(source.firstHit, pass == 1);
    EXPECT_GE(source.ready, 2U);
    EXPECT_GT(source.declined, 0U);
    // The decoder still holds its buffers on the next page. The next
    // chapter import gives them back and replaces the pager.
    control.Go(core::Button::kDown);
    trial.Go(core::Button::kDown);
    ComparePage(control, trial);
    ASSERT_EQ(trial.viewer->Chapter(), 0U) << trial.AllLines();
    EXPECT_GT(source.busyHits, 0U);
    // Layout can run past a page boundary. Check both offers by
    // content, independently of the turn that first reached them.
    control.Go(core::Button::kDown);
    trial.Go(core::Button::kDown);
    ComparePage(control, trial);
    ASSERT_EQ(trial.viewer->Chapter(), 0U);
    EXPECT_TRUE(std::ranges::contains(source.busy, "The office is full of waffles."));
    EXPECT_TRUE(std::ranges::contains(source.busy, "The wind ruffled the sail."));
    const auto workers = source.ready - source.hits;
    const auto beforeImport = source.ready;
    for (int turn = 0; turn < 2; ++turn) {
      control.Go(core::Button::kDown);
      trial.Go(core::Button::kDown);
      ComparePage(control, trial);
    }
    ASSERT_EQ(trial.viewer->ChaptersImported(), 2U);
    EXPECT_GT(source.ready, beforeImport);
    EXPECT_GT(source.ready - source.hits, workers);
    ASSERT_GT(trial.viewer->First().into, 0U) << trial.AllLines();
    control.Wait(reader::BookViewer::kSaveAfterUs + 20000);
    trial.Wait(reader::BookViewer::kSaveAfterUs + 20000);
    const auto where = control.Where();
    const auto shown = control.display.shownLevels;
    ASSERT_EQ(trial.LeftAt("book"), where);
    const auto hits = source.hits;
    const auto beforeResume = source.ready;
    const auto beforeResolve = source.resolved;
    control.StartAgain();
    trial.Start();
    source.Attach(trial);
    trial.Settle();
    ComparePage(control, trial);
    EXPECT_EQ(trial.Where(), where);
    EXPECT_EQ(trial.display.shownLevels, shown);
    EXPECT_GT(source.hits, hits);
    EXPECT_GT(source.ready, beforeResume);
    EXPECT_GT(source.measure.checks, 0U);
    EXPECT_EQ(source.measure.differences, 0U);
    EXPECT_GT(source.resolved, beforeResolve);
    if (pass == 1) {
      EXPECT_EQ(source.drawn, 0U);
    } else {
      EXPECT_GT(source.drawn, 0U);
    }
  }
}

}  // namespace
