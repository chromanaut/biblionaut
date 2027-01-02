#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include <gtest/gtest.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef BN_TEST_EMBEDDED_FACE
#include "core/block_file.h"
#include "core/input.h"
#include "epub/css.h"
#include "font/shaping_trial.h"
#include "fonts/book_fonts.h"
#include "input_fakes.h"
#include "shaped_book_runs.h"
#include "test_books.h"
#include "ui/screen_text.h"
#endif
#include "app/viewers.h"
#include "book_runs.h"
#include "books/card_paths.h"
#include "books/page_pictures.h"
#include "books/workspace.h"
#include "bundle_builder.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "core/nor_flash.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "core/utf8.h"
#include "draw/builtin_face.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "draw/page_ink.h"
#include "epub/segment.h"
#include "epub/style_values.h"
#include "font/build.h"
#include "font/preset.h"
#include "font/reader_measure.h"
#include "font/size_metrics.h"
#include "font_image.h"
#include "fonts/card_glyphs.h"
#include "fonts/glyph.h"
#include "fonts/glyph_cache.h"
#include "fonts/glyph_rules.h"
#include "fonts/metric_cache.h"
#include "fonts/runtime_face.h"
#include "layout/chapter_pager.h"
#include "layout/face_measure.h"
#include "reader/workspace_sizes.h"
#include "settings/reader_settings.h"
#include "settings/settings_file.h"
#include "storage_fakes.h"
#include "trials/font_sizes.h"
#include "trials/mixed_page.h"
#include "ui/glyph_panel.h"
#include "viewer_fixture.h"

namespace {
namespace core = bn::core;
namespace draw = bn::draw;
namespace epub = bn::epub;
namespace font_tool = bn::font_tool;
namespace layout = bn::layout;
namespace reader = bn::reader;
namespace test = bn::test;
namespace ui = bn::ui;
using font_tool::ReaderMeasure;
using font_tool::SizeMetrics;
using test::BookRuns;
using test::viewer::Fixture;
using Placed = ui::GlyphPanel::Placed;

// Supplies measured paragraphs and glyphs to the viewer. On a device, a
// separate task opens the font. Here, the font stays open, and only the
// preparation of a paragraph borrows the viewer's workspace.
class Source final : public layout::ParagraphSource, public ui::GlyphPanel::GlyphSource {
 public:
  Source(FT_Face face, const draw::FacePlan& plan, SizeMetrics& pictures, draw::GlyphStore& store)
      : measure(plan), face_(face), pictures_(pictures), store_(store) {}

  void Attach(Fixture& fixture) {
    installed_ = &fixture.viewer->UseParagraphSource(*this);
    workspace_ = &fixture.switcher->UseGlyphSource(*this);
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

  // Replaces the bitmaps of printable ASCII characters, as the device does, and
  // checks that they equal the image's. Other bitmaps, including those of
  // ligatures, stay in the image. The new bytes must last through both passes
  // of the page.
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
    EXPECT_EQ(actual[i].width, expected[i].width) << "line " << i;
    EXPECT_EQ(actual[i].height, expected[i].height) << i;
    EXPECT_EQ(actual[i].gap, expected[i].gap) << i;
    EXPECT_EQ(actual[i].top, expected[i].top) << i;
    EXPECT_EQ(actual[i].flags, expected[i].flags);
  }
  EXPECT_EQ(trial.display.shownLevels, control.display.shownLevels);
}

std::vector<std::uint8_t> ReadBytes(const std::string& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

// Supplies every glyph of a viewer that has one measured face. The face's
// glyphs do not change while the viewer runs, so a glyph's index can be its
// handle.
class RuntimeSource final : public ui::GlyphPanel::GlyphSource {
 public:
  RuntimeSource(SizeMetrics& metrics, draw::GlyphStore& store) : metrics_(metrics), store_(store) {}

  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) noexcept override {
    EXPECT_EQ(glyph.face, 0U);
    EXPECT_NE(glyph.index, 0U);
    return glyph.index;
  }

  void Resolve(const draw::FontImage&, std::span<Placed> page) noexcept override {
    for (const auto& placed : page) {
      ASSERT_NE(placed.kind, Placed::Kind::kGlyph);
      if (placed.kind != Placed::Kind::kStored) {
        continue;
      }
      ASSERT_LT(placed.picture, pictures_.size());
      auto& bytes = pictures_[placed.picture];
      if (!bytes.empty()) {
        continue;
      }
      draw::StoredGlyph picture;
      const auto result = metrics_.PictureFor(placed.picture, store_, picture);
      ASSERT_NE(result, SizeMetrics::Result::kFailed);
      if (result == SizeMetrics::Result::kDrawn) {
        ++drawn;
      } else {
        ++hits;
      }
      ASSERT_EQ(picture.picture.size(), draw::PictureBytes(placed.width, placed.height));
      // PictureFor() can return its only scratch bitmap, so copy the bytes.
      pageBytes_ += picture.picture.size();
      peakBytes = std::max(peakBytes, pageBytes_);
      bytes.assign(picture.picture.begin(), picture.picture.end());
    }
  }

  std::span<const std::uint8_t> Picture(std::uint32_t handle) const noexcept override { return pictures_.at(handle); }

  void Clear() noexcept override {
    pageBytes_ = 0;
    for (auto& bytes : pictures_) {
      bytes.clear();
    }
  }

  std::size_t peakBytes = 0;
  std::size_t drawn = 0;
  std::size_t hits = 0;

 private:
  std::size_t pageBytes_ = 0;
  SizeMetrics& metrics_;
  draw::GlyphStore& store_;
  std::array<std::vector<std::uint8_t>, bn::fonts::kSelectionLimit> pictures_;
};

void CompareRuntimePage(Fixture& control, Fixture& trial, const ui::GlyphPanel::GlyphSource& source) {
  ASSERT_NO_FATAL_FAILURE(ComparePage(control, trial));
  const auto actual = trial.viewer->Glyphs();
  const auto expected = control.viewer->Glyphs();
  ASSERT_FALSE(actual.empty());
  ASSERT_EQ(actual.size(), expected.size());
  for (std::size_t i = 0; i < actual.size(); ++i) {
    const auto& placed = actual[i];
    auto reference = expected[i];
    if (reference.kind == Placed::Kind::kGlyph) {
      const auto length = draw::PictureBytes(reference.width, reference.height);
      ASSERT_LE(reference.picture + length, control.image.size());
      const auto pixels = std::span(control.image).subspan(reference.picture, length);
      if (placed.kind == Placed::Kind::kStored) {
        ASSERT_TRUE(std::ranges::equal(source.Picture(placed.picture), pixels)) << i;
      } else {
        ASSERT_EQ(placed.kind, Placed::Kind::kGlyph);
        ASSERT_LE(placed.picture + length, trial.image.size());
        ASSERT_TRUE(std::ranges::equal(std::span(trial.image).subspan(placed.picture, length), pixels)) << i;
      }
      reference.kind = placed.kind;
      reference.picture = placed.picture;
    }
    ASSERT_EQ(placed, reference) << i;
  }
}

void ErasePictures(draw::GlyphStore& store) {
  auto status = draw::GlyphStoreStatus::kMore;
  while (status == draw::GlyphStoreStatus::kMore) {
    status = store.EraseStep(0);
  }
  ASSERT_EQ(status, draw::GlyphStoreStatus::kOk);
}

TEST(FontReader, SharesTheRuntimeGlyphKeysWithTheDeviceWorker) {
  const auto bytes = ReadBytes(std::string(BN_TEST_NOTO_DIR) + "/NotoSerif-Regular.ttf");
  const auto data = ReadBytes(BN_TEST_READER_PLAN);
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, data));
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> closeLibrary(library, FT_Done_FreeType);
  FT_Face face = nullptr;
  ASSERT_EQ(FT_New_Memory_Face(library, bytes.data(), static_cast<FT_Long>(bytes.size()), 0, &face), 0);
  const std::unique_ptr<FT_FaceRec_, decltype(&FT_Done_Face)> closeFace(face, FT_Done_Face);
  std::vector<std::uint8_t> memory(8 * core::NorFlash::kSectorBytes, 0xff);
  core::MemoryNorFlash flash(memory);
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);

  std::array<std::uint8_t, ReaderMeasure::kTableBytes> storage{};
  bn::fonts::RuntimeSelection sample;
  EXPECT_FALSE(sample.Covers("office"));
  ASSERT_TRUE(sample.Select(plan, bn::trials::kRuntimeSample));
  EXPECT_FALSE(sample.Select(plan, bn::trials::kRuntimeSample));
  bn::fonts::RuntimeFace runtime;
  bn::fonts::RuntimeFace::Work work;
  // This seed is valid, but for another size. After the failure, the face must
  // still be usable.
  const auto bodySeed = ReadBytes(BN_TEST_BODY_SEED);
  ASSERT_GT(bodySeed.size(), 4U);
  EXPECT_FALSE(runtime.Seed(sample, bn::trials::kRuntimeSize, bodySeed));
  EXPECT_FALSE(runtime.Measure(face, sample, work, std::span(storage).first(128), bn::trials::kRuntimeSize));
  EXPECT_EQ(runtime.Count(), 0U);
  EXPECT_TRUE(runtime.Tables().empty());
  ASSERT_TRUE(runtime.Measure(face, sample, work, storage, bn::trials::kRuntimeSize));
  ASSERT_FALSE(runtime.Measure(face, sample, work, storage, bn::trials::kRuntimeSize));
  SizeMetrics host;
  std::array<std::uint8_t, ReaderMeasure::kTableBytes> tables{};
  ASSERT_TRUE(host.OpenMapped(plan, draw::FaceRole::kSerif, {work.scratch, tables}));
  ASSERT_EQ(host.PrepareParagraph(bn::trials::kRuntimeSize, bn::trials::kRuntimeSample, bn::fonts::kSelectionLimit),
            SizeMetrics::Preparation::kReady);
  ASSERT_TRUE(std::ranges::equal(runtime.Tables(), std::span(tables).first(runtime.Tables().size())));
  // Compare the whole seed with new tables, including the glyphs that the
  // sample book never uses.
  bn::fonts::RuntimeFace body;
  std::array<std::uint8_t, ReaderMeasure::kTableBytes> bodyTables{};
  ASSERT_TRUE(body.Measure(face, sample, work, bodyTables, ReaderMeasure::kSize));
  EXPECT_TRUE(std::ranges::equal(body.Tables(), std::span(bodySeed).first(bodySeed.size() - 4)));
  ASSERT_EQ(runtime.Count(), host.Face().Glyphs());

  runtime.Begin();
  EXPECT_FALSE(runtime.Request(0, store));
  EXPECT_FALSE(runtime.Request(static_cast<std::uint32_t>(runtime.Count()), store));
  for (std::uint32_t i = 1; i < runtime.Count(); ++i) {
    draw::Glyph glyph;
    ASSERT_TRUE(host.Face().GlyphAt(i, glyph));
    if (!glyph.picture.empty()) {
      ASSERT_TRUE(runtime.Request(i, store));
      ASSERT_TRUE(runtime.Request(i, store));
    }
  }
  EXPECT_EQ(runtime.hits, 0U);
  ASSERT_TRUE(runtime.Draw(face, store, work));
  ASSERT_GT(runtime.drawn, 0U);
  EXPECT_EQ(runtime.drawn, runtime.misses);
  const auto drawn = runtime.drawn;
  runtime.Begin();
  for (std::uint32_t i = 1; i < runtime.Count(); ++i) {
    draw::Glyph glyph;
    ASSERT_TRUE(host.Face().GlyphAt(i, glyph));
    if (!glyph.picture.empty()) {
      EXPECT_TRUE(runtime.PictureAt(i).empty());
      ASSERT_TRUE(runtime.Request(i, store));
      draw::StoredGlyph stored;
      ASSERT_EQ(host.PictureFor(i, store, stored), SizeMetrics::Result::kHit);
      EXPECT_TRUE(std::ranges::equal(runtime.PictureAt(i), stored.picture));
    }
  }
  EXPECT_EQ(runtime.hits, drawn);
  EXPECT_EQ(runtime.misses, 0U);
}

TEST(FontReader, ReadsAt31PixelsWithoutInstalledGlyphs) {
  // One selection of glyphs is enough for the whole book, so the viewer can lay
  // out pages without a scan of the chapter or the installed bitmaps.
  const auto book = ReadBytes(BN_TEST_RUNTIME_BOOK);
  ASSERT_FALSE(book.empty());
  const auto bytes = ReadBytes(std::string(BN_TEST_NOTO_DIR) + "/NotoSerif-Regular.ttf");
  const auto data = ReadBytes(BN_TEST_READER_PLAN);
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, data));
  const auto built = font_tool::BuildImage(font_tool::ReadPreset(
      "sizes 31\ncharacters U+0020-U+007E U+2010\nserif regular NotoSerif-Regular.ttf\n", BN_TEST_NOTO_DIR));
  ASSERT_TRUE(built.ok) << built.error;

  std::vector<std::uint8_t> memory(8 * core::NorFlash::kSectorBytes, 0xff);
  core::MemoryNorFlash flash(memory);
  draw::GlyphStore store;
  std::array<std::uint8_t, 8192> scratch{};
  std::array<std::uint8_t, ReaderMeasure::kTableBytes> tables{};
  SizeMetrics metrics;
  RuntimeSource source(metrics, store);
  Fixture control;
  Fixture trial;
  control.image = built.image;
  for (auto* fixture : {&control, &trial}) {
    fixture->display.turn = core::PanelTurn::kClockwise;
    fixture->display.Resize({.width = 800, .height = 480});
    fixture->margin = reader::kBookMargin;
    fixture->storage.Put(Fixture::EpubOf("book"), book);
  }
  const auto start = [&] {
    trial.Stop();
    source.Clear();
    store.Close();
    ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
    ASSERT_TRUE(metrics.OpenMapped(plan, draw::FaceRole::kSerif, {scratch, tables}));
    ASSERT_EQ(
        metrics.PrepareParagraph(bn::trials::kRuntimeSize, bn::trials::kRuntimeSample, bn::fonts::kSelectionLimit),
        SizeMetrics::Preparation::kReady);
    ASSERT_EQ(metrics.Face().Size(), 31U);
    ASSERT_GT(metrics.LastMeasured(), 0U);
    trial.image.assign(tables.begin(), tables.end());
    trial.Start();
    trial.switcher->UseGlyphSource(source);
    trial.Settle();
  };
  control.StartAgain();
  ASSERT_NO_FATAL_FAILURE(start());
  ASSERT_NO_FATAL_FAILURE(CompareRuntimePage(control, trial, source));
  ASSERT_GT(source.drawn, 0U);
  const auto face = metrics.Face();
  draw::Glyph a, v;
  ASSERT_TRUE(face.Find('A', a) && face.Find('V', v));
  EXPECT_NE(face.Kern(a, v), 0);
  EXPECT_EQ(a.pictureAt, v.pictureAt);
  std::array<draw::Glyph, 3> letters{};
  ASSERT_TRUE(face.Find('f', letters[0]) && face.Find('i', letters[2]));
  letters[1] = letters[0];
  draw::Glyph ligature;
  ASSERT_EQ(face.Ligature(letters, ligature), 3U);
  EXPECT_TRUE(std::ranges::any_of(trial.viewer->Glyphs(), [&](const Placed& glyph) {
    return glyph.kind == Placed::Kind::kStored && glyph.picture == ligature.index;
  }));

  // The trace of an X4 has the same checksum of the placements. It includes the
  // handles, so the device must select the same glyphs in the same order.
  const auto record = [&](const char* name) {
    const auto page = trial.viewer->Glyphs();
    std::uint32_t sum = 0;
    std::uint32_t pictures = 0;
    for (const auto& placed : page) {
      sum = core::Crc32(std::bit_cast<std::array<std::uint8_t, sizeof(Placed)>>(placed), sum);
      if (placed.kind == Placed::Kind::kStored) {
        pictures = core::Crc32(source.Picture(placed.picture), pictures);
      }
    }
    RecordProperty(std::string(name) + "_pictures", std::to_string(pictures));
    RecordProperty(name, trial.Where() + " placements " + std::to_string(page.size()) + " crc " + std::to_string(sum));
  };
  record("first_page");
  const auto turn = [&](core::Button button) {
    const auto before = control.Where();
    control.Go(button);
    trial.Go(button);
    ASSERT_NE(control.Where(), before);
    CompareRuntimePage(control, trial, source);
  };
  ASSERT_NO_FATAL_FAILURE(turn(core::Button::kDown));
  record("second_page");
  const auto where = control.Where();
  const auto shown = control.display.shownLevels;
  ASSERT_GT(control.viewer->First().into, 0U);
  ASSERT_NO_FATAL_FAILURE(turn(core::Button::kDown));
  record("third_page");
  ASSERT_NO_FATAL_FAILURE(turn(core::Button::kUp));
  ASSERT_EQ(trial.Where(), where);
  ASSERT_EQ(trial.display.shownLevels, shown);
  for (auto* fixture : {&control, &trial}) {
    fixture->Wait(reader::BookViewer::kSaveAfterUs + 20000);
    ASSERT_EQ(fixture->LeftAt("book"), where);
  }
  const auto drawn = source.drawn;
  const auto hits = source.hits;
  control.StartAgain();
  ASSERT_NO_FATAL_FAILURE(start());
  ASSERT_NO_FATAL_FAILURE(CompareRuntimePage(control, trial, source));
  EXPECT_EQ(trial.Where(), where);
  EXPECT_EQ(trial.display.shownLevels, shown);
  EXPECT_EQ(source.drawn, drawn);
  EXPECT_GT(source.hits, hits);
  const auto warmHits = source.hits - hits;
  trial.Stop();
  ASSERT_NO_FATAL_FAILURE(ErasePictures(store));
  ASSERT_NO_FATAL_FAILURE(start());
  ASSERT_NO_FATAL_FAILURE(CompareRuntimePage(control, trial, source));
  EXPECT_EQ(trial.Where(), where);
  EXPECT_EQ(trial.display.shownLevels, shown);
  EXPECT_EQ(source.drawn - drawn, warmHits);
  RecordProperty("peak_picture_bytes", static_cast<int>(source.peakBytes));
  RecordProperty("drawn", static_cast<int>(drawn));
  RecordProperty("resume_hits", static_cast<int>(warmHits));
  RecordProperty("table_bytes", static_cast<int>(metrics.TableBytes()));
}

TEST(FontReader, ReusesCheckedFlashMetricsWithoutDisplacingRowsOrSchedulingCardWrites) {
  using Cache = bn::fonts::MetricCache;
  std::vector<std::uint8_t> memory(8 * core::NorFlash::kSectorBytes, 0xff);
  core::MemoryNorFlash flash(memory);
  draw::GlyphStore store;
  std::array<std::uint8_t, Cache::kBytes> bytes{};
  Cache cache(bytes, Cache::Policy::kFifo, 31, &store);
  cache.Clear();
  bn::fonts::GlyphMetrics value{};
  EXPECT_FALSE(cache.Find(7, 8, 31, value));
  ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
  const draw::StoredGlyph glyph{102, 4, 1, -3, 1, -4, 5, {}};
  const std::array<std::uint8_t, 1> ink{0x33};
  const auto rules = bn::fonts::kGlyphRules;
  ASSERT_EQ(store.Put({7, 8, 31, rules}, glyph.Head(), ink), draw::GlyphStoreStatus::kOk);
  ASSERT_EQ(store.Put({7, 9, 31, rules}, glyph.Head()), draw::GlyphStoreStatus::kOk);
  ASSERT_EQ(store.Put({7, 10, 31, 1}, glyph.Head(), ink), draw::GlyphStoreStatus::kOk);
  EXPECT_FALSE(cache.Find(8, 8, 31, value));
  EXPECT_FALSE(cache.Find(7, 8, 32, value));
  EXPECT_FALSE(cache.Find(7, 9, 31, value));
  EXPECT_FALSE(cache.Find(7, 10, 31, value));
  ASSERT_TRUE(cache.Find(7, 8, 31, value));
  EXPECT_EQ(value, (bn::fonts::GlyphMetrics{102, 4, 1, -3, 1, -4, 5}));
  EXPECT_EQ(cache.Count(), 0U);
  EXPECT_FALSE(cache.Pending());
  const bn::fonts::GlyphMetrics row{99, 4, 1, 0, 1, 0, 0};
  cache.Remember(7, 8, 31, row);
  EXPECT_TRUE(cache.Find(7, 8, 31, value));
  EXPECT_EQ(value, row);
}

TEST(FontReader, ChecksMeasurementIdentityWrapAndIncompleteSnapshots) {
  using Cache = bn::fonts::MetricCache;
  test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), core::StorageStatus::kOk);
  std::array<std::uint8_t, Cache::kBytes> bytes{};
  Cache cache(bytes);
  EXPECT_FALSE(cache.Load(storage, "/metrics"));
  ASSERT_TRUE(cache.Ready());
  EXPECT_FALSE(cache.Pending());
  const bn::fonts::GlyphMetrics expected{102, 20, 26, -3, 19, -4, 5};
  bn::fonts::GlyphMetrics value{};
  cache.Remember(7, 65536, 31, expected);
  EXPECT_EQ(cache.Count(), 0U);
  for (std::uint32_t id = 0; id <= Cache::kCapacity; ++id) {
    cache.Remember(7, id, 31, expected);
  }
  EXPECT_EQ(cache.Count(), Cache::kCapacity);
  EXPECT_FALSE(cache.Find(7, 0, 31, value));
  EXPECT_FALSE(cache.Find(8, 1, 31, value));
  EXPECT_FALSE(cache.Find(7, 1, 32, value));
  ASSERT_TRUE(cache.Save(storage, "/metrics"));
  EXPECT_FALSE(cache.Pending());
  EXPECT_FALSE(cache.Save(storage, "/metrics"));
  bytes.fill(0);
  ASSERT_TRUE(cache.Load(storage, "/metrics"));
  EXPECT_TRUE(cache.Find(7, 1, 31, value));
  EXPECT_EQ(value, expected);
  EXPECT_FALSE(cache.Pending());
  const auto valid = storage.Contents("/metrics");
  for (const auto at : {0U, 4U, 6U, 7U, 8U, 12U, 42U}) {
    auto copy = valid;
    copy[at] ^= 1U;
    storage.Put("/metrics", copy);
    EXPECT_FALSE(cache.Load(storage, "/metrics"));
    EXPECT_EQ(cache.Count(), 0U);
    EXPECT_FALSE(cache.Find(7, 1, 31, value));
  }
  // The row refers to an empty file slot, although the checksum is correct.
  auto badSlot = valid;
  badSlot[9] = 0;
  const auto data = std::span<const std::uint8_t>(badSlot);
  core::StoreLe32(badSlot, 12, core::Crc32(data.subspan(16), core::Crc32(data.first(12))));
  storage.Put("/metrics", badSlot);
  EXPECT_FALSE(cache.Load(storage, "/metrics"));
  EXPECT_EQ(cache.Count(), 0U);
  auto shortFile = valid;
  shortFile.pop_back();
  storage.Put("/metrics", shortFile);
  EXPECT_FALSE(cache.Load(storage, "/metrics"));
  cache.Remember(7, 0, 31, expected);
  storage.failWrites = core::StorageStatus::kNoSpace;
  EXPECT_FALSE(cache.Save(storage, "/metrics"));
  EXPECT_FALSE(cache.Pending());
  EXPECT_TRUE(cache.Find(7, 0, 31, value));
  EXPECT_EQ(storage.OpenCount(), 0);
}

TEST(FontReader, TransfersOnlyPopulatedMeasurementsAndRejectsPartialRows) {
  using Cache = bn::fonts::MetricCache;
  test::FakeStorage card;
  ASSERT_EQ(card.Start(), core::StorageStatus::kOk);
  for (const auto capacity : {Cache::kBytes, Cache::kWideBytes}) {
    std::vector<std::uint8_t> bytes(capacity);
    Cache cache(bytes);
    cache.Clear();
    const bn::fonts::GlyphMetrics expected{102, 20, 26, -3, 19, -4, 5};
    cache.Remember(7, 1, 31, expected);
    ASSERT_TRUE(cache.Save(card, "/one"));
    const auto one = card.Contents("/one");
    ASSERT_EQ(one.size(), 68U + 12U);
    std::ranges::fill(bytes, 0xff);
    ASSERT_TRUE(cache.Load(card, "/one"));
    bn::fonts::GlyphMetrics value{};
    ASSERT_TRUE(cache.Find(7, 1, 31, value));
    EXPECT_EQ(value, expected);
    EXPECT_FALSE(cache.Pending());
    cache.Remember(7, 2, 31, expected);
    ASSERT_TRUE(cache.Save(card, "/two"));
    EXPECT_EQ(card.Contents("/two").size(), 68U + 24U);
    // After a longer file, a shorter one must not leave old rows in the buffer.
    ASSERT_TRUE(cache.Load(card, "/one"));
    EXPECT_FALSE(cache.Find(7, 2, 31, value));
    for (const auto length : {67U, 68U, 79U, 81U, 92U, static_cast<unsigned>(capacity)}) {
      auto copy = one;
      copy.resize(length);
      const auto data = std::span<const std::uint8_t>(copy);
      core::StoreLe32(copy, 12, core::Crc32(data.subspan(16), core::Crc32(data.first(12))));
      card.Put("/copy", copy);
      EXPECT_EQ(cache.Load(card, "/copy"), length == capacity);
    }
  }
}

TEST(FontReader, UsesExtraMeasurementSpaceOnlyWhenTheWorkspaceCanLendIt) {
  using Cache = bn::fonts::MetricCache;
  reader::ReaderWorkspace workspace;
  const auto sizes = reader::WorkspaceSizesFor(480);
  ASSERT_TRUE(workspace.Reserve(sizes));
  // The large cache does not fit, and the failure reserves nothing, so a
  // smaller one still fits.
  const auto minimum = sizes.first - Cache::kBytes;
  EXPECT_TRUE(workspace.PageCache(Cache::kWideBytes, minimum).empty());
  EXPECT_EQ(workspace.PageCache(Cache::kBytes, minimum).size(), Cache::kBytes);
  ASSERT_TRUE(workspace.SwitchTo(reader::ReaderWorkspace::Use::kImport));
  ASSERT_TRUE(workspace.SwitchTo(reader::ReaderWorkspace::Use::kPages));
  const auto bytes = workspace.PageCache(Cache::kWideBytes, sizes.decoder);
  ASSERT_EQ(bytes.size(), Cache::kWideBytes);

  test::FakeStorage card;
  ASSERT_EQ(card.Start(), core::StorageStatus::kOk);
  Cache wide(bytes);
  Cache small(bytes.first(Cache::kBytes));
  wide.Clear();
  EXPECT_FALSE(small.Ready());
  const bn::fonts::GlyphMetrics expected{102, 20, 26, -3, 19, -4, 5};
  for (std::uint32_t id = 0; id <= Cache::kWideCapacity; ++id) {
    wide.Remember(7, id, 31, expected);
  }
  ASSERT_TRUE(wide.Save(card, "/wide"));
  EXPECT_FALSE(small.Load(card, "/wide"));
  EXPECT_FALSE(wide.Ready());
  small.Remember(7, 0, 31, expected);
  ASSERT_TRUE(small.Save(card, "/small"));
  EXPECT_FALSE(wide.Load(card, "/small"));
  ASSERT_TRUE(wide.Load(card, "/wide"));
  EXPECT_EQ(wide.Count(), Cache::kWideCapacity);
  bn::fonts::GlyphMetrics value{};
  EXPECT_FALSE(wide.Find(7, 0, 31, value));
  for (std::uint32_t id = 1; id <= Cache::kWideCapacity; ++id) {
    ASSERT_TRUE(wide.Find(7, id, 31, value));
    EXPECT_EQ(value, expected);
  }
}

TEST(FontReader, SeparatesBodySizesInOneWorkspaceAndRejectsMisplacedSnapshots) {
  using Cache = bn::fonts::MetricCache;
  constexpr auto kSizes = bn::fonts::kRuntimeBodySizes;
  test::FakeStorage card;
  ASSERT_EQ(card.Start(), core::StorageStatus::kOk);
  std::array<std::uint8_t, Cache::kBytes> bytes{};
  // A space, which has no ink, and a glyph of another family at a size from a
  // style sheet.
  const bn::fonts::GlyphMetrics space{32, 0, 0, 0, 0, 0, 0};
  const bn::fonts::GlyphMetrics other{102, 20, 26, -3, 19, -4, 5};
  for (const bool reopening : {false, true}) {
    for (auto size = kSizes.first; size <= kSizes.last; ++size) {
      const auto path = "/m" + std::to_string(size) + ".bin";
      Cache cache(bytes, Cache::Policy::kFifo, size);
      EXPECT_FALSE(cache.Ready());
      ASSERT_EQ(cache.Load(card, path), reopening);
      ASSERT_TRUE(cache.Ready());
      if (!reopening) {
        cache.Remember(7, 3, size, space);
        cache.Remember(9, 12, 25, other);
        ASSERT_TRUE(cache.Save(card, path));
      } else {
        bn::fonts::GlyphMetrics value{};
        ASSERT_TRUE(cache.Find(7, 3, size, value));
        EXPECT_EQ(value, space);
        ASSERT_TRUE(cache.Find(9, 12, 25, value));
        EXPECT_EQ(value, other);
        EXPECT_FALSE(cache.Save(card, path));
      }
    }
  }
  EXPECT_EQ(card.reads.size(), 17U);
  EXPECT_EQ(card.written.size(), 17U);
  EXPECT_EQ(card.OpenCount(), 0);

  // A delayed save can run after the size changes. A new cache on the same
  // bytes must not write the entries that wait to be saved for another size.
  Cache large(bytes, Cache::Policy::kFifo, 31);
  ASSERT_TRUE(large.Load(card, "/m31.bin"));
  large.Remember(7, 4, 31, other);
  Cache small(bytes, Cache::Policy::kFifo, 28);
  EXPECT_FALSE(small.Pending());
  EXPECT_FALSE(small.Save(card, "/m28.bin"));
  EXPECT_TRUE(large.Pending());
  ASSERT_TRUE(small.Load(card, "/m28.bin"));
  EXPECT_FALSE(large.Ready());
  EXPECT_FALSE(Cache(bytes).Ready());
  card.Put("/m28.bin", card.Contents("/m31.bin"));
  EXPECT_FALSE(small.Load(card, "/m28.bin"));
  EXPECT_EQ(small.Count(), 0U);
  small.Remember(7, 3, 28, space);
  card.failWrites = core::StorageStatus::kNoSpace;
  EXPECT_FALSE(small.Save(card, "/m28.bin"));
  EXPECT_FALSE(small.Pending());
  ASSERT_TRUE(large.Load(card, "/m31.bin"));
  EXPECT_EQ(large.Count(), 2U);
}

TEST(FontReader, KeepsReusedMeasurementsAcrossImportWithoutWritingOnHits) {
  using Cache = bn::fonts::MetricCache;
  using Use = reader::ReaderWorkspace::Use;
  reader::ReaderWorkspace workspace;
  const auto sizes = reader::WorkspaceSizesFor(480);
  ASSERT_TRUE(workspace.Reserve(sizes));
  test::FakeStorage card;
  ASSERT_EQ(card.Start(), core::StorageStatus::kOk);
  const auto borrow = [&] {
    return Cache(workspace.PageCache(Cache::kBytes, sizes.decoder), Cache::Policy::kSecondChance);
  };
  const bn::fonts::GlyphMetrics expected{102, 20, 26, -3, 19, -4, 5};
  bn::fonts::GlyphMetrics value{};
  {
    auto cache = borrow();
    cache.Clear();
    for (std::uint32_t id = 0; id < Cache::kCapacity; ++id) {
      cache.Remember(0, id, 31, expected);
    }
    ASSERT_TRUE(cache.Find(0, 0, 31, value));
    cache.Remember(UINT32_MAX, 65535, 255, expected);
    EXPECT_FALSE(cache.Find(0, 1, 31, value));
    ASSERT_TRUE(cache.Save(card, "/metrics"));
  }
  ASSERT_TRUE(workspace.SwitchTo(Use::kImport));
  EXPECT_FALSE(borrow().Ready());
  ASSERT_TRUE(workspace.SwitchTo(Use::kPages));
  auto cache = borrow();
  EXPECT_FALSE(cache.Ready());
  ASSERT_TRUE(cache.Load(card, "/metrics"));
  ASSERT_TRUE(cache.Find(UINT32_MAX, 65535, 255, value));
  EXPECT_EQ(value, expected);
  EXPECT_TRUE(cache.Find(0, 0, 31, value));
  for (std::uint32_t id = 2; id < Cache::kCapacity; ++id) {
    EXPECT_TRUE(cache.Find(0, id, 31, value));
  }
  cache.Remember(0, 2, 287, expected);
  EXPECT_FALSE(cache.Save(card, "/metrics"));
  // Every row was used since the last eviction, so the cache clears the "used"
  // mark of every row, and then evicts the next row.
  cache.Remember(0, 3, 30, expected);
  EXPECT_FALSE(cache.Find(0, 2, 31, value));
  EXPECT_TRUE(cache.Find(0, 3, 30, value));
  // The cache has a slot for each built-in font file. When it needs another, it
  // clears all rows. A row must never match another file.
  for (std::uint32_t file = 1; file <= 12; ++file) {
    auto distinct = expected;
    distinct.advance = static_cast<std::uint16_t>(file);
    cache.Remember(file, 3, 30, distinct);
    ASSERT_TRUE(cache.Find(file, 3, 30, value));
    EXPECT_EQ(value, distinct);
    if (cache.Find(0, 3, 30, value)) {
      EXPECT_EQ(value, expected);
    }
  }
  EXPECT_FALSE(cache.Find(0, 3, 30, value));
}

TEST(FontReader, RebuildsASelectionFromThePackAndFlashWithoutASnapshot) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  core::MemoryNorFlash flash(std::span<std::uint8_t>(pack).subspan(draw::BuiltinFace::kStoreAt));
  constexpr draw::FaceId kId{{draw::FaceRole::kSerif}, draw::kItalic};
  std::uint32_t first = 0;
  for (const bool warm : {false, true}) {
    // Serif italic needs one page of the map for its header and one for its
    // plan. Only the first run also has room for the nine pages of the font
    // file.
    core::MemoryByteMap map(pack, 65536, warm ? 2 : 11);
    draw::GlyphStore store;
    ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
    BookRuns source(map, store, library);
    std::array<std::uint8_t, bn::fonts::MetricCache::kBytes> bytes{};
    bn::fonts::MetricCache cache(bytes, bn::fonts::MetricCache::Policy::kFifo, 31, &store);
    if (!warm) {
      cache.Clear();
    }
    const auto* file = source.runs.FileFor(kId);
    ASSERT_NE(file, nullptr);
    cache.UseBase(*file);
    source.metrics = &cache;
    const auto face = source.runs.ForRun(kId, 31, "ΩЖ");
    ASSERT_TRUE(face.Valid());
    EXPECT_EQ(cache.NeedsLoad(), warm);
    const auto sum = core::Crc32(source.faces[0].Tables());
    if (warm) {
      EXPECT_EQ(sum, first);
      EXPECT_FALSE(cache.Pending());
    } else {
      first = sum;
    }
    EXPECT_EQ(cache.Count(), warm ? 0U : 2U);
    for (const auto c : {0x03A9U, 0x0416U}) {
      draw::Glyph glyph;
      ASSERT_TRUE(face.Find(c, glyph));
      ASSERT_TRUE(source.Handle(glyph).has_value());
    }
    source.pictures.Begin();
    ASSERT_TRUE(source.pictures.Request(0));
    ASSERT_TRUE(source.pictures.Request(1));
    ASSERT_TRUE(source.runs.Resolve(source.pictures, store));
    EXPECT_EQ(source.opens, warm ? 0U : 1U);
    EXPECT_EQ(source.drawOpens, warm ? 0U : 1U);
  }
}

TEST(FontReader, CollectsOnlyPreviewMissesBeforeAndAfterReadingASnapshot) {
  auto pack = ReadBytes(BN_TEST_PACK);
  core::MemoryByteMap map(pack);
  draw::BuiltinFace file;
  ASSERT_TRUE(file.Open(map, draw::FaceRole::kSerif));
  const auto& plan = file.Plan();
  using Cache = bn::fonts::MetricCache;
  std::array<std::uint8_t, Cache::kBytes> bytes{};
  Cache cache(bytes);
  cache.UseBase(file);
  bn::fonts::MetricBatch batch;
  EXPECT_FALSE(batch.Collect(plan, 30, "AV office", cache));
  EXPECT_TRUE(cache.NeedsLoad());
  EXPECT_TRUE(batch.Collect(plan, 30, "AV ΩЖ", cache));
  EXPECT_EQ(batch.Count(), 2U);

  test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), core::StorageStatus::kOk);
  cache.Clear();
  cache.Remember(plan.Checksum(), plan.FontGlyph(plan.Index(0x03A9)), 30, {});
  ASSERT_TRUE(cache.Save(storage, "/metrics"));
  bytes.fill(0);
  ASSERT_TRUE(cache.Load(storage, "/metrics"));
  EXPECT_FALSE(cache.NeedsLoad());
  EXPECT_FALSE(batch.Collect(plan, 30, "AV Ω", cache));
  EXPECT_TRUE(batch.Collect(plan, 30, "AV ΩЖ", cache));
  EXPECT_EQ(batch.Count(), 1U);
  EXPECT_FALSE(cache.Pending());
}

TEST(FontReader, RestoresKerningAndLigaturesWithoutOpeningFreeType) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  core::MemoryByteMap map(pack, 65536, 10);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  std::array<std::uint8_t, bn::fonts::MetricCache::kBytes> bytes{};
  bn::fonts::MetricCache cache(bytes);
  cache.Clear();
  source.metrics = &cache;
  const auto run = [&](std::uint16_t size, std::string_view text) {
    return source.runs.ForRun({{draw::FaceRole::kSerif}}, size, text);
  };
  ASSERT_TRUE(run(31, "AV office").Valid());
  const auto count = cache.Count();
  EXPECT_GT(count, 0U);
  const auto original = core::Crc32(source.faces[0].Tables());
  // Three other sizes evict the face. The cache must then produce exactly the
  // same tables, including the ligatures and the kerning.
  for (const auto size : {22, 23, 24}) {
    ASSERT_TRUE(run(static_cast<std::uint16_t>(size), "AV").Valid());
  }
  ASSERT_TRUE(run(31, "AV office").Valid());
  EXPECT_EQ(source.opens, 4U);
  EXPECT_EQ(source.cached, 1U);
  EXPECT_EQ(core::Crc32(source.faces[1].Tables()), original);
  const auto before = cache.Count();
  ASSERT_TRUE(run(31, "AV office Z").Valid());
  EXPECT_EQ(source.opens, 5U);
  EXPECT_EQ(cache.Count(), before + 1);
  EXPECT_EQ(source.cached, 1U);
}

TEST(FontReader, KeepsBothTablesWhenTheirUnionExceedsTheByteLimit) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  core::MemoryByteMap map(pack, 65536, 30);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  constexpr auto kRole = draw::FaceRole::kSerif;
  constexpr auto kFirst = "ABCDEFG";
  constexpr auto kSecond = "HIJKLMN";
  // The buffer has room for the tables of either word, but not of both
  // together, although their glyphs are far below the limit of a selection.
  std::array<std::uint8_t, bn::fonts::MetricCache::kBytes> bytes{};
  bn::fonts::MetricCache cache(bytes);
  cache.Clear();
  source.metrics = &cache;
  ASSERT_TRUE(source.runs.ForRun({{kRole}}, 32, kFirst).Valid());
  const auto firstBytes = source.faces[0].Tables().size();
  ASSERT_TRUE(source.runs.ForRun({{kRole}}, 32, kSecond).Valid());
  const auto combined = source.faces[0].Tables().size();
  ASSERT_GT(combined, firstBytes);
  constexpr auto kOversized = "ABCDEFGHIJKLMNOPQRST";
  ASSERT_TRUE(source.runs.ForRun({{kRole}}, 32, kOversized).Valid());
  const auto room = combined - 1;
  std::array<bn::fonts::RuntimeFace, 3> faces;
  std::vector<std::uint8_t> storage(room * faces.size());
  bn::fonts::RunFaces runs(source, faces, storage);
  const auto opens = source.opens;
  ASSERT_TRUE(runs.ForRun({{kRole}}, 32, kFirst).Valid());
  ASSERT_TRUE(runs.ForRun({{kRole}}, 32, kSecond).Valid());
  EXPECT_EQ(source.limits, 1U);
  const auto built = source.attempts;
  ASSERT_TRUE(runs.ForRun({{kRole}}, 32, kFirst).Valid());
  ASSERT_TRUE(runs.ForRun({{kRole}}, 32, kSecond).Valid());
  EXPECT_EQ(source.attempts, built);
  // If a word exceeds the limit, the code must not open the font file again.
  // Neither a long prefetch nor a failed replacement can evict the usable face.
  const auto original = core::Crc32(faces[0].Tables());
  runs.Prefetch({{kRole}}, 32, kOversized);
  EXPECT_FALSE(source.declined);
  EXPECT_FALSE(runs.ForRun({{kRole}}, 32, kOversized).Valid());
  EXPECT_EQ(source.declined, BookRuns::Fallback::kTables);
  EXPECT_EQ(source.opens, opens);
  EXPECT_EQ(core::Crc32(faces[0].Tables()), original);
  source.busy = true;
  const auto attempts = source.attempts;
  EXPECT_FALSE(runs.ForRun({{kRole}}, 32, "OP").Valid());
  EXPECT_EQ(source.declined, BookRuns::Fallback::kWorker);
  EXPECT_EQ(source.attempts, attempts + 1);
  ASSERT_TRUE(runs.ForRun({{kRole}}, 32, kFirst).Valid());
  EXPECT_EQ(source.attempts, attempts + 1);
  EXPECT_FALSE(runs.ForRun({{kRole}}, 32, "cafe\u0301").Valid());
  EXPECT_EQ(source.declined, BookRuns::Fallback::kCharacter);
  EXPECT_FALSE(runs.ForRun({{kRole}}, 48, "office").Valid());
  EXPECT_EQ(source.declined, BookRuns::Fallback::kSize);
  EXPECT_FALSE(runs.ForRun({{kRole}}, 32, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz").Valid());
  EXPECT_EQ(source.declined, BookRuns::Fallback::kSelection);
}

TEST(FontReader, ReusesDisjointTablesAndEvictsOnlyTheLeastRecentlyUsed) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  core::MemoryByteMap map(pack, 65536, 30);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  auto& runs = source.runs;
  constexpr auto kRole = draw::FaceRole::kSerif;
  constexpr auto kLower = "abcdefghijklmnopqrstuvwxyz";
  constexpr auto kUpper = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
  const auto serif = [&](std::string_view text) { return runs.ForRun({{kRole}}, 31, text); };
  ASSERT_TRUE(serif(kLower).Valid());
  ASSERT_TRUE(serif(kUpper).Valid());
  ASSERT_TRUE(runs.ForRun({{draw::FaceRole::kSans}}, 31, "AV").Valid());
  const auto built = source.attempts;
  for (int pass = 0; pass < 4; ++pass) {
    // The prefetched text fits in an empty slot, but in neither serif face.
    // Each word already has a complete face, so nothing is built.
    runs.Prefetch({{kRole}}, 31, "abcdefghijklm ABCDEFGHIJKLM");
    ASSERT_TRUE(serif(kUpper).Valid());
    ASSERT_TRUE(serif(kLower).Valid());
  }
  EXPECT_EQ(source.attempts, built);
  ASSERT_TRUE(serif("AV office").Valid());
  ASSERT_TRUE(serif(kUpper).Valid());
  ASSERT_TRUE(serif(kLower).Valid());
  EXPECT_EQ(source.attempts, built + 1);
  // The new size evicts the sans face, which was used least recently.
  ASSERT_TRUE(runs.ForRun({{kRole}}, 32, "AV").Valid());
  ASSERT_TRUE(serif(kUpper).Valid());
  ASSERT_TRUE(serif(kLower).Valid());
  EXPECT_EQ(source.attempts, built + 2);
  ASSERT_TRUE(runs.ForRun({{draw::FaceRole::kSans}}, 31, "AV").Valid());
  EXPECT_EQ(source.attempts, built + 3);
  EXPECT_FALSE(source.declined);
}

TEST(FontReader, BatchesOnlyMissingMeasurementsWhenThePreviewOutgrowsASelection) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  core::MemoryByteMap map(pack, 65536, 30);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  using draw::FaceRole;
  constexpr auto kRole = FaceRole::kSerif;
  constexpr std::string_view kText = "ABCDEFGHIJKLMNOPQRSTUVWXYZ abcdefghijklmnopqrstuvwxyz AV office flight café";
  auto& runs = source.runs;
  runs.Prefetch({{kRole}}, 31, kText);
  EXPECT_EQ(source.opens, 0U);
  std::array<std::uint8_t, bn::fonts::MetricCache::kWideBytes> bytes{};
  bn::fonts::MetricCache cache(bytes);
  cache.Clear();
  source.metrics = &cache;
  ASSERT_TRUE(runs.ForRun({{kRole}}, 31, "AV").Valid());
  const auto original = core::Crc32(source.faces[0].Tables());
  EXPECT_FALSE(runs.ForRun({{kRole}}, 31, kText).Valid());
  runs.Prefetch({{kRole}}, 31, "東京");
  EXPECT_EQ(source.opens, 1U);
  const auto before = cache.Count();
  runs.Prefetch({{kRole}}, 31, kText);
  EXPECT_EQ(source.opens, 2U);
  EXPECT_EQ(source.batches, 1U);
  EXPECT_GT(cache.Count(), before);
  EXPECT_EQ(core::Crc32(source.faces[0].Tables()), original);
  const auto count = cache.Count();
  ASSERT_TRUE(runs.ForRun({{kRole}}, 31, "café").Valid());
  ASSERT_TRUE(runs.ForRun({{kRole}}, 31, "office flight").Valid());
  ASSERT_TRUE(runs.ForRun({{kRole}}, 31, "ABCDEFGHIJKLMNOPQRSTUVWXYZ").Valid());
  ASSERT_TRUE(runs.ForRun({{kRole}}, 31, "abcdefghijklmnopqrstuvwxyz").Valid());
  runs.Prefetch({{kRole}}, 31, kText);
  EXPECT_EQ(source.opens, 2U);
  EXPECT_EQ(cache.Count(), count);
  runs.Prefetch({{kRole}}, 30, kText);
  EXPECT_EQ(source.batches, 2U);
  ASSERT_NE(source.runs.FileFor({{FaceRole::kSans}}), nullptr);
  runs.Prefetch({{FaceRole::kSans}}, 31, kText);
  EXPECT_EQ(source.opens, 4U);
  EXPECT_EQ(source.batches, 3U);
}

TEST(FontReader, BatchesAroundUnsupportedWordsWithoutOfferingPartialFaces) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  core::MemoryByteMap map(pack, 65536, 30);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  std::array<std::uint8_t, bn::fonts::MetricCache::kWideBytes> bytes{};
  bn::fonts::MetricCache cache(bytes);
  cache.Clear();
  source.metrics = &cache;
  auto& runs = source.runs;
  constexpr auto kRole = draw::FaceRole::kSans;
  constexpr auto kText = "“café” a\u0301 東京 office—£12";
  runs.Prefetch({{kRole}}, 27, kText);
  EXPECT_FALSE(source.declined);
  ASSERT_EQ(source.batches, 1U);
  EXPECT_EQ(source.attempts, 0U);
  ASSERT_TRUE(runs.ForRun({{kRole}}, 27, "“café”").Valid());
  ASSERT_TRUE(runs.ForRun({{kRole}}, 27, "office—£12").Valid());
  EXPECT_EQ(source.opens, 1U);
  const auto attempts = source.attempts;
  for (const auto* text : {kText, "a\u0301", "x\t", "x\x7F", "x\xC0\xAF", "x\xE2\x80", "x\uF730"}) {
    EXPECT_FALSE(runs.ForRun({{kRole}}, 27, text).Valid());
    EXPECT_EQ(source.declined, BookRuns::Fallback::kCharacter);
  }
  // A direction override needs shaping, not only the substitution of glyphs.
  std::array<char, core::kMostCharacterBytes> direction{};
  const auto length = core::EncodeCharacter(0x202E, direction);
  EXPECT_FALSE(runs.ForRun({{kRole}}, 27, {direction.data(), length}).Valid());
  EXPECT_EQ(source.declined, BookRuns::Fallback::kCharacter);
  runs.Prefetch({{kRole}}, 27, kText);
  EXPECT_EQ(source.attempts, attempts);
  EXPECT_EQ(source.opens, 1U);
}

TEST(FontReader, BorrowsOnlyMissingSymbolsAndDropsTheFallbackBeforeTheNextRun) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  core::MemoryByteMap map(pack, 65536, 17);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  draw::FontImage fonts;
  ASSERT_EQ(fonts.Open(pack), draw::FontStatus::kOk);
  layout::FaceMeasure measure;
  measure.UseRunFaces(source.runs);
  measure.SetFace(0, fonts.Find(draw::FaceRole::kSerif, 0, 30));
  measure.SetRunFace(0, {{draw::FaceRole::kSerif}}, 27);
  for (const auto text : {"A→B", "∞", "f→i", "≤≥"}) {
    const auto& run = measure.ForText(0, text);
    ASSERT_NE(&run, &measure) << text;
    EXPECT_EQ(run.FaceOf(0).Size(), 27);
    EXPECT_EQ(run.FallbackOf(0).Size(), 27);
    EXPECT_EQ(run.FallbackOf(0).Role(), draw::FaceRole::kMono);
    layout::GlyphRun glyphs(run, text, 0);
    draw::Glyph glyph;
    bool drawn = false;
    std::size_t count = 0;
    while (glyphs.Next(glyph, drawn)) {
      ASSERT_TRUE(drawn);
      ASSERT_NE(glyph.index, 0U);
      const auto handle = source.Handle(glyph);
      ASSERT_TRUE(handle);
      const auto ch = core::CharacterAt(text, count);
      EXPECT_EQ(source.pictures.RoleAt(*handle), ch.codePoint < 128 ? draw::FaceRole::kSerif : draw::FaceRole::kMono);
      count += ch.bytes;
    }
    EXPECT_EQ(count, std::string_view(text).size());
    EXPECT_FALSE(source.declined);
    const auto& plain = measure.ForText(0, "office");
    ASSERT_NE(&plain, &measure);
    EXPECT_FALSE(plain.FallbackOf(0).Valid());
  }
  EXPECT_EQ(&measure.ForText(0, "A→東京"), &measure);
  EXPECT_EQ(&measure.ForText(0, "a\u0301→"), &measure);
  EXPECT_FALSE(measure.FallbackOf(0).Valid());
}

TEST(FontReader, KeepsMorePlansOnLargeReadersAndReclaimsMappingsUnderPressure) {
  auto pack = ReadBytes(BN_TEST_PACK);
  draw::GlyphStore store;
  using Pack = draw::BuiltinFace;
  for (const auto pages : {7U, 64U}) {
    core::MemoryByteMap map(pack, Pack::kPageBytes, pages);
    for (const auto psram : {0U, 8388608U}) {
      BookRuns source(map, store, nullptr);
      source.runs.Configure(psram);
      const auto styles = std::span(Pack::kFiles).first(bn::fonts::FontBudget::kMostPlans);
      for (auto pass = 0; pass < 2; ++pass) {
        for (const auto id : styles) {
          const auto* file = source.runs.FileFor(id);
          ASSERT_NE(file, nullptr);
          EXPECT_TRUE(file->Plan().HasTables());
          EXPECT_FALSE(file->Plan().IsBound());
        }
        if (pass == 0) {
          source.bindings = 0;
        }
      }
      if (psram != 0 && pages == 64) {
        EXPECT_EQ(source.bindings, 0U);
      } else {
        EXPECT_GE(source.bindings, styles.size());
      }
      EXPECT_LE(map.MostMappedBytes(), pages * Pack::kPageBytes);
    }
    EXPECT_EQ(map.MappedBytes(), 0U);
  }
}

TEST(FontReader, DrawsSymbolsFromSeparateFilesAtTheRequestedSizeAfterMappingEviction) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  core::MemoryByteMap map(pack, 65536, 32);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  draw::FontImage fonts;
  ASSERT_EQ(fonts.Open(pack), draw::FontStatus::kOk);
  layout::FaceMeasure measure;
  measure.UseRunFaces(source.runs);
  measure.SetFace(0, fonts.Find(draw::FaceRole::kSerif, 0, 30));
  measure.SetRunFace(0, {{draw::FaceRole::kSerif}}, 31);
  std::vector<std::uint32_t> handles;
  for (const auto text : {"A∑", "B♈", "C☞", "D🂡"}) {
    const auto& run = measure.ForText(0, text);
    ASSERT_NE(&run, &measure) << text;
    EXPECT_EQ(run.FaceOf(0).Size(), 31);
    EXPECT_EQ(run.FallbackOf(0).Size(), 31);
    EXPECT_EQ(run.FallbackOf(0).Role(), draw::FaceRole::kFallback);
    layout::GlyphRun glyphs(run, text, 0);
    draw::Glyph glyph;
    bool drawn = false;
    for (const auto role : {draw::FaceRole::kSerif, draw::FaceRole::kFallback}) {
      ASSERT_TRUE(glyphs.Next(glyph, drawn));
      ASSERT_TRUE(drawn);
      ASSERT_NE(glyph.index, 0U);
      const auto handle = source.Handle(glyph);
      if (!handle) {
        FAIL() << text;
      }
      EXPECT_EQ(source.pictures.RoleAt(*handle), role);
      handles.push_back(*handle);
    }
  }
  source.pictures.Begin();
  for (const auto handle : handles) {
    ASSERT_TRUE(source.pictures.Request(handle));
  }
  ASSERT_TRUE(source.runs.Resolve(source.pictures, store));
  EXPECT_EQ(source.drawOpens, 4U);
  for (const auto handle : handles) {
    EXPECT_FALSE(source.Picture(handle).empty());
  }
  // Drawing evicted the body face. Each symbol must now go directly to the file
  // that has it.
  source.bindings = 0;
  for (const auto text : {"B♈", "C☞", "A∑", "D🂡"}) {
    const auto& run = measure.ForText(0, text);
    ASSERT_TRUE(run.FallbackOf(0).Valid());
  }
  EXPECT_LE(source.bindings, 5U);
  EXPECT_EQ(&measure.ForText(0, "Aب"), &measure);
}

TEST(FontReader, EndsLookaheadBeforeASplitUtf8Character) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  core::MemoryByteMap map(pack, 65536, 30);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  draw::FontImage fonts;
  ASSERT_EQ(fonts.Open(pack), draw::FontStatus::kOk);
  layout::FaceMeasure measure;
  measure.UseRunFaces(source.runs);
  measure.SetFace(0, fonts.Find(draw::FaceRole::kSerif, 0, 30));
  measure.SetRunFace(0, {{draw::FaceRole::kSerif}}, 27);
  // The prefetch limit of 128 bytes ends inside the three bytes of the dash.
  measure.Prefetch(std::string(125, 'a') + "z—next", 0);
  ASSERT_EQ(source.opens, 1U);
  ASSERT_TRUE(source.runs.ForRun({{draw::FaceRole::kSerif}}, 27, "az").Valid());
  EXPECT_EQ(source.attempts, 1U);
  EXPECT_FALSE(source.runs.ForRun({{draw::FaceRole::kSerif}}, 27, "z\xE2\x80").Valid());
  EXPECT_EQ(source.declined, BookRuns::Fallback::kCharacter);
}

TEST(FontReader, GrowsRunMetricsWithoutRenumberingOrDroppingEarlierPictures) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  core::MemoryByteMap map(pack, 65536, 10);
  core::MemoryNorFlash flash(std::span<std::uint8_t>(pack).subspan(draw::BuiltinFace::kStoreAt));
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
  BookRuns source(map, store, library);
  source.access = bn::fonts::RunFaces::Access::kFile;
  using draw::FaceRole;
  const auto serif = [&](std::string_view text) { return source.runs.ForRun({{FaceRole::kSerif}}, 30, text); };
  EXPECT_FALSE(serif(" ").Valid());
  EXPECT_FALSE(serif("東京").Valid());
  EXPECT_FALSE(source.runs.ForRun({{FaceRole::kUi}}, 30, "UI").Valid());
  EXPECT_EQ(source.opens, 0U);
  draw::Glyph original;
  ASSERT_TRUE(serif("zoo").Find('z', original));
  const auto handle = source.Handle(original).value_or(UINT32_MAX);
  ASSERT_NE(handle, UINT32_MAX);
  Placed placed{};
  placed.kind = Placed::Kind::kStored;
  placed.picture = handle;
  const draw::FontImage unused;
  source.Resolve(unused, {&placed, 1});
  const auto picture = source.Picture(handle);
  ASSERT_FALSE(picture.empty());
  const auto before = core::Crc32(picture);
  ASSERT_TRUE(serif("AV office").Valid());
  const auto count = source.faces[0].Count();
  EXPECT_FALSE(serif("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ").Valid());
  EXPECT_FALSE(source.runs.ForRun({{FaceRole::kSerif}}, 48, "zoo").Valid());
  EXPECT_EQ(source.opens, 2U);
  EXPECT_EQ(source.faces[0].Count(), count);
  // The map has room for only one font file, so the code must release the
  // serif's file, although two slots are free.
  ASSERT_TRUE(source.runs.ForRun({{FaceRole::kSans}}, 30, "office").Valid());
  EXPECT_GT(source.refused, 0U);
  draw::Glyph current;
  ASSERT_TRUE(serif("zoo").Find('z', current));
  EXPECT_EQ(source.Handle(current), handle);
  EXPECT_EQ(core::Crc32(source.Picture(handle)), before);
  source.Resolve(unused, {&placed, 1});
  EXPECT_EQ(source.pictures.Totals().hits, 1U);
  EXPECT_EQ(source.drawn, 1U);
}

TEST(FontReader, KeepsTwentyFourFamilySizePairsInEightMiB) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  core::MemoryByteMap map(pack, 65536, 30);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  auto& runs = source.runs;
  runs.Configure(8388608);
  ASSERT_EQ(runs.Budget().metricSlots, 24U);
  EXPECT_EQ(runs.PageBytes(), 0U);
  using draw::FaceRole;
  constexpr std::string_view kLetters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
  for (unsigned pass = 0; pass < 2; ++pass) {
    for (const auto role : {FaceRole::kSerif, FaceRole::kSans, FaceRole::kMono}) {
      for (std::uint16_t size = 24; size < 32; ++size) {
        SCOPED_TRACE(size);
        const auto face = runs.ForRun({{role}}, size, kLetters);
        ASSERT_TRUE(face.Valid());
        EXPECT_EQ(face.Role(), role);
        EXPECT_EQ(face.Size(), size);
        EXPECT_GE(face.Glyphs(), kLetters.size());
      }
    }
    EXPECT_EQ(source.opens, 24U);
  }
  ASSERT_TRUE(runs.ForRun({{FaceRole::kSerif}}, 32, kLetters).Valid());
  ASSERT_TRUE(runs.ForRun({{FaceRole::kMono}}, 31, kLetters).Valid());
  EXPECT_EQ(source.opens, 25U);
  ASSERT_TRUE(runs.ForRun({{FaceRole::kSerif}}, 24, kLetters).Valid());
  EXPECT_EQ(source.opens, 26U);
}

TEST(FontReader, MatchesTheFileMetricsAtEveryBuiltInSize) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  core::MemoryByteMap map(pack, 65536, 30);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  for (const auto id : draw::BuiltinFace::kFaces) {
    const auto role = id.family.kind;
    SCOPED_TRACE(unsigned{id.style});
    SCOPED_TRACE(static_cast<unsigned>(role));
    for (auto pixels = draw::BuiltinFace::kFirstSize; pixels <= draw::BuiltinFace::kLastSize; ++pixels) {
      SCOPED_TRACE(pixels);
      const auto before = source.opens;
      const auto row = source.runs.Metrics(id, pixels);
      EXPECT_EQ(source.opens, before);
      const auto face = source.runs.ForRun(id, pixels, "AV office");
      ASSERT_TRUE(face.Valid());
      EXPECT_EQ(face.Size(), pixels);
      EXPECT_EQ(face.Role(), role);
      EXPECT_EQ(face.Style(), id.style);
      EXPECT_EQ(face.Ascent(), row.ascent);
      EXPECT_EQ(face.Descent(), row.descent);
      EXPECT_EQ(face.LineHeight(), row.height);
      draw::Glyph space;
      ASSERT_TRUE(face.Find(' ', space));
      EXPECT_EQ(space.advance, row.spaceAdvance);
    }
  }
}

TEST(FontReader, KeepsPicturesAcrossSizeAndAlphabetReplacement) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  core::MemoryByteMap map(pack, 65536, 10);
  core::MemoryNorFlash flash(std::span<std::uint8_t>(pack).subspan(draw::BuiltinFace::kStoreAt));
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
  BookRuns source(map, store, library);
  const auto serif = [&](std::uint16_t size, std::string_view text) {
    return source.runs.ForRun({{draw::FaceRole::kSerif}}, size, text);
  };
  std::array<Placed, 4> page{};
  constexpr std::array<std::uint16_t, 4> kSizes{26, 31, 37, 32};
  for (std::size_t i = 0; i < page.size(); ++i) {
    draw::Glyph letter;
    ASSERT_TRUE(serif(kSizes[i], "abcdefghijklmnopqrstuvwxyz").Find('a', letter));
    page[i].kind = Placed::Kind::kStored;
    page[i].picture = source.Handle(letter).value_or(UINT32_MAX);
    ASSERT_NE(page[i].picture, UINT32_MAX);
  }
  const draw::FontImage unused;
  source.Resolve(unused, page);
  EXPECT_EQ(source.drawn, 4U);
  EXPECT_EQ(source.drawOpens, 1U);
  ASSERT_TRUE(serif(31, "ABCDEFGHIJKLMNOPQRSTUVWXYZ").Valid());
  for (std::size_t i = 0; i < page.size(); ++i) {
    const auto handle = page[i].picture;
    ASSERT_FALSE(source.Picture(handle).empty());
    draw::Glyph letter;
    ASSERT_TRUE(serif(kSizes[i], "a").Find('a', letter));
    EXPECT_EQ(source.Handle(letter), handle);
  }
  source.Resolve(unused, page);
  EXPECT_EQ(source.drawn, 4U);
  EXPECT_EQ(source.pictures.Totals().hits, 4U);
  source.Clear();
  EXPECT_TRUE(source.Picture(0).empty());
  EXPECT_FALSE(source.pictures.Request(0));
}

TEST(FontReader, ReportsPageHandleExhaustionAndRetainsEarlierHandles) {
  bn::fonts::PageGlyphs pictures;
  std::array<std::uint8_t, bn::fonts::PageGlyphs::kBytes> buffer{};
  pictures.Bind(buffer);
  const draw::Glyph measured{};
  const auto keep = [&](std::uint32_t glyph) { return pictures.Keep(draw::FaceRole::kSerif, 1, 31, glyph, measured); };
  for (std::uint32_t i = 0; i < bn::fonts::PageGlyphs::kCapacity; ++i) {
    EXPECT_EQ(keep(i + 1), i);
  }
  const auto overflow = keep(1000);
  EXPECT_EQ(overflow, UINT32_MAX);
  EXPECT_FALSE(pictures.Request(overflow));
  EXPECT_TRUE(pictures.PictureAt(overflow).empty());
  EXPECT_EQ(keep(1), 0U);
  EXPECT_TRUE(pictures.Request(0));
  pictures.Clear();
  EXPECT_EQ(keep(1000), 0U);
}

TEST(FontReader, KeepsExtraHandlesStableWhenThePageRunsOutOfRoom) {
  using Page = bn::fonts::PageGlyphs;
  Page page;
  std::array<std::uint8_t, Page::kBytes> buffer{};
  page.Bind(buffer, Page::Retention::kAcrossPages);
  draw::PageInk spare;
  std::array<std::uint8_t, 2049> tail{};
  // The spare bytes have room only for the pointer table. The failure must
  // return them all.
  spare.Offer(std::span(tail).last(300));
  const auto keep = [&](std::uint32_t id) { return page.Keep(draw::FaceRole::kMono, 2, 24, id, {}, &spare); };
  for (std::uint32_t i = 0; i < Page::kCapacity; ++i) {
    ASSERT_EQ(keep(i + 1), i);
  }
  EXPECT_EQ(keep(Page::kCapacity + 1), UINT32_MAX);
  EXPECT_EQ(spare.Used(), 0U);
  spare.Offer(tail);
  for (std::uint32_t i = Page::kCapacity; i < 512; ++i) {
    if (keep(i + 1) == UINT32_MAX) {
      break;
    }
    ASSERT_EQ(page.Count(), i + 1);
  }
  ASSERT_GE(page.ExtraHandles(), 32U);
  EXPECT_EQ(spare.Used(), page.HandleBytes());
  EXPECT_EQ(page.SpillBytes(), 0U);
  EXPECT_EQ(keep(999), UINT32_MAX);
  const auto used = spare.Used();
  page.Begin(&spare);
  for (std::uint32_t i = 0; i < page.Count(); ++i) {
    EXPECT_EQ(keep(i + 1), i);
    EXPECT_TRUE(page.Request(i));
    EXPECT_EQ(page.RoleAt(i), draw::FaceRole::kMono);
    EXPECT_EQ(page.SizeAt(i), 24U);
  }
  EXPECT_EQ(spare.Used(), used);
  EXPECT_FALSE(page.Request(UINT32_MAX));
  page.Clear();
  tail.fill(0xff);
  EXPECT_EQ(page.ExtraHandles(), 0U);
  EXPECT_EQ(page.HandleBytes(), 0U);
  EXPECT_EQ(page.Resident(), 0U);
  EXPECT_EQ(keep(999), 0U);
  EXPECT_EQ(keep(Page::kCapacity + 1), 1U);
}

TEST(FontReader, RetiresPreferredPicturesBeforeThePanelReclaimsItsSpareBytes) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  core::MemoryByteMap map(pack, 65536, 30);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  auto& page = source.pictures;
  using Role = draw::FaceRole;
  using Page = bn::fonts::PageGlyphs;
  // Test two slots, with and without borrowed bytes, and then more slots for
  // kept bitmaps than handles on the page, as on an X4.
  for (const auto bytes : {512U, 1024U, 2048U}) {
    SCOPED_TRACE(bytes);
    const std::uint16_t slots = bytes == 2048 ? 4 : 2;
    std::array<std::uint8_t, 2048> buffer{};
    page.Bind(buffer, Page::Retention::kAcrossPages, {.pictureBytes = bytes, .pageHandles = 2, .residents = slots});
    ASSERT_TRUE(page.Bound());
    std::array<std::uint8_t, 4096> tail{};
    draw::PageInk spare;
    spare.Offer(tail);
    const auto keep = [&](Role role, char character, unsigned index) {
      const auto face = source.runs.ForRun({{role}}, 31, "MW");
      draw::Glyph glyph;
      ASSERT_TRUE(face.Find(static_cast<std::uint8_t>(character), glyph));
      ASSERT_EQ(source.runs.Handle(glyph, page, &spare), index);
    };
    ASSERT_NO_FATAL_FAILURE(keep(Role::kSerif, 'M', 0));
    ASSERT_NO_FATAL_FAILURE(keep(Role::kSerif, 'W', 1));
    ASSERT_NO_FATAL_FAILURE(keep(Role::kSans, 'M', 2));
    ASSERT_NO_FATAL_FAILURE(keep(Role::kSans, 'W', 3));
    ASSERT_EQ(page.ExtraHandles(), 2U);
    const auto resolve = [&] {
      page.Begin(&spare);
      page.Prefer(Role::kSans, 31);
      for (unsigned i = 0; i < page.Count(); ++i) {
        ASSERT_TRUE(page.Request(i));
      }
      ASSERT_TRUE(source.runs.Resolve(page, store));
    };
    ASSERT_NO_FATAL_FAILURE(resolve());
    ASSERT_EQ(page.Pending(), 4U);
    ASSERT_EQ(page.SpillBytes() != 0, bytes == 512);
    const auto first = page.PictureAt(2);
    const auto second = page.PictureAt(3);
    const auto m = core::Crc32(first);
    const auto w = core::Crc32(second);
    ASSERT_NO_FATAL_FAILURE(resolve());
    EXPECT_EQ(page.PictureAt(2).data(), first.data());
    EXPECT_EQ(page.PictureAt(3).data(), second.data());
    page.Clear();
    tail.fill(0xff);
    spare = {};
    page.Clear();
    EXPECT_EQ(page.Resident(), slots);
    EXPECT_EQ(page.Pending(), 0U);
    if (slots == 4) {
      const auto used = page.RamBytes();
      // A bitmap can move to an extra handle and back without another
      // allocation or a duplicate hash entry.
      for (int turn = 0; turn < 3; ++turn) {
        spare.Offer(tail);
        ASSERT_NO_FATAL_FAILURE(keep(Role::kSerif, 'W', 0));
        ASSERT_NO_FATAL_FAILURE(keep(Role::kSerif, 'M', 1));
        ASSERT_NO_FATAL_FAILURE(keep(Role::kSans, 'W', 2));
        ASSERT_NO_FATAL_FAILURE(keep(Role::kSans, 'M', 3));
        ASSERT_NO_FATAL_FAILURE(keep(Role::kSans, 'W', 2));
        ASSERT_NO_FATAL_FAILURE(resolve());
        EXPECT_EQ(page.Reused(), 4U);
        EXPECT_EQ(page.RamCount(), 4U);
        EXPECT_EQ(page.Pending(), 0U);
        EXPECT_EQ(core::Crc32(page.PictureAt(2)), w);
        page.Clear();
        tail.fill(0xff);
        spare = {};
        EXPECT_EQ(page.Resident(), 4U);
        EXPECT_EQ(page.RamBytes(), used);
      }
    } else {
      EXPECT_EQ(page.RamBytes(), first.size() + second.size());
    }
    ASSERT_NO_FATAL_FAILURE(keep(Role::kSans, 'W', 0));
    ASSERT_NO_FATAL_FAILURE(keep(Role::kSans, 'M', 1));
    ASSERT_NO_FATAL_FAILURE(resolve());
    EXPECT_EQ(page.Reused(), 2U);
    EXPECT_EQ(page.Pending(), 0U);
    EXPECT_EQ(core::Crc32(page.PictureAt(0)), w);
    EXPECT_EQ(core::Crc32(page.PictureAt(1)), m);
    page.Clear();
  }
}

TEST(FontReader, KeepsDrawingSmallerGlyphsWhenNeitherInkBufferFitsTheFirst) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  core::MemoryByteMap map(pack, 65536, 30);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  // The buffer has room for the periods, but not for the large W.
  std::array<std::uint8_t, 224> buffer{};
  auto& page = source.pictures;
  page.Bind(buffer, bn::fonts::PageGlyphs::Retention::kAcrossPages,
            {.pictureBytes = buffer.size(), .pageHandles = 3, .residents = 3});
  ASSERT_TRUE(page.Bound());
  const auto place = [&](draw::FaceRole role, char character, std::uint32_t index) {
    const auto face = source.runs.ForRun({{role}}, 38, "W.");
    draw::Glyph glyph;
    ASSERT_TRUE(face.Find(static_cast<std::uint8_t>(character), glyph));
    ASSERT_EQ(source.Handle(glyph), index);
  };
  ASSERT_NO_FATAL_FAILURE(place(draw::FaceRole::kSerif, 'W', 0));
  ASSERT_NO_FATAL_FAILURE(place(draw::FaceRole::kSerif, '.', 1));
  ASSERT_NO_FATAL_FAILURE(place(draw::FaceRole::kSans, '.', 2));
  draw::PageInk spare;
  std::array<std::uint8_t, 8> tail{};
  spare.Offer(tail);
  page.Begin(&spare);
  ASSERT_TRUE(page.Request(0));
  ASSERT_TRUE(page.Request(1));
  ASSERT_TRUE(page.Request(2));
  EXPECT_FALSE(source.runs.Resolve(page, store));
  EXPECT_TRUE(page.PictureAt(0).empty());
  EXPECT_FALSE(page.PictureAt(1).empty());
  EXPECT_FALSE(page.PictureAt(2).empty());
  EXPECT_EQ(page.Pending(), 2U);
  EXPECT_EQ(spare.Used(), 0U);
  page.Clear();
  EXPECT_EQ(page.Resident(), 2U);
}

TEST(FontReader, BorrowsFlashAndKeepsFreshInkWhenTheStoreFillsOrFails) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  core::MemoryByteMap map(pack, 65536, 10);
  std::array<std::uint8_t, core::NorFlash::kSectorBytes> bytes{};
  bytes.fill(0xFF);
  core::MemoryNorFlash flash(bytes);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  std::array<Placed, 2> page{};
  const auto place = [&] {
    const auto face = source.runs.ForRun({{draw::FaceRole::kSerif}}, 31, "AB");
    for (std::size_t i = 0; i < page.size(); ++i) {
      draw::Glyph letter;
      ASSERT_TRUE(face.Find(i == 0 ? 'A' : 'B', letter));
      page[i].kind = Placed::Kind::kStored;
      page[i].picture = source.Handle(letter).value_or(UINT32_MAX);
      ASSERT_EQ(page[i].picture, i);
    }
  };
  const draw::FontImage unused;
  ASSERT_NO_FATAL_FAILURE(place());
  source.Resolve(unused, page);
  ASSERT_EQ(source.pictures.RamCount(), 2U);
  const auto a = core::Crc32(source.Picture(0));
  const auto b = core::Crc32(source.Picture(1));
  ASSERT_NE(a, b);
  ASSERT_EQ(store.Open(flash, {.groupSectors = 1, .slots = 1}), draw::GlyphStoreStatus::kOk);
  for (unsigned pass = 0; pass < 2; ++pass) {
    source.Clear();
    ASSERT_NO_FATAL_FAILURE(place());
    source.Resolve(unused, page);
    EXPECT_EQ(source.pictures.Totals().hits, pass);
    EXPECT_EQ(source.pictures.RamCount(), 1U);
    EXPECT_EQ(source.pictures.RamBytes(), source.Picture(1).size());
    EXPECT_EQ(core::Crc32(source.Picture(0)), a);
    EXPECT_EQ(core::Crc32(source.Picture(1)), b);
    EXPECT_EQ(flash.Erases(), 0U);
  }
  source.GiveBackMemory();
  EXPECT_FALSE(source.pictures.Bound());
  store.Close();
  bytes.fill(0xFF);
  ASSERT_EQ(store.Open(flash, {.groupSectors = 1, .slots = 2}), draw::GlyphStoreStatus::kOk);
  // The record is valid, but has the wrong metrics. It must not replace the
  // correct bitmap, or make the store erase a group.
  const auto& plan = source.runs.FileFor({})->Plan();
  const draw::GlyphKey key{
      .font = plan.Checksum(), .glyph = plan.FontGlyph(plan.Index('A')), .size = 31, .rules = bn::fonts::kGlyphRules};
  const std::array<std::uint8_t, 1> dot{0xFF};
  const draw::StoredGlyph stale{.width = 1, .height = 1, .picture = dot};
  ASSERT_EQ(store.Put(key, stale.Head(), dot), draw::GlyphStoreStatus::kOk);
  draw::StoredGlyph read;
  ASSERT_TRUE(draw::StoredGlyph::Read(store.Find(key), read));
  ASSERT_NO_FATAL_FAILURE(place());
  source.Resolve(unused, page);
  EXPECT_EQ(source.pictures.RamCount(), 1U);
  EXPECT_EQ(core::Crc32(source.Picture(0)), a);
  EXPECT_EQ(core::Crc32(source.Picture(1)), b);
  EXPECT_EQ(flash.Erases(), 0U);
  source.GiveBackMemory();
  store.Close();
  bytes.fill(0xFF);
  ASSERT_EQ(store.Open(flash, {.groupSectors = 1, .slots = 2}), draw::GlyphStoreStatus::kOk);
  flash.CutPowerAfter(12);
  ASSERT_NO_FATAL_FAILURE(place());
  source.Resolve(unused, page);
  EXPECT_TRUE(flash.PowerIsOff());
  EXPECT_EQ(source.pictures.RamCount(), 2U);
  EXPECT_EQ(core::Crc32(source.Picture(0)), a);
  EXPECT_EQ(core::Crc32(source.Picture(1)), b);
}

TEST(FontReader, ReadsOnlyFlashMissesFromTheCardAndPromotesThemToRam) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  core::MemoryByteMap map(pack, 65536, 10);
  std::array<std::uint8_t, core::NorFlash::kSectorBytes> bytes{};
  bytes.fill(0xFF);
  core::MemoryNorFlash flash(bytes);
  draw::GlyphStore store;
  test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), core::StorageStatus::kOk);
  std::array<std::uint8_t, bn::fonts::CardGlyphs::kScratch> scratch{};
  bn::fonts::CardGlyphs card(storage, "/glyphs", scratch);
  BookRuns source(map, store, library);
  source.retention = bn::fonts::PageGlyphs::Retention::kAcrossPages;
  source.card = &card;
  const auto place = [&](std::string_view text) {
    const auto face = source.runs.ForRun({{draw::FaceRole::kSerif}}, 31, text);
    ASSERT_TRUE(face.Valid());
    source.Clear();
    std::vector<Placed> page(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
      draw::Glyph letter;
      ASSERT_TRUE(face.Find(static_cast<unsigned char>(text[i]), letter));
      page[i].kind = Placed::Kind::kStored;
      page[i].picture = source.Handle(letter).value_or(UINT32_MAX);
      ASSERT_EQ(page[i].picture, i);
    }
    const draw::FontImage unused;
    source.Resolve(unused, page);
  };
  ASSERT_EQ(store.Open(flash, {.groupSectors = 1, .slots = 1}), draw::GlyphStoreStatus::kOk);
  ASSERT_NO_FATAL_FAILURE(place("ABC"));
  EXPECT_EQ(source.drawn, 3U);
  ASSERT_EQ(source.pictures.Pending(), 2U);
  EXPECT_FALSE(storage.Has("/glyphs"));
  bn::fonts::CardGlyphs tooSmall(storage, "/glyphs", std::span(scratch).subspan(1));
  EXPECT_EQ(tooSmall.Save(source.pictures).saved, 0U);
  EXPECT_EQ(source.pictures.Pending(), 2U);
  const auto sum = core::Crc32(source.Picture(1));
  ASSERT_TRUE(source.WorkWaiting());
  source.Step();
  EXPECT_EQ(source.saved, 2U);
  EXPECT_FALSE(source.WorkWaiting());
  EXPECT_EQ(storage.OpenCount(), 0);
  source.GiveBackMemory();
  const auto opens = storage.opens;
  ASSERT_NO_FATAL_FAILURE(place("A"));
  EXPECT_EQ(storage.opens, opens);
  ASSERT_NO_FATAL_FAILURE(place("ABC"));
  EXPECT_EQ(source.pictures.Reused(), 1U);
  EXPECT_EQ(source.loaded.hits, 2U);
  EXPECT_EQ(source.loaded.reads, 4U);
  EXPECT_EQ(source.loaded.groups, 1U);
  EXPECT_EQ(source.loaded.readBytes, 4 * bn::fonts::CardGlyphs::kIndex);
  EXPECT_EQ(source.drawn, 3U);
  EXPECT_EQ(source.pictures.Pending(), 0U);
  scratch.fill(0);
  EXPECT_EQ(core::Crc32(source.Picture(1)), sum);
  const auto warm = storage.opens;
  ASSERT_NO_FATAL_FAILURE(place("ABC"));
  EXPECT_EQ(source.pictures.Reused(), 3U);
  EXPECT_EQ(storage.opens, warm);
  using Card = bn::fonts::CardGlyphs;
  source.reads = Card::Reads::kJoined;
  source.GiveBackMemory();
  ASSERT_NO_FATAL_FAILURE(place("ABC"));
  EXPECT_EQ(source.loaded.hits, 2U);
  EXPECT_EQ(source.loaded.reads, 3U);
  EXPECT_EQ(source.loaded.joined, 1U);
  EXPECT_EQ(source.loaded.unusedBytes, 0U);
  EXPECT_EQ(source.loaded.readBytes, 4 * Card::kIndex);
  EXPECT_EQ(core::Crc32(source.Picture(1)), sum);
  // Save D in its own group. The index now refers to B and C in an older group.
  ASSERT_NO_FATAL_FAILURE(place("D"));
  ASSERT_EQ(card.Save(source.pictures).saved, 1U);
  source.GiveBackMemory();
  ASSERT_NO_FATAL_FAILURE(place("BCD"));
  EXPECT_EQ(source.loaded.hits, 3U);
  EXPECT_EQ(source.loaded.reads, 4U);
  EXPECT_EQ(source.loaded.groups, 2U);
  EXPECT_EQ(source.loaded.joined, 1U);
  EXPECT_EQ(source.loaded.unusedBytes, 0U);
  EXPECT_EQ(core::Crc32(source.Picture(0)), sum);

  Card::IndexCache index;
  index.Configure(48);
  Card cached(storage, "/glyphs", scratch, Card::kDefaultLimit, &index);
  source.card = &cached;
  source.GiveBackMemory();
  ASSERT_NO_FATAL_FAILURE(place("BC"));
  EXPECT_EQ(source.loaded.hits, 2U);
  EXPECT_EQ(source.loaded.unusedBytes, Card::kIndex);
  scratch.fill(0);
  source.GiveBackMemory();
  ASSERT_NO_FATAL_FAILURE(place("BCD"));
  EXPECT_EQ(source.loaded.hits, 3U);
  EXPECT_EQ(source.loaded.joined, 0U);
  EXPECT_EQ(source.loaded.cached, 2U);
  EXPECT_EQ(source.loaded.reads, 3U);
  source.card = &card;

  // The index can be correct while a glyph's data is damaged, so each has its
  // own checksum.
  const auto valid = storage.Contents("/glyphs");
  ASSERT_EQ(valid.size(), Card::kFirst + 4 * Card::kIndex);
  // The directory's hint of the group's length extends past the end of the
  // file. CardGlyphs must then use the pointers in the index.
  auto stale = valid;
  for (std::size_t at = Card::kIndex; at < Card::kFirst; at += Card::kIndex) {
    const auto dir = std::span(stale).subspan(at, Card::kIndex);
    if (core::LoadLe16(dir, 16) != 0) {
      dir[12] |= 7U;
      core::StoreLe32(dir, dir.size() - 4, core::Crc32(dir.first(dir.size() - 4)));
    }
  }
  storage.Put("/glyphs", stale);
  source.GiveBackMemory();
  ASSERT_NO_FATAL_FAILURE(place("BCD"));
  EXPECT_EQ(source.loaded.joined, 0U);
  EXPECT_EQ(source.loaded.hits, 3U);

  for (const auto offset : {2U, 3U}) {
    auto copy = valid;
    copy[Card::kFirst + offset * Card::kIndex + 24] ^= 1U;
    storage.Put("/glyphs", copy);
    source.GiveBackMemory();
    ASSERT_NO_FATAL_FAILURE(place("BCD"));
    EXPECT_EQ(source.loaded.joined, 1U);
    EXPECT_EQ(source.loaded.hits, offset == 2 ? 0U : 2U);
    EXPECT_EQ(core::Crc32(source.Picture(0)), sum);
  }
  EXPECT_EQ(flash.Erases(), 0U);
}

TEST(FontReader, TreatsStaleInterruptedAndUnavailableCardGlyphsAsMisses) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  core::MemoryByteMap map(pack, 65536, 10);
  draw::GlyphStore store;
  test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), core::StorageStatus::kOk);
  using Card = bn::fonts::CardGlyphs;
  std::array<std::uint8_t, Card::kScratch> scratch{};
  Card card(storage, "/glyphs", scratch);
  BookRuns source(map, store, library);
  source.card = &card;
  source.reads = Card::Reads::kJoined;
  const auto place = [&](char c) {
    source.Clear();
    const auto face = source.runs.ForRun({{draw::FaceRole::kSerif}}, 31, "AB");
    draw::Glyph letter;
    ASSERT_TRUE(face.Find(static_cast<unsigned char>(c), letter));
    Placed item{};
    item.kind = Placed::Kind::kStored;
    item.picture = source.Handle(letter).value_or(UINT32_MAX);
    const draw::FontImage unused;
    source.Resolve(unused, {&item, 1});
    ASSERT_FALSE(source.Picture(0).empty());
  };
  ASSERT_NO_FATAL_FAILURE(place('A'));
  const auto expected = core::Crc32(source.Picture(0));
  source.Clear();
  EXPECT_FALSE(source.WorkWaiting());
  EXPECT_EQ(card.Save(source.pictures).saved, 0U);
  ASSERT_NO_FATAL_FAILURE(place('A'));
  ASSERT_EQ(card.Save(source.pictures).saved, 1U);
  const auto valid = storage.Contents("/glyphs");
  constexpr auto kGroupAt = Card::kFirst + Card::kIndex;
  ASSERT_EQ(valid.size(), kGroupAt + Card::kIndex);
  const auto miss = [&] {
    ASSERT_NO_FATAL_FAILURE(place('A'));
    ASSERT_EQ(source.loaded.hits, 0U);
    EXPECT_EQ(source.pictures.Totals().drawn, 1U);
    EXPECT_EQ(core::Crc32(source.Picture(0)), expected);
  };
  // Each of these groups has a correct checksum, but another version of the
  // rules, or other metrics, glyph numbers, or lengths. It must still match the
  // measured face.
  for (const auto offset : {0U, 4U, 8U, 10U, 11U, 12U, 14U, 16U, 20U, 22U}) {
    auto copy = valid;
    const auto group = std::span(copy).subspan(kGroupAt);
    group[offset] ^= 1U;
    core::StoreLe32(group, group.size() - 4, core::Crc32(group.first(group.size() - 4)));
    storage.Put("/glyphs", copy);
    ASSERT_NO_FATAL_FAILURE(miss());
  }
  for (const auto offset : {std::size_t{0}, Card::kFirst, kGroupAt + 26}) {
    auto copy = valid;
    copy[offset] ^= 1U;
    storage.Put("/glyphs", copy);
    ASSERT_NO_FATAL_FAILURE(miss());
  }
  // The index is valid, but refers to no sectors, or to sectors past the end of
  // the file. The code must reject these without reading the group.
  for (const auto sectors : {0U, 9U}) {
    auto copy = valid;
    const auto index = std::span(copy).subspan(Card::kFirst, Card::kIndex);
    const auto& plan = source.runs.FileFor({})->Plan();
    const auto glyph = plan.FontGlyph(plan.Index('A'));
    const auto at = std::size_t{16} + std::size_t{3} * (glyph % 128);
    ASSERT_EQ(index[at + 2], 1U);
    index[at + 2] = static_cast<std::uint8_t>(sectors);
    core::StoreLe32(index, index.size() - 4, core::Crc32(index.first(index.size() - 4)));
    storage.Put("/glyphs", copy);
    ASSERT_NO_FATAL_FAILURE(miss());
    EXPECT_EQ(source.loaded.groups, 0U);
    EXPECT_EQ(source.loaded.reads, 3U);
  }
  auto truncated = valid;
  truncated.pop_back();
  storage.Put("/glyphs", truncated);
  ASSERT_NO_FATAL_FAILURE(miss());
  ASSERT_EQ(card.Save(source.pictures).saved, 1U);
  ASSERT_NO_FATAL_FAILURE(place('A'));
  EXPECT_EQ(source.loaded.hits, 1U);
  storage.failReads = true;
  ASSERT_NO_FATAL_FAILURE(miss());
  EXPECT_EQ(card.Save(source.pictures).saved, 0U);
  storage.failReads = false;
  storage.failWrites = core::StorageStatus::kNoSpace;
  ASSERT_NO_FATAL_FAILURE(place('B'));
  source.Step();
  EXPECT_TRUE(source.failed);
  EXPECT_FALSE(source.WorkWaiting());
  storage.failWrites = core::StorageStatus::kOk;
  source.failed = false;
  EXPECT_EQ(storage.Contents("/glyphs"), valid);
  storage.TakeOut();
  ASSERT_NO_FATAL_FAILURE(miss());
  EXPECT_EQ(card.Save(source.pictures).saved, 0U);
  storage.PutBack();
  ASSERT_EQ(storage.Start(), core::StorageStatus::kOk);
  // Cut the power at the write of the group and the index, of the directory,
  // and of the header, and at the sync.
  storage.unsynced = test::FakeStorage::Unsynced::kKept;
  storage.tornBytes = 24;
  storage.tornSpoilsSectors = true;
  for (int cut = 0; cut < 4; ++cut) {
    storage.Put("/glyphs", valid);
    ASSERT_NO_FATAL_FAILURE(place('B'));
    const auto before = core::Crc32(source.Picture(0));
    storage.changesUntilPowerOff = cut;
    ASSERT_EQ(card.Save(source.pictures).saved, 0U);
    EXPECT_FALSE(storage.powered);
    storage.PowerOn();
    ASSERT_EQ(storage.Start(), core::StorageStatus::kOk);
    ASSERT_NO_FATAL_FAILURE(place('B'));
    EXPECT_EQ(core::Crc32(source.Picture(0)), before);
    EXPECT_EQ(storage.OpenCount(), 0);
  }
  // Extend the file to the default limit, with A still in the first group. B is
  // in the same range as A, but has no entry, so a search must not scan the
  // unused bytes.
  {
    auto full = valid;
    full.resize(Card::kDefaultLimit);
    const auto header = std::span(full).first(Card::kIndex);
    constexpr auto kEnd = static_cast<std::uint16_t>(Card::kDefaultLimit / Card::kIndex);
    core::StoreLe16(header, 6, kEnd);
    core::StoreLe16(header, 8, kEnd);
    core::StoreLe32(header, header.size() - 4, core::Crc32(header.first(header.size() - 4)));
    storage.Put("/glyphs", full);
    ASSERT_NO_FATAL_FAILURE(place('A'));
    EXPECT_EQ(source.loaded.hits, 1U);
    EXPECT_EQ(source.loaded.groups, 1U);
    ASSERT_NO_FATAL_FAILURE(place('B'));
    EXPECT_EQ(source.loaded.reads, 3U);
    EXPECT_EQ(source.loaded.groups, 0U);
    EXPECT_EQ(source.loaded.readBytes, 3 * Card::kIndex);
    EXPECT_EQ(card.Save(source.pictures).saved, 1U);
    EXPECT_EQ(storage.Contents("/glyphs").size(), Card::kDefaultLimit);
    ASSERT_NO_FATAL_FAILURE(place('B'));
    EXPECT_EQ(source.loaded.hits, 1U);
    ASSERT_NO_FATAL_FAILURE(miss());
  }
  // Fill files of two sizes with groups that have only B. A search for the
  // missing glyph needs only three reads, even after the file wraps around.
  for (const auto groups : {8U, 256U}) {
    const auto limit = Card::kFirst + Card::kIndex * 2 * groups;
    Card bounded(storage, "/glyphs", scratch, limit);
    storage.Put("/glyphs", {});
    source.card = nullptr;
    for (std::size_t i = 0; i <= groups; ++i) {
      ASSERT_NO_FATAL_FAILURE(place(i == 0 ? 'A' : 'B'));
      ASSERT_EQ(bounded.Save(source.pictures).saved, 1U);
      ASSERT_LE(storage.Contents("/glyphs").size(), limit);
    }
    ASSERT_EQ(storage.Contents("/glyphs").size(), limit);
    source.card = &bounded;
    ASSERT_NO_FATAL_FAILURE(miss());
    EXPECT_EQ(source.loaded.groups, 0U);
    EXPECT_EQ(source.loaded.reads, 3U);
    EXPECT_EQ(source.loaded.readBytes, 3 * Card::kIndex);
    ASSERT_NO_FATAL_FAILURE(place('B'));
    EXPECT_EQ(source.loaded.hits, 1U);
    EXPECT_EQ(source.loaded.groups, 1U);
    EXPECT_EQ(source.loaded.reads, 4U);
    Card::IndexCache index;
    index.Configure(bn::fonts::FontBudget::ForPsram(8388608).CardIndexPages());
    ASSERT_EQ(index.Capacity(), 48U);
    Card cached(storage, "/glyphs", scratch, limit, &index);
    source.card = &cached;
    ASSERT_NO_FATAL_FAILURE(place('B'));
    EXPECT_EQ(source.loaded.cached, 0U);
    ASSERT_NO_FATAL_FAILURE(place('B'));
    EXPECT_EQ(source.loaded.cached, 2U);
    EXPECT_EQ(source.loaded.reads, 2U);
    EXPECT_EQ(source.loaded.hits, 1U);
    ASSERT_NO_FATAL_FAILURE(miss());
    EXPECT_EQ(source.loaded.reads, 1U);
    EXPECT_EQ(cached.Save(source.pictures).saved, 1U);
    ASSERT_NO_FATAL_FAILURE(place('A'));
    EXPECT_EQ(source.loaded.hits, 1U);
    EXPECT_EQ(source.loaded.cached, 0U);
    index.Configure(bn::fonts::FontBudget::ForPsram(0).CardIndexPages());
    EXPECT_EQ(index.Capacity(), 0U);
    source.card = nullptr;
  }
}

// Tests the directory without filling the file. Saves one visible glyph from
// each range, and then requests all of them again without saving.
void SparseCardCoverage(bn::fonts::CardGlyphs::Growth growth) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  core::MemoryByteMap map(pack, 65536, 10);
  test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), core::StorageStatus::kOk);
  using Card = bn::fonts::CardGlyphs;
  std::array<std::uint8_t, Card::kScratch> scratch{};
  Card card(storage, "/glyphs", scratch);
  draw::GlyphStore closed;
  bn::fonts::PageGlyphs page;
  std::array<std::uint8_t, bn::fonts::PageGlyphs::kBytes> buffer{};
  page.Bind(buffer);
  bn::fonts::RuntimeFace::Work work;
  bn::fonts::GlyphWork glyph;
  bn::fonts::Picture picture;
  unsigned ranges = 0;
  unsigned hits = 0;
  unsigned splits = 0;
  unsigned reads = 0;
  unsigned readBytes = 0;
  unsigned written = 0;
  std::size_t reachable = 0;
  for (const bool saving : {true, false}) {
    for (const auto role : {draw::FaceRole::kSerif, draw::FaceRole::kSans, draw::FaceRole::kMono}) {
      draw::BuiltinFace file;
      ASSERT_TRUE(file.Open(map, role));
      const auto& plan = file.Plan();
      FT_Face face = nullptr;
      ASSERT_EQ(FT_New_Memory_Face(library, plan.Font().data(), static_cast<FT_Long>(plan.Font().size()), 0, &face), 0);
      const std::unique_ptr<FT_FaceRec_, decltype(&FT_Done_Face)> done(face, FT_Done_Face);
      for (std::uint16_t size = 22; size <= 38; ++size) {
        ASSERT_EQ(FT_Set_Pixel_Sizes(face, 0, size), 0);
        std::uint32_t next = 1;
        for (std::uint32_t id = 1; id < static_cast<std::uint32_t>(face->num_glyphs); ++id) {
          if (id < next ||
              bn::fonts::MeasureGlyph(face, id, true, picture, glyph, nullptr, plan.LightHint(id)) !=
                  bn::fonts::DrawStatus::kDrawn ||
              picture.width == 0 || picture.height == 0) {
            continue;
          }
          const draw::Glyph measured{.advance = picture.advance,
                                     .width = picture.width,
                                     .height = picture.height,
                                     .left = picture.left,
                                     .top = picture.top,
                                     .picture = {},
                                     .leftMoved = picture.leftMoved,
                                     .rightMoved = picture.rightMoved};
          page.Clear();
          ASSERT_EQ(page.Keep(role, plan.Checksum(), size, id, measured), 0U);
          page.Begin();
          ASSERT_TRUE(page.Request(0));
          page.Find(closed);
          if (saving) {
            ASSERT_TRUE(page.Draw(face, {{role}}, plan, closed, work));
            const auto result = card.Save(page, growth);
            ASSERT_EQ(result.saved, 1U);
            EXPECT_LE(result.splits, 1U);
            EXPECT_LE(result.reads, 2U);
            splits += result.splits;
            written += result.written;
            ++ranges;
          } else {
            const auto result = card.Load(page, Card::Reads::kJoined);
            EXPECT_EQ(result.joined, 0U);
            reads += result.reads;
            readBytes += result.readBytes;
            if (result.hits != 0) {
              EXPECT_EQ(result.reads, 4U);
              ++hits;
              // Leave out the header and the directory, which all ranges share.
              reachable += result.readBytes - 2 * Card::kIndex;
            } else {
              EXPECT_LE(result.reads, 3U);
              EXPECT_EQ(result.groups, 0U);
            }
          }
          next = (id / 128 + 1) * 128;
        }
      }
    }
  }
  const auto bytes = storage.Contents("/glyphs").size();
  EXPECT_LT(bytes, Card::kDefaultLimit);
  EXPECT_GT(ranges, 656U);
  const bool fixed = growth == Card::Growth::kFixed;
  EXPECT_EQ(hits, fixed ? 656U : ranges);
  EXPECT_EQ(splits == 0, fixed);
  EXPECT_EQ(bytes, Card::kFirst + (2 * ranges + splits) * Card::kIndex);
  const std::string prefix = fixed ? "fixed_" : "growing_";
  testing::Test::RecordProperty(prefix + "ranges", ranges);
  testing::Test::RecordProperty(prefix + "reachable_ranges", hits);
  testing::Test::RecordProperty(prefix + "reachable_bytes", reachable);
  testing::Test::RecordProperty(prefix + "file_bytes", bytes);
  testing::Test::RecordProperty(prefix + "splits", splits);
  testing::Test::RecordProperty(prefix + "reads", reads);
  testing::Test::RecordProperty(prefix + "read_bytes", readBytes);
  testing::Test::RecordProperty(prefix + "written", written);
}

TEST(FontReader, MeasuresSparseCardCoverageAcrossBuiltinSizes) {
  using Growth = bn::fonts::CardGlyphs::Growth;
  ASSERT_NO_FATAL_FAILURE(SparseCardCoverage(Growth::kFixed));
  ASSERT_NO_FATAL_FAILURE(SparseCardCoverage(Growth::kWhenFull));
}

TEST(FontReader, KeepsProseReadsAndWritesUnchangedUntilADirectorySectorFills) {
  using Card = bn::fonts::CardGlyphs;
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  core::MemoryByteMap map(pack, 65536, 10);
  draw::GlyphStore closed;
  constexpr std::string_view kText =
      "At the end of the lane, a small wooden gate stood open. The river was just visible beyond the trees.";
  std::vector<std::uint8_t> control;
  unsigned controlReads = 0;
  unsigned controlBytes = 0;
  unsigned controlWritten = 0;
  for (const auto growth : {Card::Growth::kFixed, Card::Growth::kWhenFull, Card::Growth::kOnCollision}) {
    test::FakeStorage storage;
    ASSERT_EQ(storage.Start(), core::StorageStatus::kOk);
    std::array<std::uint8_t, Card::kScratch> scratch{};
    Card card(storage, "/glyphs", scratch);
    BookRuns source(map, closed, library);
    source.card = &card;
    source.reads = Card::Reads::kJoined;
    unsigned reads = 0;
    unsigned readBytes = 0;
    unsigned written = 0;
    unsigned splits = 0;
    std::vector<std::uint32_t> pictures;
    for (const bool warm : {false, true}) {
      std::size_t index = 0;
      for (std::uint16_t size = 22; size <= 38; ++size) {
        source.Clear();
        const auto face = source.runs.ForRun({{draw::FaceRole::kSerif}}, size, kText);
        ASSERT_TRUE(face.Valid());
        std::vector<Placed> page;
        for (const auto c : kText) {
          draw::Glyph glyph;
          ASSERT_TRUE(face.Find(static_cast<unsigned char>(c), glyph));
          if (glyph.width == 0) {
            continue;
          }
          Placed item{};
          item.kind = Placed::Kind::kStored;
          item.picture = source.Handle(glyph).value_or(UINT32_MAX);
          page.push_back(item);
        }
        const draw::FontImage unused;
        ASSERT_NO_FATAL_FAILURE(source.Resolve(unused, page));
        reads += source.loaded.reads;
        readBytes += source.loaded.readBytes;
        ASSERT_GT(source.pictures.Count(), 0U);
        if (warm) {
          EXPECT_EQ(source.loaded.hits, source.pictures.Count());
          EXPECT_EQ(source.pictures.Pending(), 0U);
        }
        for (std::size_t i = 0; i < source.pictures.Count(); ++i) {
          const auto sum = core::Crc32(source.Picture(static_cast<std::uint32_t>(i)));
          if (warm) {
            ASSERT_LT(index, pictures.size());
            EXPECT_EQ(sum, pictures[index++]);
          } else {
            pictures.push_back(sum);
          }
        }
        while (source.pictures.Pending() != 0) {
          const auto result = card.Save(source.pictures, growth);
          ASSERT_GT(result.saved, 0U);
          splits += result.splits;
          written += result.written;
        }
      }
      if (warm) {
        EXPECT_EQ(index, pictures.size());
      }
    }
    const auto bytes = storage.Contents("/glyphs");
    if (growth == Card::Growth::kFixed) {
      control = bytes;
      controlReads = reads;
      controlBytes = readBytes;
      controlWritten = written;
    } else if (growth == Card::Growth::kWhenFull) {
      EXPECT_EQ(splits, 0U);
      EXPECT_EQ(bytes, control);
      EXPECT_EQ(reads, controlReads);
      EXPECT_EQ(readBytes, controlBytes);
      EXPECT_EQ(written, controlWritten);
      RecordProperty("pictures", pictures.size());
      RecordProperty("load_reads", reads);
      RecordProperty("load_bytes", readBytes);
      RecordProperty("written", written);
    } else {
      EXPECT_GT(splits, 0U);
      EXPECT_EQ(bytes.size(), control.size() + splits * Card::kIndex);
    }
  }
}

TEST(FontReader, ProtectsSplitDirectorySectorsOnWrapAndRejectsInterruptedGrowth) {
  using Card = bn::fonts::CardGlyphs;
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  core::MemoryByteMap map(pack, 65536, 10);
  draw::GlyphStore closed;
  test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), core::StorageStatus::kOk);
  std::array<std::uint8_t, Card::kScratch> scratch{};
  Card card(storage, "/glyphs", scratch);
  BookRuns source(map, closed, library);
  const auto place = [&](std::uint16_t size) {
    source.Clear();
    const auto face = source.runs.ForRun({{draw::FaceRole::kSerif}}, size, "A");
    draw::Glyph glyph;
    ASSERT_TRUE(face.Find('A', glyph));
    Placed item{};
    item.kind = Placed::Kind::kStored;
    item.picture = source.Handle(glyph).value_or(UINT32_MAX);
    const draw::FontImage unused;
    source.Resolve(unused, {&item, 1});
    ASSERT_FALSE(source.Picture(0).empty());
  };

  std::vector<std::uint8_t> before;
  std::vector<std::size_t> added;
  std::uint16_t first = 0;
  std::uint32_t expected = 0;
  for (std::uint16_t size = 22; size <= 38; ++size) {
    ASSERT_NO_FATAL_FAILURE(place(size));
    const auto result = card.Save(source.pictures, Card::Growth::kOnCollision);
    ASSERT_EQ(result.saved, 1U);
    if (result.splits != 0) {
      added.push_back(storage.Contents("/glyphs").size() - Card::kIndex);
      if (first == 0) {
        first = size;
        expected = core::Crc32(source.Picture(0));
      }
    }
    if (first == 0) {
      before = storage.Contents("/glyphs");
    }
  }
  ASSERT_GT(added.size(), 1U);
  const auto full = storage.Contents("/glyphs");
  Card bounded(storage, "/glyphs", scratch, full.size());
  // Write all ranges again, twice. No index or group may overwrite an added
  // directory sector, including the last.
  for (int pass = 0; pass < 2; ++pass) {
    for (std::uint16_t size = 22; size <= 38; ++size) {
      ASSERT_NO_FATAL_FAILURE(place(size));
      storage.written.clear();
      ASSERT_EQ(bounded.Save(source.pictures).saved, 1U);
      ASSERT_FALSE(storage.written.empty());
      const auto& pair = storage.written.front();
      for (const auto offset : added) {
        EXPECT_TRUE(offset < pair.offset || offset >= pair.offset + pair.size);
      }
    }
  }
  EXPECT_EQ(storage.Contents("/glyphs").size(), full.size());
  source.card = &bounded;
  for (std::uint16_t size = 22; size <= 38; ++size) {
    ASSERT_NO_FATAL_FAILURE(place(size));
    EXPECT_EQ(source.loaded.hits, 1U);
    EXPECT_LE(source.loaded.reads, 4U);
  }

  // The header has a correct checksum, but an invalid bucket number, or a
  // directory sector outside the file.
  for (const auto offset : {10U, 16U, 144U}) {
    auto bad = full;
    const auto header = std::span(bad).first(Card::kIndex);
    core::StoreLe16(header, offset, UINT16_MAX);
    core::StoreLe32(header, Card::kIndex - 4, core::Crc32(header.first(Card::kIndex - 4)));
    storage.Put("/glyphs", bad);
    ASSERT_NO_FATAL_FAILURE(place(first));
    EXPECT_EQ(source.loaded.reads, 1U);
    EXPECT_EQ(source.loaded.hits, 0U);
    EXPECT_EQ(core::Crc32(source.Picture(0)), expected);
  }

  // Cut the power at the write of the index and the group, the added directory
  // sector, the old one, and the header, and at the sync.
  storage.unsynced = test::FakeStorage::Unsynced::kKept;
  storage.tornBytes = 24;
  storage.tornSpoilsSectors = true;
  for (int cut = 0; cut < 5; ++cut) {
    storage.Put("/glyphs", before);
    ASSERT_NO_FATAL_FAILURE(place(first));
    storage.changesUntilPowerOff = cut;
    EXPECT_EQ(card.Save(source.pictures, Card::Growth::kOnCollision).saved, 0U);
    ASSERT_FALSE(storage.powered);
    storage.PowerOn();
    ASSERT_EQ(storage.Start(), core::StorageStatus::kOk);
    ASSERT_NO_FATAL_FAILURE(place(first));
    EXPECT_EQ(core::Crc32(source.Picture(0)), expected);
    EXPECT_EQ(storage.OpenCount(), 0);
  }
}

TEST(FontReader, EvictsRetiredInkWithoutMovingHandlesOrKeepingFlashViews) {
  std::array<std::uint8_t, 32768> storage{};
  storage.fill(0xFF);
  core::MemoryNorFlash flash(storage);
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
  using Page = bn::fonts::PageGlyphs;
  std::array<std::uint8_t, Page::kBytes> buffer{};
  Page page;
  page.Bind(buffer, Page::Retention::kAcrossPages);
  constexpr auto kRole = draw::FaceRole::kSerif;
  draw::Glyph measured;
  measured.width = 128;
  measured.height = 96;
  const auto keep = [&](std::uint32_t glyph) { return page.Keep(kRole, 7, 31, glyph, measured); };
  // The page has room for only two of these bitmaps.
  std::array<std::uint8_t, draw::PictureBytes(128, 96)> ink{};
  const draw::StoredGlyph record{.width = 128, .height = 96, .picture = ink};
  for (std::uint8_t glyph = 1; glyph <= 3; ++glyph) {
    ink.fill(glyph);
    const draw::GlyphKey key{.font = 7, .glyph = glyph, .size = 31, .rules = bn::fonts::kGlyphRules};
    ASSERT_EQ(store.Put(key, record.Head(), ink), draw::GlyphStoreStatus::kOk);
  }
  const auto resolve = [&] {
    page.Begin();
    for (std::uint32_t i = 0; i < page.Count(); ++i) {
      ASSERT_TRUE(page.Request(i));
    }
    page.Find(store);
    ASSERT_FALSE(page.NeedsDraw({{kRole}}));
    page.Retain();
  };
  ASSERT_EQ(keep(1), 0U);
  ASSERT_EQ(keep(2), 1U);
  ASSERT_NO_FATAL_FAILURE(resolve());
  ASSERT_EQ(page.RamCount(), 2U);
  const auto* pinned = page.PictureAt(1).data();
  page.Clear();
  page.Clear();
  EXPECT_TRUE(page.PictureAt(0).empty());
  // The eviction must not move the second bitmap.
  ASSERT_EQ(keep(3), 0U);
  ASSERT_EQ(keep(2), 1U);
  ASSERT_NO_FATAL_FAILURE(resolve());
  EXPECT_EQ(page.Reused(), 1U);
  EXPECT_EQ(page.Resident(), 2U);
  EXPECT_EQ(page.PictureAt(1).data(), pinned);
  EXPECT_EQ(page.RamBytes(), 2 * ink.size());
  ink.fill(2);
  EXPECT_TRUE(std::ranges::equal(page.PictureAt(1), ink));
  ink.fill(3);
  EXPECT_TRUE(std::ranges::equal(page.PictureAt(0), ink));
  // The page uses both kept bitmaps, so the third stays in the mapped flash.
  ASSERT_EQ(keep(1), 2U);
  ASSERT_NO_FATAL_FAILURE(resolve());
  EXPECT_EQ(page.RamCount(), 2U);
  ink.fill(1);
  EXPECT_TRUE(std::ranges::equal(page.PictureAt(2), ink));
  page.Clear();
  ErasePictures(store);
  ASSERT_EQ(page.Resident(), 2U);
  ASSERT_EQ(keep(2), 0U);
  ink.fill(2);
  EXPECT_TRUE(std::ranges::equal(page.PictureAt(0), ink));
  ASSERT_EQ(keep(1), 1U);
  EXPECT_TRUE(page.PictureAt(1).empty());
  // Clear a page that is only partly placed. Another font file, size, role, or
  // advance width must not match the kept bitmap, even with the same glyph
  // number.
  page.Clear();
  EXPECT_EQ(page.Keep(kRole, 8, 31, 2, measured), 0U);
  EXPECT_EQ(page.Keep(kRole, 7, 32, 2, measured), 1U);
  EXPECT_EQ(page.Keep(draw::FaceRole::kSans, 7, 31, 2, measured), 2U);
  ++measured.advance;
  EXPECT_EQ(keep(2), 3U);
  EXPECT_EQ(page.RamCount(), 0U);
  page.Bind(buffer, Page::Retention::kAcrossPages);
  EXPECT_EQ(page.Resident(), 0U);
  EXPECT_EQ(page.RamBytes(), 0U);
}

TEST(FontReader, ReclaimsRetiredHandlesBeforeRejectingANewPage) {
  std::array<std::uint8_t, 32768> storage{};
  storage.fill(0xFF);
  core::MemoryNorFlash flash(storage);
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
  using Page = bn::fonts::PageGlyphs;
  std::array<std::uint8_t, Page::kBytes> buffer{};
  Page page;
  page.Bind(buffer, Page::Retention::kAcrossPages);
  constexpr auto kRole = draw::FaceRole::kSerif;
  draw::Glyph measured;
  measured.width = measured.height = 1;
  const auto keep = [&](std::uint32_t glyph) { return page.Keep(kRole, 7, 31, glyph, measured); };
  const std::array<std::uint8_t, 1> dot{0xC0};
  const draw::StoredGlyph record{.width = 1, .height = 1, .picture = dot};
  page.Begin();
  for (std::uint32_t i = 0; i < Page::kCapacity; ++i) {
    const draw::GlyphKey key{.font = 7, .glyph = i + 1, .size = 31, .rules = bn::fonts::kGlyphRules};
    ASSERT_EQ(store.Put(key, record.Head(), dot), draw::GlyphStoreStatus::kOk);
    ASSERT_EQ(keep(i + 1), i);
    ASSERT_TRUE(page.Request(i));
  }
  page.Find(store);
  ASSERT_FALSE(page.NeedsDraw({{kRole}}));
  page.Retain();
  page.Clear();
  ASSERT_EQ(page.Resident(), Page::kCapacity);
  EXPECT_EQ(keep(Page::kCapacity), 0U);
  for (std::uint32_t i = 1; i < Page::kCapacity; ++i) {
    EXPECT_EQ(keep(i + 1000), i);
  }
  EXPECT_EQ(keep(1), UINT32_MAX);
  constexpr auto kExtra = bn::fonts::FontBudget{}.residents - Page::kCapacity;
  EXPECT_EQ(page.RamBytes(), 1U + kExtra);
  EXPECT_TRUE(std::ranges::equal(page.PictureAt(0), dot));
}

TEST(FontReader, BoundsThePictureAndMetricBudgetsByHeapPsram) {
  using bn::fonts::FontBudget;
  constexpr std::size_t kMiB = 1048576;
  EXPECT_EQ(FontBudget::ForPsram(2 * kMiB - 1).pictureBytes, 12288U);
  EXPECT_EQ(FontBudget::ForPsram(2 * kMiB).pictureBytes, kMiB / 4);
  EXPECT_EQ(FontBudget::ForPsram(4 * kMiB).pictureBytes, kMiB / 2);
  EXPECT_EQ(FontBudget::ForPsram(8 * kMiB).pictureBytes, kMiB);
  EXPECT_EQ(FontBudget::ForPsram(16 * kMiB).pictureBytes, 2 * kMiB);
  EXPECT_EQ(FontBudget::ForPsram(SIZE_MAX).metricSlots, 32U);
  using Page = bn::fonts::PageGlyphs;
  Page page;
  for (const auto mib : {0U, 2U, 4U, 8U, 16U}) {
    const auto budget = FontBudget::ForPsram(mib * kMiB);
    std::vector<std::uint8_t> buffer(budget.pictureBytes);
    page.Bind(buffer, Page::Retention::kAcrossPages, budget);
    EXPECT_TRUE(page.Bound());
    page.Bind(std::span(buffer).subspan(1), Page::Retention::kAcrossPages, budget);
    EXPECT_FALSE(page.Bound());
  }
}

TEST(FontReader, PinsOnePageWhileEvictingFromThousandsOfResidents) {
  constexpr auto kBudget = bn::fonts::FontBudget::ForPsram(8388608);
  std::vector<std::uint8_t> bytes(1048576, 0xFF);
  core::MemoryNorFlash flash(bytes);
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
  using Page = bn::fonts::PageGlyphs;
  std::vector<std::uint8_t> buffer(kBudget.pictureBytes);
  Page page;
  page.Bind(buffer, Page::Retention::kAcrossPages, kBudget);
  constexpr auto kRole = draw::FaceRole::kSerif;
  draw::Glyph measured;
  measured.width = measured.height = 1;
  const auto keep = [&](std::uint32_t id) { return page.Keep(kRole, 7, 31, id, measured); };
  const std::array<std::uint8_t, 1> dot{0xC0};
  const draw::StoredGlyph record{.width = 1, .height = 1, .picture = dot};
  for (std::uint32_t base = 0; base < kBudget.residents; base += kBudget.pageHandles) {
    page.Begin();
    for (std::uint32_t i = 0; i < kBudget.pageHandles; ++i) {
      const auto id = base + i + 1;
      const draw::GlyphKey key{.font = 7, .glyph = id, .size = 31, .rules = bn::fonts::kGlyphRules};
      const auto status = store.Put(key, record.Head(), dot);
      ASSERT_TRUE(status == draw::GlyphStoreStatus::kOk || status == draw::GlyphStoreStatus::kAside);
      ASSERT_EQ(keep(id), i);
      ASSERT_TRUE(page.Request(i));
    }
    EXPECT_EQ(keep(base + 1), 0U);
    EXPECT_EQ(keep(base + kBudget.pageHandles + 1), UINT32_MAX);
    page.Find(store);
    ASSERT_FALSE(page.NeedsDraw({{kRole}}));
    page.Retain();
    ASSERT_EQ(page.RamCount(), kBudget.pageHandles);
    page.Clear();
  }
  ASSERT_EQ(page.Resident(), 4096U);
  ASSERT_EQ(keep(1), 0U);
  const auto* first = page.PictureAt(0).data();
  ASSERT_NE(first, nullptr);
  ASSERT_EQ(keep(4097), 1U);
  ASSERT_EQ(keep(3), 2U);
  EXPECT_TRUE(std::ranges::equal(page.PictureAt(2), dot));
  ASSERT_EQ(keep(2), 3U);
  EXPECT_TRUE(page.PictureAt(3).empty());
  EXPECT_EQ(page.PictureAt(0).data(), first);
  EXPECT_EQ(page.Resident(), 4096U);
  page.Clear();
  EXPECT_EQ(page.Resident(), 4094U);
}

void OpenRuntimeBook(Fixture& trial, BookRuns& source, const std::vector<std::uint8_t>& pack,
                     const std::vector<std::uint8_t>& book, draw::FaceRole kind, std::uint16_t size) {
  trial.image.assign(pack.begin(), pack.begin() + draw::BuiltinFace::kImageLimit);
  trial.display.Resize({.width = 480, .height = 800});
  trial.margin = reader::kBookMargin;
  trial.storage.Put(Fixture::EpubOf("book"), book);
  const auto made = core::MakeDirectories(trial.storage, reader::kReaderFolder);
  ASSERT_TRUE(made == core::StorageStatus::kOk || made == core::StorageStatus::kExists);
  reader::ReaderSettings settings;
  settings.kind = kind;
  settings.bodySize = {size, trial.pixelsPerInch};
  reader::SettingsFile file(trial.storage);
  ASSERT_EQ(file.Write(reader::kSettingsPath, settings), core::SlotStatus::kOk);
  trial.runFaces = &source.runs;
  trial.runPictureBytes = source.runs.PageBytes();
  trial.Start();
  source.viewer = trial.viewer;
  trial.switcher->UseGlyphSource(source);
  trial.Settle();
  ASSERT_EQ(trial.viewer->Size(), size);
}

std::vector<Placed> RuntimeInk(const Fixture& trial, const BookRuns& source) {
  std::vector<Placed> result;
  for (auto g : trial.viewer->Glyphs()) {
    if (g.kind == Placed::Kind::kStored) {
      const auto ink = source.Picture(g.picture);
      EXPECT_EQ(ink.size(), draw::PictureBytes(g.width, g.height));
      // Handles differ between viewers, so compare the pixels.
      g.picture = core::Crc32(ink);
      result.push_back(g);
    }
  }
  return result;
}

TEST(FontReader, MatchesInstalledFiguresAndSmallCapitalsAcrossStyleChanges) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  core::MemoryByteMap map(pack, 65536, 30);
  draw::GlyphStore store;
  const auto figures = epub::kTextOldstyleFigures;
  const auto small = epub::kTextSmallCaps;
  test::BookChapter chapter;
  test::BookBlock block;
  block.pieces = {test::BookStyle({.bits = figures}),
                  test::BookText("“Office flight.” £0123\uFEFF–456789 "),
                  test::BookStyle({.bits = small | figures}),
                  test::BookText("Office x 123 "),
                  test::BookStyle({}),
                  test::BookText("Office x 123 "),
                  test::BookStyle({.bits = small}),
                  test::BookText("Office x 123")};
  // An invisible joiner or a soft hyphen must not add a glyph, and no ligature
  // can cross one.
  chapter.blocks.push_back(test::BookParagraph("«Café»—‘Ł’… €12\u00A034 f\u2060i f\uFEFFi f\u00ADi"));
  chapter.blocks.push_back(block);
  for (const auto role : {draw::FaceRole::kSerif, draw::FaceRole::kSans}) {
    BookRuns source(map, store, library);
    Fixture control;
    Fixture trial;
    for (auto* fixture : {&control, &trial}) {
      fixture->image.assign(pack.begin(), pack.begin() + draw::BuiltinFace::kImageLimit);
      fixture->display.Resize({.width = 480, .height = 800});
      fixture->margin = reader::kBookMargin;
      ASSERT_NO_FATAL_FAILURE(fixture->Book("forms", {chapter}));
      reader::ReaderSettings settings;
      settings.kind = role;
      settings.bodySize = {30, fixture->pixelsPerInch};
      reader::SettingsFile file(fixture->storage);
      ASSERT_EQ(file.Write(reader::kSettingsPath, settings), core::SlotStatus::kOk);
    }
    control.StartAgain();
    trial.runFaces = &source.runs;
    trial.runPictureBytes = source.runs.PageBytes();
    trial.Start();
    source.viewer = trial.viewer;
    trial.switcher->UseGlyphSource(source);
    trial.Settle();
    ASSERT_NO_FATAL_FAILURE(CompareRuntimePage(control, trial, source));
    EXPECT_FALSE(source.declined);
    EXPECT_GT(source.drawn, 0U);
    EXPECT_EQ(RuntimeInk(trial, source).size(), control.viewer->Glyphs().size());
  }
}

TEST(FontReader, PrefetchesRequestedFormsAndDeclinesOnlyRunsNeedingAnAbsentForm) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  core::MemoryByteMap map(pack, 65536, 30);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  std::array<std::uint8_t, bn::fonts::MetricCache::kWideBytes> bytes{};
  bn::fonts::MetricCache cache(bytes);
  cache.Clear();
  source.metrics = &cache;
  constexpr draw::LetterForms kBoth{.smallCapitals = true, .oldstyleFigures = true};
  constexpr auto kSerif = draw::FaceRole::kSerif;
  source.runs.Prefetch({{kSerif}}, 27, "abcdefghijklmnopqrstuvwxyz ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789", kBoth);
  ASSERT_EQ(source.batches, 1U);
  draw::Glyph glyph;
  ASSERT_TRUE(source.runs.ForRun({{kSerif}}, 27, "ax0", kBoth).Find(draw::kFirstSmallCapital, glyph));
  ASSERT_TRUE(source.runs.ForRun({{kSerif}}, 27, "ax0", kBoth).Find(draw::kFirstOldstyleFigure, glyph));
  EXPECT_EQ(source.opens, 1U);

  // A plan without old-style figures can still supply text that needs none.
  constexpr auto kMono = draw::FaceRole::kMono;
  constexpr draw::LetterForms kFigures{.oldstyleFigures = true};
  source.runs.Prefetch({{kMono}}, 27, "text z9 word", kFigures);
  ASSERT_EQ(source.batches, 2U);
  const auto& plan = source.runs.FileFor({{kMono}})->Plan();
  bn::fonts::GlyphMetrics metrics{};
  const auto cached = [&](char32_t c) {
    return cache.Find(plan.Checksum(), plan.FontGlyph(plan.Index(c)), 27, metrics);
  };
  EXPECT_TRUE(cached(U't'));
  EXPECT_FALSE(cached(U'z'));  // The word has a 9, which has no old-style form, so the whole word is left out.
  EXPECT_TRUE(cached(U'w'));
  ASSERT_TRUE(source.runs.ForRun({{kMono}}, 27, "text", kFigures).Valid());
  ASSERT_TRUE(source.runs.ForRun({{kMono}}, 27, "123").Valid());
  EXPECT_FALSE(source.runs.ForRun({{kMono}}, 27, "123", kFigures).Valid());
  EXPECT_FALSE(source.runs.ForRun({{kMono}}, 27, "text", kBoth).Valid());
  EXPECT_EQ(source.declined, BookRuns::Fallback::kSelection);
  EXPECT_TRUE(source.runs.ForRun({{kMono}}, 27, "text 123").Valid());
}

TEST(FontReader, PaginatesAlternatingAlphabetsLikeOneWideTable) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  core::MemoryByteMap map(pack, 65536, 30);
  core::MemoryNorFlash flash(std::span<std::uint8_t>(pack).subspan(draw::BuiltinFace::kStoreAt));
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
  // The glyphs of both alphabets fit in one face only with more PSRAM. The text
  // also has kerning and ligatures.
  test::BookChapter chapter;
  for (int i = 0; i < 16; ++i) {
    chapter.blocks.push_back(test::BookParagraph("the quick brown fox jumps over the lazy dog. office flight."));
    chapter.blocks.push_back(test::BookParagraph("THE QUICK BROWN FOX JUMPS OVER THE LAZY DOG. AV TO WA."));
  }
  const auto read = [&](std::size_t psram, auto& pages) {
    BookRuns source(map, store, library);
    source.runs.Configure(psram);
    std::array<std::uint8_t, bn::fonts::MetricCache::kWideBytes> bytes{};
    bn::fonts::MetricCache cache(bytes);
    cache.Clear();
    source.metrics = &cache;
    Fixture trial;
    trial.image.assign(pack.begin(), pack.begin() + draw::BuiltinFace::kImageLimit);
    trial.display.Resize({.width = 480, .height = 800});
    trial.margin = reader::kBookMargin;
    trial.pageChrome = true;
    ASSERT_NO_FATAL_FAILURE(trial.Book("letters", {chapter}));
    trial.runFaces = &source.runs;
    trial.runPictureBytes = source.runs.PageBytes();
    trial.Start();
    source.viewer = trial.viewer;
    trial.switcher->UseGlyphSource(source);
    trial.Settle();
    const auto built = source.attempts;
    ASSERT_GT(built, 0U);
    for (;;) {
      ASSERT_TRUE(trial.viewer->HasPage()) << trial.AllLines();
      ASSERT_LT(pages.size(), chapter.blocks.size());
      const auto next = trial.viewer->Next();
      pages.emplace_back(next, RuntimeInk(trial, source));
      ASSERT_FALSE(pages.back().second.empty());
      if (next.block == chapter.blocks.size()) {
        break;
      }
      trial.Go(core::Button::kDown);
      ASSERT_EQ(trial.viewer->First(), next);
    }
    EXPECT_FALSE(source.declined);
    EXPECT_EQ(source.attempts, built);
    EXPECT_EQ(source.attempts, 2U);
    EXPECT_EQ(source.opens, 2U);
    RecordProperty(psram ? "wide_tables" : "small_tables", static_cast<int>(source.attempts));
    RecordProperty(psram ? "wide_opens" : "small_opens", static_cast<int>(source.opens));
  };
  std::vector<std::pair<layout::ChapterPlace, std::vector<Placed>>> wide;
  decltype(wide) small;
  ASSERT_NO_FATAL_FAILURE(read(8388608, wide));
  ASSERT_NO_FATAL_FAILURE(read(0, small));
  RecordProperty("alphabet_pages", static_cast<int>(wide.size()));
  ASSERT_GT(wide.size(), 2U);
  EXPECT_EQ(small, wide);
}

TEST(FontReader, KeepsDensePagesAtTheSmallReaderLimitAcrossTurnsAndResume) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  core::MemoryByteMap map(pack, 65536, 30);
  core::MemoryNorFlash flash(std::span<std::uint8_t>(pack).subspan(draw::BuiltinFace::kStoreAt));
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);

  std::string text;
  for (int i = 0; i < 24; ++i) {
    text += "illiiiiilli illliiiill ";
  }
  std::unique_ptr<BookRuns> source;
  Fixture trial;
  trial.image.assign(pack.begin(), pack.begin() + draw::BuiltinFace::kImageLimit);
  trial.display.Resize({.width = 480, .height = 800});
  trial.margin = reader::kBookMargin;
  trial.pageChrome = true;
  test::BookChapter chapter;
  chapter.blocks.assign(16, test::BookParagraph(text));
  ASSERT_NO_FATAL_FAILURE(trial.Book("dense", {chapter}));
  reader::ReaderSettings settings;
  settings.kind = draw::FaceRole::kSans;
  settings.bodySize = {22, trial.pixelsPerInch};
  reader::SettingsFile file(trial.storage);
  ASSERT_EQ(file.Write(reader::kSettingsPath, settings), core::SlotStatus::kOk);
  const auto boot = [&] {
    trial.Stop();
    source = std::make_unique<BookRuns>(map, store, library);
    source->retention = bn::fonts::PageGlyphs::Retention::kAcrossPages;
    source->preferBody = true;
    trial.runFaces = &source->runs;
    trial.runPictureBytes = source->runs.PageBytes();
    trial.Start();
    source->viewer = trial.viewer;
    trial.switcher->UseGlyphSource(*source);
    trial.Settle();
    ASSERT_TRUE(trial.viewer->HasPage()) << trial.AllLines();
    ASSERT_EQ(trial.viewer->Size(), 22);
  };
  ASSERT_NO_FATAL_FAILURE(boot());
  trial.Go(core::Button::kDown);
  const auto first = trial.viewer->First();
  const auto next = trial.viewer->Next();
  const auto reference = RuntimeInk(trial, *source);
  RecordProperty("dense_glyphs", static_cast<int>(reference.size()));
  ASSERT_GT(reference.size(), 1000U);
  trial.Wait(reader::BookViewer::kSaveAfterUs + 20000);
  trial.placementLimit = bn::fonts::FontBudget::kSmallReaderPlacements;
  ASSERT_NO_FATAL_FAILURE(boot());
  const auto check = [&] {
    EXPECT_EQ(trial.viewer->First(), first);
    EXPECT_EQ(trial.viewer->Next(), next);
    EXPECT_EQ(RuntimeInk(trial, *source), reference);
    EXPECT_EQ(trial.AllLines().find(" glyphs left out"), std::string::npos);
  };
  check();
  trial.Go(core::Button::kUp);
  ASSERT_NE(trial.viewer->First(), first);
  trial.Go(core::Button::kDown);
  check();
  trial.Go(core::Button::kDown);
  ASSERT_EQ(trial.viewer->First(), next);
  trial.Go(core::Button::kUp);
  check();
}

TEST(FontReader, MeasuresAndPaintsLargeCapitalsDirectlyFromTheSelectedFile) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_RUNTIME_PACK);
  core::MemoryByteMap map(pack);
  draw::FontImage image;
  ASSERT_EQ(image.Open(pack), draw::FontStatus::kOk);
  EXPECT_EQ(image.OutlineFaces(), 0U);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  layout::FaceMeasure measure;
  measure.UseRunFaces(source.runs);
  layout::FaceSetting setting(image, measure);
  epub::SegmentBlock block{};
  block.style.size = 1000;
  epub::RunStyle run;
  run.size = 5000;
  for (const auto role : {draw::FaceRole::kSerif, draw::FaceRole::kSans}) {
    ASSERT_TRUE(setting.Choose({.kind = role, .size = 38, .pageWidth = 480, .pageHeight = 800, .spacing = {}}));
    for (const auto* text : {"W", "Q", "É", "Th", "J", "g"}) {
      SCOPED_TRACE(text);
      const bool italic = std::string_view(text) == "J";
      run.bits = italic ? epub::kTextItalic : 0;
      layout::DroppedCapital drop;
      const layout::Capital capital{.letters = text, .run = run};
      ASSERT_TRUE(setting.Dropped(block, capital, drop));
      EXPECT_EQ(drop.file.face.family.kind, role);
      EXPECT_EQ(drop.file.face.style, italic ? draw::kItalic : 0);
      EXPECT_GT(drop.file.pixels, 47);
      EXPECT_EQ(drop.file.count, std::string_view(text) == "Th" ? 2 : 1);
      layout::DroppedMeasures wrapped{};
      setting.MeasureDropped(block, capital, wrapped);
      EXPECT_EQ(wrapped.width, drop.width * layout::FaceMeasure::kUnitsToAPixel);
      EXPECT_EQ(wrapped.lines, drop.lines);
      if (std::string_view(text) == "g") {
        EXPECT_GT(drop.lines, 3);
      }
      const auto letters = std::span(drop.file.letters).first(drop.file.count);
      std::size_t bytes = 0;
      for (const auto& letter : letters) {
        bytes += draw::PictureBytes(letter.ink.width, letter.ink.height);
      }
      ASSERT_GT(bytes, 0U);
      std::vector<std::uint8_t> picture(bytes + 1, 0xa5);
      EXPECT_FALSE(setting.PaintCapital(drop.file, std::span(picture).first(bytes - 1)));
      ASSERT_TRUE(setting.PaintCapital(drop.file, std::span(picture).first(bytes)));
      EXPECT_EQ(picture.back(), 0xa5);
      draw::BuiltinFace file;
      ASSERT_TRUE(file.Open(map, drop.file.face));
      const draw::BuiltinFace::MappedFont mapped(file);
      FT_Face face = nullptr;
      ASSERT_EQ(
          FT_New_Memory_Face(library, mapped.Bytes().data(), static_cast<FT_Long>(mapped.Bytes().size()), 0, &face), 0);
      const std::unique_ptr<FT_FaceRec_, decltype(&FT_Done_Face)> release(face, FT_Done_Face);
      ASSERT_EQ(FT_Set_Pixel_Sizes(face, 0, drop.file.pixels), 0);
      std::size_t offset = 0;
      for (const auto& letter : letters) {
        ASSERT_EQ(FT_Load_Glyph(face, letter.index, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP | FT_LOAD_RENDER), 0);
        const auto& bitmap = face->glyph->bitmap;
        ASSERT_EQ(bitmap.width, letter.ink.width);
        ASSERT_EQ(bitmap.rows, letter.ink.height);
        EXPECT_EQ(face->glyph->bitmap_top, letter.ink.top);
        EXPECT_EQ(face->glyph->bitmap_left, letter.ink.left);
        unsigned differences = 0;
        for (unsigned y = 0; y < bitmap.rows; ++y) {
          for (unsigned x = 0; x < bitmap.width; ++x) {
            const auto i = y * bitmap.width + x;
            const auto gray = (bitmap.buffer[y * static_cast<unsigned>(bitmap.pitch) + x] + 42U) / 85U;
            const auto ink = (unsigned{picture[offset + i / 4]} >> (6 - 2 * (i % 4))) & 3U;
            if (ink != gray) {
              ++differences;
            }
          }
        }
        EXPECT_LE(differences, bitmap.width * bitmap.rows / 1000U);
        offset += draw::PictureBytes(letter.ink.width, letter.ink.height);
      }
    }
  }
  layout::DroppedCapital drop;
  EXPECT_FALSE(setting.Dropped(block, {.letters = "abcd", .run = run}, drop));
  source.busy = true;
  EXPECT_FALSE(setting.Dropped(block, {.letters = "W", .run = run}, drop));
}

TEST(FontReader, PutsACombiningMarkOnTheMiddleOfALargeCapitalFromAFontFile) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_RUNTIME_PACK);
  core::MemoryByteMap map(pack);
  draw::FontImage image;
  ASSERT_EQ(image.Open(pack), draw::FontStatus::kOk);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  layout::FaceMeasure measure;
  measure.UseRunFaces(source.runs);
  layout::FaceSetting setting(image, measure);
  epub::SegmentBlock block{};
  block.style.size = 1000;
  epub::RunStyle run;
  run.size = 5000;
  for (const auto role : {draw::FaceRole::kSerif, draw::FaceRole::kSans}) {
    ASSERT_TRUE(setting.Choose({.kind = role, .size = 38, .pageWidth = 480, .pageHeight = 800, .spacing = {}}));
    for (const bool italic : {false, true}) {
      SCOPED_TRACE(italic);
      run.bits = italic ? epub::kTextItalic : 0;
      layout::DroppedCapital plain;
      ASSERT_TRUE(setting.Dropped(block, {.letters = "О", .run = run}, plain));
      layout::DroppedCapital drop;
      ASSERT_TRUE(setting.Dropped(block, {.letters = "О\u0301", .run = run}, drop));
      ASSERT_EQ(drop.file.count, 2);
      EXPECT_EQ(drop.file.italic, italic);
      EXPECT_EQ(drop.across, plain.across);
      EXPECT_EQ(drop.lines, plain.lines);
      const auto& letter = drop.file.letters[0].ink;
      const auto& acute = drop.file.letters[1].ink;
      ASSERT_EQ(acute.advance, 0);
      // An x is a little over half an em high in Noto.
      EXPECT_NEAR(drop.file.xHeight, drop.file.pixels * 0.536, 1.5);
      // The acute is clear of the letter.
      EXPECT_GT(drop.up[1] + acute.top - acute.height, letter.top);
      const int off = (2 * (drop.pen[1] + acute.left)) + acute.width - (2 * (drop.pen[0] + letter.left)) - letter.width;
      if (italic) {
        EXPECT_GT(off, 2 * letter.height / 10);
      } else {
        EXPECT_NEAR(off, 0, 1);
      }
    }
  }
}

TEST(FontReader, KeepsALargeDropCapAndItsMarkOnThePageWhenGlyphsTakeTheMemoryForBitmaps) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_RUNTIME_PACK);
  core::MemoryByteMap map(pack);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  Fixture trial;
  trial.image.assign(pack.begin(), pack.begin() + draw::BuiltinFace::kImageLimit);
  trial.display.Resize({.width = 480, .height = 800});
  trial.margin = reader::kBookMargin;
  trial.placementLimit = 1536;
  test::BookBlock block;
  block.style.has = epub::kBlockBreaking;
  block.style.breaking = 2U << epub::kBreakDroppedShift;
  epub::RunStyle large;
  large.size = 5000;
  block.pieces = {test::BookStyle(large), test::BookText("W\u0303"), test::BookStyle({}),
                  test::BookText("ords beside an initial.")};
  trial.Book("book", {{.imported = true, .blocks = {block}}});
  const auto made = core::MakeDirectories(trial.storage, reader::kReaderFolder);
  ASSERT_TRUE(made == core::StorageStatus::kOk || made == core::StorageStatus::kExists);
  reader::ReaderSettings settings;
  settings.bodySize = {38, trial.pixelsPerInch};
  reader::SettingsFile file(trial.storage);
  ASSERT_EQ(file.Write(reader::kSettingsPath, settings), core::SlotStatus::kOk);
  trial.runFaces = &source.runs;
  trial.runPictureBytes = std::size_t{12} * 1024;
  trial.Start();
  source.viewer = trial.viewer;
  trial.switcher->UseGlyphSource(source);
  trial.Settle();
  ASSERT_TRUE(trial.viewer->HasPage()) << trial.AllLines();
  const auto page = trial.viewer->Glyphs();
  const auto initial = std::ranges::find(page, Placed::Kind::kSpare, &Placed::kind);
  ASSERT_NE(initial, page.end()) << trial.AllLines();
  EXPECT_GT(draw::PictureBytes(initial->width, initial->height), 4096U);
  const auto tilde = std::next(initial);
  ASSERT_NE(tilde, page.end());
  ASSERT_EQ(tilde->kind, Placed::Kind::kSpare);
  EXPECT_LT(tilde->y + tilde->height, initial->y);
  EXPECT_NEAR((2 * tilde->x) + tilde->width, (2 * initial->x) + initial->width, 1);
  EXPECT_TRUE(std::ranges::any_of(page, [](const auto& g) { return g.kind == Placed::Kind::kStored; }));
}

TEST(FontReader, UsesRuntimeUiFallbackAndTheReadingBulletForMissingListShapes) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_RUNTIME_PACK);
  core::MemoryByteMap map(pack);
  draw::FontImage image;
  ASSERT_EQ(image.Open(pack), draw::FontStatus::kOk);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  layout::FaceMeasure measure;
  measure.UseRunFaces(source.runs);
  layout::FaceSetting setting(image, measure);
  ASSERT_TRUE(setting.Choose({.size = 38, .spacing = {}}));
  for (std::size_t i = 0; i < image.Faces(); ++i) {
    const auto size = image.FaceAt(i).Size();
    EXPECT_TRUE(size == 22 || size == 26 || size == 30);
  }
  // Menus use 22 pixels on an X4, and 26 pixels on a T5.
  for (const auto size : std::array<std::uint16_t, 3>{22, 26, 30}) {
    const auto line = setting.LineIn({draw::FaceRole::kUi}, 0, size);
    ASSERT_EQ(measure.FaceOf(line.style).Size(), size);
    EXPECT_FALSE(measure.FallbackOf(line.style).Valid());
    EXPECT_EQ(measure.ForText(line.style, "Menu").FaceOf(line.style).Role(), draw::FaceRole::kUi);
    const auto fallback = measure.ForText(line.style, "Ж").FaceOf(line.style);
    ASSERT_EQ(fallback.Size(), size);
    draw::Glyph letter;
    EXPECT_TRUE(fallback.Find(U'Ж', letter));
    EXPECT_EQ(fallback.Role(), draw::FaceRole::kSans);
  }
  EXPECT_GT(source.opens, 0U);
  epub::SegmentBlock block;
  block.style.has = epub::kBlockMarker;
  block.style.marker = std::to_underlying(epub::StyleMarker::kCircle);
  block.style.markerNumber = 1;
  layout::BlockMeasures measures;
  setting.MeasureBlock(block, measures);
  layout::RunMeasures run;
  setting.MeasureRun(block, {}, run);
  std::array<layout::ListMarker, layout::kMostMarkers> markers;
  ASSERT_EQ(setting.Markers(block, run.style, false, markers), 1U);
  const auto& marker = markers.front();
  ASSERT_TRUE(marker.picture);
  const auto face = measure.ForText(run.style, "•").FaceOf(run.style);
  ASSERT_EQ(face.Size(), 38U);
  draw::Glyph bullet;
  ASSERT_TRUE(face.Find(0x2022, bullet));
  EXPECT_EQ(marker.width, bullet.width);
  EXPECT_EQ(marker.height, bullet.height);
  EXPECT_EQ(marker.advance, layout::FaceMeasure::PenStep(bullet));
}

TEST(FontReader, UpdatesThePackWithoutWritingTheGlyphStore) {
  const auto pack = ReadBytes(BN_RUNTIME_PACK);
  const auto update = ReadBytes(BN_RUNTIME_UPDATE);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  ASSERT_EQ(update.size(), draw::BuiltinFace::kStoreAt);
  EXPECT_TRUE(std::ranges::equal(std::span(pack).first(update.size()), update));
}

TEST(FontReader, IdentitiesCoverFileRulesAndBudgetAndExcludeTransientFailures) {
  auto pack = ReadBytes(BN_RUNTIME_PACK);
  core::MemoryByteMap map(pack);
  draw::FontImage image;
  ASSERT_EQ(image.Open(pack), draw::FontStatus::kOk);
  const auto checksum = image.LayoutChecksum();
  if (!checksum) {
    FAIL() << "The built-in image must identify the layout";
  }
  draw::GlyphStore store;
  BookRuns source(map, store, nullptr);
  layout::FaceMeasure measure;
  measure.UseRunFaces(source.runs);
  layout::FaceSetting setting(image, measure);
  const auto original = source.runs.LayoutChecksum(*checksum);
  EXPECT_NE(original, source.runs.LayoutChecksum(*checksum ^ 1U));
  ASSERT_TRUE(setting.Choose({.size = 31, .spacing = {}}));
  EXPECT_EQ(setting.LayoutChecksum(), original);
  EXPECT_EQ(source.opens, 0U);
  BookRuns large(map, store, nullptr);
  large.runs.Configure(bn::fonts::FontBudget::kLargestProfile);
  EXPECT_NE(original, large.runs.LayoutChecksum(*checksum));
  // The font always declines text that needs shaping, so the layout checksum
  // stays valid.
  EXPECT_FALSE(source.runs.ForRun({{draw::FaceRole::kSerif}}, 31, "a\u0301").Valid());
  EXPECT_EQ(setting.LayoutChecksum(), original);
  source.busy = true;
  EXPECT_FALSE(source.runs.ForRun({{draw::FaceRole::kSerif}}, 31, "read").Valid());
  EXPECT_FALSE(setting.LayoutChecksum());
  EXPECT_EQ(setting.RunsNotHeld(), 1U);
}

TEST(FontReader, KeepsFourStylesOnOnePageAcrossMappingChangesAndWarmRestarts) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  core::MemoryNorFlash flash(std::span<std::uint8_t>(pack).subspan(draw::BuiltinFace::kStoreAt));
  test::BookChapter chapter;
  test::BookBlock block;
  // Every style has the same glyph numbers, a kerned pair, and a ligature. The
  // regular returns after its mapping was evicted.
  for (const std::uint16_t bits :
       std::array<std::uint16_t, 5>{0, epub::kTextBold, epub::kTextItalic, epub::kTextBold | epub::kTextItalic, 0}) {
    block.pieces.push_back(test::BookStyle({.bits = bits}));
    block.pieces.push_back(test::BookText("AV office "));
  }
  chapter.blocks.push_back(block);
  for (const auto role : {draw::FaceRole::kSerif, draw::FaceRole::kSans}) {
    std::array<std::uint8_t, bn::fonts::MetricCache::kWideBytes> bytes{};
    bn::fonts::MetricCache cache(bytes);
    cache.Clear();
    const auto prepare = [&](Fixture& fixture) {
      fixture.image.assign(pack.begin(), pack.begin() + draw::BuiltinFace::kImageLimit);
      fixture.display.Resize({.width = 480, .height = 800});
      fixture.margin = reader::kBookMargin;
      fixture.pageChrome = true;
      ASSERT_NO_FATAL_FAILURE(fixture.Book("styles", {chapter}));
      reader::ReaderSettings settings;
      settings.kind = role;
      settings.bodySize = {30, fixture.pixelsPerInch};
      reader::SettingsFile file(fixture.storage);
      ASSERT_EQ(file.Write(reader::kSettingsPath, settings), core::SlotStatus::kOk);
    };
    Fixture control;
    ASSERT_NO_FATAL_FAILURE(prepare(control));
    control.StartAgain();
    core::MemoryByteMap coldMap(pack, 65536, 19);
    core::MemoryByteMap warmMap(pack, 65536, 9);
    for (const bool warm : {false, true}) {
      SCOPED_TRACE(warm);
      // After a restart, the map has room for three plans, but for no font
      // file.
      auto& map = warm ? warmMap : coldMap;
      draw::GlyphStore store;
      ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
      BookRuns source(map, store, library);
      source.metrics = &cache;
      if (warm) {
        // There are more slots for measurements than needed, but the map still
        // has to evict.
        source.runs.Configure(bn::fonts::FontBudget::kLargestProfile);
      }
      Fixture trial;
      ASSERT_NO_FATAL_FAILURE(prepare(trial));
      trial.runFaces = &source.runs;
      trial.runPictureBytes = source.runs.PageBytes();
      trial.Start();
      source.viewer = trial.viewer;
      trial.switcher->UseGlyphSource(source);
      trial.Settle();
      ASSERT_TRUE(trial.viewer->HasPage()) << trial.AllLines();
      ASSERT_NO_FATAL_FAILURE(CompareRuntimePage(control, trial, source));
      EXPECT_EQ(source.coverage.installed, source.coverage.interface);
      EXPECT_GT(source.coverage.bookRuntime, 0U);
      EXPECT_FALSE(source.declined);
      EXPECT_EQ(source.drawOpens, warm ? 0U : 4U);
      if (warm) {
        EXPECT_EQ(source.opens, 0U);
        EXPECT_LT(map.MostMappedBytes(), coldMap.MostMappedBytes());
      }
    }
    EXPECT_EQ(coldMap.MappedBytes(), 0U);
    EXPECT_EQ(warmMap.MappedBytes(), 0U);
  }
}

TEST(FontReader, SeparatesInstalledEmphasisFromPageChrome) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  core::MemoryByteMap map(pack, 65536, 30);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  test::BookChapter chapter;
  test::BookBlock block;
  block.pieces = {test::BookText("test "), test::BookStyle({.bits = epub::kTextBold}),
                  test::BookText("AB "),   test::BookStyle({.bits = epub::kTextItalic}),
                  test::BookText("CDE "),  test::BookStyle({.bits = epub::kTextBold | epub::kTextItalic}),
                  test::BookText("FGHI")};
  chapter.blocks.push_back(block);
  Fixture trial;
  trial.image.assign(pack.begin(), pack.begin() + draw::BuiltinFace::kImageLimit);
  trial.display.Resize({.width = 480, .height = 800});
  trial.margin = reader::kBookMargin;
  trial.pageChrome = true;
  source.regularOnly = true;
  ASSERT_NO_FATAL_FAILURE(trial.Book("styles", {chapter}));
  trial.runFaces = &source.runs;
  trial.runPictureBytes = source.runs.PageBytes();
  trial.Start();
  source.viewer = trial.viewer;
  trial.switcher->UseGlyphSource(source);
  trial.Settle();
  ASSERT_TRUE(trial.viewer->HasPage()) << trial.AllLines();
  const auto& counts = source.coverage;
  EXPECT_EQ(counts.bookRuntime, 4U);
  EXPECT_EQ(counts.styles, (std::array<unsigned, 4>{0, 2, 3, 4}));
  EXPECT_GT(counts.interface, 0U);
  EXPECT_EQ(counts.installed, counts.interface + 9);
  EXPECT_EQ(counts.unknown, 0U);
}

TEST(FontReader, RecountsInstalledPagesAndKeepsTheSavedLineAcrossTheSwitchToFiles) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  Fixture trial;
  trial.image = ReadBytes(BN_TEST_SCALED_IMAGE);
  trial.drawAhead = true;
  trial.display.Resize({.width = 480, .height = 800});
  trial.margin = reader::kBookMargin;
  trial.pageChrome = true;
  trial.storage.Put(Fixture::EpubOf("book"), ReadBytes(BN_TEST_MENU_BOOK));
  trial.StartAgain();
  ASSERT_TRUE(trial.viewer->HasPage()) << trial.AllLines();
  ASSERT_TRUE(trial.Choose({"Text"}, true));
  trial.Go(core::Button::kDown);
  // The largest installed size is 37. The second paragraph needs 123% of it, so
  // the pages change when the viewer draws from font files.
  for (int step = 0; step < 5; ++step) {
    trial.Go(core::Button::kRight);
  }
  trial.Go(core::Button::kBack);
  trial.Go(core::Button::kBack);
  const auto size = trial.viewer->Size();
  ASSERT_EQ(size, 37);
  trial.Go(core::Button::kDown);
  trial.Wait(reader::BookViewer::kSaveAfterUs + 20000);
  ASSERT_TRUE(trial.Said("pages, counted in")) << trial.AllLines();
  const auto saved = trial.viewer->First();
  ASSERT_GT(saved, layout::ChapterPlace{});
  trial.StartAgain();
  ASSERT_TRUE(trial.Said("restored ")) << trial.AllLines();
  ASSERT_EQ(trial.viewer->First(), saved);
  trial.Stop();

  // Replace only the fonts partition and the viewer's source of glyphs. The
  // card keeps the book, its bundle, the settings, the page counts, and the
  // saved place.
  auto pack = ReadBytes(BN_RUNTIME_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  trial.image.assign(pack.begin(), pack.begin() + draw::BuiltinFace::kImageLimit);
  core::MemoryByteMap map(pack, 65536, 25);
  core::MemoryNorFlash flash(std::span<std::uint8_t>(pack).subspan(draw::BuiltinFace::kStoreAt));
  std::string aligned;
  std::vector<std::uint8_t> shown;
  for (int boot = 0; boot < 3; ++boot) {
    SCOPED_TRACE(boot);
    draw::GlyphStore store;
    ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
    BookRuns source(map, store, library);
    trial.runFaces = &source.runs;
    trial.runPictureBytes = source.runs.PageBytes();
    trial.sink.received.clear();
    trial.Start();
    source.viewer = trial.viewer;
    trial.switcher->UseGlyphSource(source);
    trial.Settle();
    trial.Wait(reader::BookViewer::kSaveAfterUs + 20000);
    ASSERT_TRUE(trial.viewer->HasPage()) << trial.AllLines();
    EXPECT_EQ(trial.viewer->Size(), size);
    EXPECT_GT(source.coverage.bookRuntime, 0U);
    EXPECT_EQ(source.coverage.fallback, 0U);
    EXPECT_EQ(trial.Said("restored "), boot != 0) << trial.AllLines();
    EXPECT_EQ(trial.Said("pages, counted in"), boot == 0);
    // Before the pages are counted, the viewer shows a page that begins at the
    // saved line. After a restart, it can show the counted page that has the
    // line, which can begin earlier.
    EXPECT_LE(trial.viewer->First(), saved);
    EXPECT_GT(trial.viewer->Next(), saved);
    if (boot == 1) {
      EXPECT_LT(trial.viewer->First(), saved) << trial.Where();
      aligned = trial.Where();
      shown = trial.display.shownLevels;
    } else if (boot == 2) {
      EXPECT_EQ(trial.Where(), aligned);
      EXPECT_EQ(trial.display.shownLevels, shown);
    }
    trial.Stop();
  }
}

#ifdef BN_TEST_EMBEDDED_FACE
using test::BookWorker;
using test::SourceArea;

TEST(FontSources, PrefersRamAndRepairsOnlyChangedSectorsAfterInterruptedCopies) {
  using Sources = bn::fonts::FontSources;
  using Pack = draw::BuiltinFace;
  auto pack = ReadBytes(BN_RUNTIME_PACK);
  ASSERT_EQ(pack.size(), Pack::kPartitionBytes);
  SourceArea area(pack);
  core::MemoryByteMap map(pack, Pack::kPageBytes, 1);
  std::array<std::uint8_t, Sources::kSector> buffer{}, scratch{};
  std::vector<std::uint8_t> bytes(Sources::kSector * 2 + 37, 42);
  core::StoreLe32(bytes, 0, 256);
  test::FakeStorage card;
  ASSERT_EQ(card.Start(), core::StorageStatus::kOk);
  card.Put("/font", bytes);
  core::BlockFile file(buffer);
  ASSERT_EQ(file.Open(card, "/font", core::OpenMode::kRead), core::StorageStatus::kOk);
  std::vector<std::uint8_t> ram(bytes.size());
  Sources sources(ram);
  ASSERT_TRUE(sources.UseFlash(map, area));
  epub::ZipEntryReader reader({});
  const auto read = [&](Sources& store) {
    Sources::Transfer copy(store, file, reader, nullptr, scratch);
    std::size_t steps = 0;
    do {
      ++steps;
    } while (copy.Step());
    EXPECT_LE(steps, 6U);
    return copy.Result();
  };
  const auto load = [&] { return read(sources); };
  const auto first = load();
  EXPECT_EQ(first.ram.data(), ram.data());
  EXPECT_EQ(ram, bytes);
  EXPECT_EQ(area.flash.Writes(), 0U);
  area.flash.CutPowerAfter(Sources::kSector + 5);
  EXPECT_EQ(load().size, 0U);
  EXPECT_TRUE(area.flash.PowerIsOff());
  EXPECT_EQ(map.MappedBytes(), 0U);
  area.flash.PowerOn();
  const auto second = load();
  EXPECT_TRUE(second.ram.empty());
  ASSERT_EQ(second.size, bytes.size());
  EXPECT_EQ(second.at, Pack::kImageLimit - Pack::kPageBytes);
  EXPECT_EQ(area.flash.Erases(), 1U);
  EXPECT_TRUE(std::ranges::equal(Sources::View(second).Bytes(), bytes));
  EXPECT_EQ(map.MappedBytes(), 0U);
  const auto writes = area.flash.Writes();
  sources.Reset();
  EXPECT_EQ(load().ram.data(), ram.data());
  EXPECT_EQ(load().size, bytes.size());
  EXPECT_EQ(area.flash.Writes(), writes);
  pack[second.at + 22] ^= 1U;
  sources.Reset();
  EXPECT_EQ(load().ram.data(), ram.data());
  EXPECT_EQ(load().size, bytes.size());
  EXPECT_EQ(area.flash.Writes(), writes + 1);
  EXPECT_EQ(area.flash.Erases(), 2U);
  EXPECT_EQ(area.flash.Refused(), 0U);
  EXPECT_EQ(map.MappedBytes(), 0U);
  pack[Pack::kImageLimit + 8] ^= 1U;
  EXPECT_FALSE(sources.UseFlash(map, area));
  pack[Pack::kImageLimit + 8] ^= 1U;
  core::StoreLe32(pack, 8, Pack::kSourcesAt + 1);
  Sources unavailable({});
  EXPECT_FALSE(unavailable.UseFlash(map, area));
  EXPECT_EQ(read(unavailable).size, 0U);
  EXPECT_EQ(map.MappedBytes(), 0U);
}

TEST(FontSources, RejectsBadZipChecksumsAndUnmappableFilesBeforeWriting) {
  using Pack = draw::BuiltinFace;
  using Sources = bn::fonts::FontSources;
  auto pack = ReadBytes(BN_RUNTIME_PACK);
  ASSERT_EQ(pack.size(), Pack::kPartitionBytes);
  SourceArea area(pack);
  core::MemoryByteMap map(pack, Pack::kPageBytes, 1);
  Sources sources({});
  ASSERT_TRUE(sources.UseFlash(map, area));
  test::ZipBuilder zip;
  zip.Add("bad.ttf", ReadBytes(BN_TEST_EMBEDDED_FACE));
  auto book = zip.Finish();
  book[zip.At(0).data + Sources::kSector] ^= 1U;
  test::FakeStorage card;
  ASSERT_EQ(card.Start(), core::StorageStatus::kOk);
  card.Put("/book", book);
  bn::fonts::BookFonts::Loader loader;
  ASSERT_EQ(loader.file.Open(card, "/book", core::OpenMode::kRead), core::StorageStatus::kOk);
  ASSERT_EQ(loader.zip.Open(loader.file), epub::ZipStatus::kOk);
  auto entry = loader.zip.Find("bad.ttf");
  ASSERT_TRUE(entry);
  for (const auto size : {std::size_t{entry->size}, Pack::kPageBytes + 1, Pack::kSourceBytes + 1}) {
    entry->size = static_cast<std::uint32_t>(size);
    Sources::Transfer copy(sources, loader.file, loader.reader, &*entry, loader.scratch);
    while (copy.Step()) {
    }
    EXPECT_EQ(copy.Result().size, 0U);
    EXPECT_EQ(sources.FlashBytes(), 0U);
    EXPECT_EQ(area.flash.Writes(), 0U);
    EXPECT_EQ(area.flash.Erases(), 0U);
  }
  EXPECT_EQ(map.MappedBytes(), 0U);
}

TEST(FontSources, ExtendsTheLastFragmentWhenNoNewFragmentsFit) {
  Fixture trial;
  BookWorker worker;
  bn::fonts::BookFonts fonts(worker, trial.storage, {}, {});
  fonts.BeginLine(false);
  std::uint16_t style = 0;
  while (fonts.Append({"a", style, 0})) {
    ++style;
  }
  ASSERT_GT(style, 0);
  const auto last = static_cast<std::uint16_t>(style - 1);
  EXPECT_FALSE(fonts.Append({"b c", last, 0}));
  EXPECT_TRUE(fonts.Append({"d", last, 0}));
  const auto line = fonts.FinishLine(false);
  ASSERT_EQ(line.size(), style);
  EXPECT_EQ(line.back().text, "ad");
}

TEST(FontSources, KeepsScriptWordsWithPunctuationAndDigitsInVisualOrder) {
  auto pack = ReadBytes(BN_RUNTIME_PACK);
  SourceArea area(pack);
  core::MemoryByteMap map(pack);
  Fixture trial;
  BookWorker worker;
  std::array<std::uint8_t, 12000> pictures{};
  bn::fonts::BookFonts fonts(worker, trial.storage, {}, pictures);
  ASSERT_TRUE(fonts.UseFlash(map, area));
  worker.workspaceBytes = 512;
  EXPECT_FALSE(fonts.Shape("פרק", 0, {}, 30, false).ready);
  EXPECT_FALSE(fonts.Shape("פרק.", 0, {}, 30, true).ready);
  EXPECT_EQ(fonts.PageGlyphs(), 0U);
  worker.workspaceBytes = 64 * std::size_t{1024};
  ASSERT_TRUE(fonts.Shape("פרק", 0, {}, 30, false).ready);
  const auto check = [&](std::string_view text, std::initializer_list<unsigned> clusters) {
    SCOPED_TRACE(text);
    fonts.ClearPage();
    const auto width = fonts.Shape(text, 0, {}, 30, false);
    ASSERT_TRUE(width.ready);
    const auto jobs = worker.jobs;
    EXPECT_EQ(fonts.Shape(text, 0, {}, 30, false).pixels, width.pixels);
    EXPECT_EQ(worker.jobs, jobs);
    const auto word = fonts.Shape(text, 0, {}, 30, true);
    ASSERT_TRUE(word.ready);
    ASSERT_EQ(word.pixels, width.pixels);
    ASSERT_EQ(word.ink.size(), clusters.size());
    std::size_t i = 0;
    for (const auto cluster : clusters) {
      EXPECT_EQ(word.ink[i].cluster, cluster);
      EXPECT_FALSE(word.ink[i].glyph.picture.empty());
      ++i;
    }
    EXPECT_EQ(word.ink.back().advance, width.pixels);
    const auto count = fonts.PageGlyphs();
    EXPECT_EQ(fonts.Shape(text, 0, {}, 30, true).ink.size(), clusters.size());
    EXPECT_EQ(fonts.PageGlyphs(), count);
  };
  check("פרק.", {6, 4, 2, 0});
  check("(פרק)", {7, 5, 3, 1, 0});
  check("פרק123", {6, 7, 8, 4, 2, 0});
  check("פרק123.", {9, 6, 7, 8, 4, 2, 0});
  check("(مرحبا)", {11, 9, 7, 7, 5, 3, 1, 0});  // A base letter and its dot share a cluster.
  check("किताब:", {0, 0, 6, 6, 12, 15});
  fonts.ClearPage();
  draw::PageInk ink;
  fonts.UsePageInk(ink);
  ink.Offer(pictures);
  const auto full = fonts.Shape("פרק.", 0, {}, 30, true);
  ASSERT_EQ(full.ink.size(), 4U);
  const auto bytes = ink.Used();
  ASSERT_GT(bytes, 1U);
  fonts.ClearPage();
  ink = {};
  ink.Offer(std::span(pictures).last(bytes - 1));
  const auto shortPage = fonts.Shape("פרק.", 0, {}, 30, true);
  EXPECT_TRUE(shortPage.ready);
  EXPECT_EQ(shortPage.pixels, full.pixels);
  EXPECT_TRUE(shortPage.ink.empty());
  EXPECT_EQ(fonts.Unpainted(), 1U);
  EXPECT_EQ(ink.Used(), 0U);
  EXPECT_EQ(fonts.PageGlyphs(), 0U);
  ink.Offer(pictures);
  EXPECT_EQ(fonts.Shape("פרק.", 0, {}, 30, true).ink.size(), 4U);
  fonts.ClearPage();
  EXPECT_EQ(fonts.Unpainted(), 0U);
}

// HarfBuzz never reports U+FEFF (zero width no-break space) as a missing glyph,
// so a book's font can shape a Latin word that contains it. In body text,
// BookFonts must decline that word without trying a font.
TEST(FontSources, LeavesLatinWordsWithAZeroWidthNoBreakSpaceToTheReadingFace) {
  auto pack = ReadBytes(BN_RUNTIME_PACK);
  SourceArea area(pack);
  core::MemoryByteMap map(pack);
  test::FakeStorage card;
  ASSERT_EQ(card.Start(), core::StorageStatus::kOk);
  card.Put("/book", ReadBytes(BN_TEST_HEBREW_BOOK));
  std::vector<std::uint8_t> files(1024 * std::size_t{1024});
  BookWorker worker;
  bn::fonts::BookFonts fonts(worker, card, files, {});
  ASSERT_TRUE(fonts.UseFlash(map, area));
  constexpr std::array<std::string_view, 4> kWords = {"said", "said\uFEFF—", "1914\uFEFF–18", "\uFEFFsaid"};
  const auto declines = [&](std::uint32_t family) {
    const auto jobs = worker.jobs;
    for (const auto word : kWords) {
      EXPECT_FALSE(fonts.Shape(word, family, {}, 30, false).ready) << word;
    }
    EXPECT_EQ(worker.jobs, jobs);
  };
  // Before a book opens, only the built-in script fonts are available.
  ASSERT_TRUE(fonts.Available());
  declines(0);
  fonts.OpenBook("/book");
  while (fonts.StepOpen()) {
  }
  const auto key = epub::CssFamilyKey("'DejaVu Sans', serif");
  const auto named = fonts.Select(key, false);
  ASSERT_NE(named, 0U);
  declines(0);
  declines(fonts.Select(key, true));
  for (const auto word : kWords) {
    EXPECT_TRUE(fonts.Shape(word, named, {}, 30, false).ready) << word;
  }
  // Hebrew words must still be shaped, and U+FEFF must not make them wider.
  const auto plain = fonts.Shape("פרק", 0, {}, 30, false);
  const auto joined = fonts.Shape("פרק\uFEFF", 0, {}, 30, false);
  EXPECT_TRUE(plain.ready);
  EXPECT_TRUE(joined.ready);
  EXPECT_EQ(joined.pixels, plain.pixels);
}

TEST(FontSources, ShapesLibraryAndChromeBeforeOpeningAnyBook) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_RUNTIME_PACK);
  SourceArea area(pack);
  core::MemoryByteMap map(pack);
  draw::FontImage image;
  ASSERT_EQ(image.Open(pack), draw::FontStatus::kOk);
  Fixture trial;
  trial.display.Resize({.width = 480, .height = 800});
  ui::GlyphPanel panel(trial.planes, trial.clock, image);
  ASSERT_TRUE(panel.Start());
  BookWorker worker;
  std::array<std::uint8_t, 12000> pictures{};
  bn::fonts::BookFonts fonts(worker, trial.storage, {}, pictures);
  ASSERT_TRUE(fonts.UseFlash(map, area));
  ASSERT_FALSE(fonts.Active());
  ASSERT_NE(fonts.ScriptChecksum(), 0U);
  draw::GlyphStore store;
  BookRuns source(map, store, library);
  source.runs.UseShaper(fonts);
  layout::FaceMeasure measure;
  measure.UseRunFaces(source.runs);
  layout::FaceSetting setting(image, measure);
  ASSERT_TRUE(setting.Choose({.size = 30, .spacing = {}}));
  ui::ScreenText text(setting, measure);
  const auto parts = fonts.InterfaceLine("פרק 123…");
  ASSERT_EQ(parts.size(), 4U);
  EXPECT_EQ(parts.front().text, "…");
  EXPECT_EQ(parts[1].text, "123");
  EXPECT_EQ(parts.back().text, "פרק");
  for (const auto pixels : {22, 26, 30}) {
    const auto style = text.StyleAt(static_cast<std::uint16_t>(pixels), ui::ScreenText::Weight::kRegular);
    for (const auto label :
         {"מפליגים בישראל", "אורי עידן", "הפלגת קצרה עם רונית", "السَّلَامُ عليكم", "الفصل 123", "किताब", "বাংলা", "ਪੰਜਾਬੀ",
          "ગુજરાતી", "தமிழ்", "తెలుగు", "ಕನ್ನಡ", "മലയാളം", "ภาษาไทย", "ລາວ", "ខ្មែរ", "Հայ", "ქართული"}) {
      SCOPED_TRACE(label);
      panel.Clear();
      fonts.ClearPage();
      EXPECT_GT(text.Width(label, style), 0);
      EXPECT_EQ(fonts.PageGlyphs(), 0U);
      text.PlaceShortened(panel, label, style, {10, 470}, 20, ui::ScreenText::Align::kCenter);
      ASSERT_FALSE(panel.Glyphs().empty());
      EXPECT_GT(fonts.PageGlyphs(), 0U);
      for (const auto& g : panel.Glyphs()) {
        EXPECT_GE(g.x, 10);
        EXPECT_LE(g.x + g.width, 470);
        if ((g.picture & bn::fonts::BookFonts::kHandle) != 0) {
          EXPECT_FALSE(fonts.Picture(g.picture).empty());
        }
      }
    }
    panel.Clear();
    fonts.ClearPage();
    text.PlaceShortened(panel, "מפליגים בישראל", style, {0, 100}, 5);
    ASSERT_GT(panel.Glyphs().size(), 1U);
    EXPECT_EQ(panel.Glyphs().front().picture & bn::fonts::BookFonts::kHandle, 0U);
    EXPECT_NE(panel.Glyphs().back().picture & bn::fonts::BookFonts::kHandle, 0U);
  }
  EXPECT_EQ(area.flash.Writes(), 0U);
}

TEST(FontSources, StreamsCjkIntoTheBoundedWorker) {
  auto pack = ReadBytes(BN_RUNTIME_PACK);
  SourceArea area(pack);
  core::MemoryByteMap map(pack);
  Fixture trial;
  BookWorker worker;
  std::array<std::uint8_t, 24000> pictures{};
  bn::fonts::BookFonts fonts(worker, trial.storage, {}, pictures);
  ASSERT_TRUE(fonts.UseFlash(map, area));
  constexpr auto kPath = "/fonts/cjk.bin";
  constexpr draw::FaceId kUi{{draw::FaceRole::kUi}};
  EXPECT_FALSE(fonts.Shape("ガリ版の話", 0, kUi, 22, true).ready);
  for (const auto bytes : {100U, 4096U}) {
    std::vector<std::uint8_t> bad(bytes, 0xff);
    bad[0] = 'C';
    bad[1] = 'J';
    bad[2] = 'K';
    bad[3] = '1';
    trial.storage.Put(kPath, bad);
    fonts.OpenBook("/books/cjk.epub");
    while (fonts.StepOpen()) {
    }
    EXPECT_FALSE(fonts.Shape("ガリ版の話", 0, kUi, 22, false).ready);
    EXPECT_FALSE(fonts.Shape("ガリ版の話", 0, kUi, 22, true).ready);
    EXPECT_EQ(fonts.PageGlyphs(), 0U);
  }
  const auto* file = std::getenv("BN_CJK_PACK");
  if (!file) {
    return;
  }
  const auto cjk = ReadBytes(file);
  ASSERT_FALSE(cjk.empty());
  trial.storage.Put(kPath, cjk);
  fonts.OpenBook("/books/cjk.epub");
  while (fonts.StepOpen()) {
  }
  for (const auto face : {kUi, draw::FaceId{{draw::FaceRole::kSerif}}}) {
    for (const auto label : {"ガリ版の話", "津野海太郎", "賢治の夢の世界", "漢字简体繁體中文", "한글한국어"}) {
      SCOPED_TRACE(label);
      fonts.ClearPage();
      const auto measured = fonts.Shape(label, 0, face, 30, false);
      ASSERT_EQ(measured.pixels, std::string_view(label).size() * 10);
      const auto drawn = fonts.Shape(label, 0, face, 30, true);
      EXPECT_EQ(measured.pixels, drawn.pixels);
      ASSERT_EQ(drawn.ink.size(), std::string_view(label).size() / 3);
      for (const auto& item : drawn.ink) {
        EXPECT_FALSE(item.glyph.picture.empty());
      }
      const auto count = fonts.PageGlyphs();
      EXPECT_EQ(fonts.Shape(label, 0, face, 30, true).ink.size(), drawn.ink.size());
      EXPECT_EQ(fonts.PageGlyphs(), count);
    }
  }
  EXPECT_EQ(area.flash.Writes(), 0U);
}

TEST(FontSources, OpensIsraelSailingWithOneMappingPageAndNoFileRam) {
  using Pack = draw::BuiltinFace;
  auto pack = ReadBytes(BN_RUNTIME_PACK);
  ASSERT_EQ(pack.size(), Pack::kPartitionBytes);
  SourceArea area(pack);
  core::MemoryByteMap map(pack, Pack::kPageBytes, 1);
  test::FakeStorage card;
  ASSERT_EQ(card.Start(), core::StorageStatus::kOk);
  card.Put("/book", ReadBytes(BN_TEST_HEBREW_BOOK));
  std::array<std::uint8_t, 8192> pictures{};
  BookWorker worker;
  bn::fonts::BookFonts fonts(worker, card, {}, pictures);
  ASSERT_TRUE(fonts.UseFlash(map, area));
  std::size_t writes = 0;
  for (int attempt = 0; attempt < 3; ++attempt) {
    fonts.OpenBook("/book");
    while (fonts.Opening()) {
      const auto before = area.flash.Writes();
      fonts.StepOpen();
      ASSERT_LE(area.flash.Writes(), before + 1);
      if (attempt == 0 && area.flash.Writes() != 0) {
        fonts.OpenBook({});
        ASSERT_FALSE(fonts.Active());
        break;
      }
    }
    EXPECT_EQ(map.MappedBytes(), 0U);
    EXPECT_FALSE(worker.loader);
    if (attempt == 0) {
      ASSERT_EQ(area.flash.Writes(), 1U);
      continue;
    }
    EXPECT_EQ(fonts.FaceCount(), 4U);
    EXPECT_EQ(fonts.FlashBytes(), 4 * Pack::kPageBytes);
    if (attempt == 1) {
      writes = area.flash.Writes();
    } else {
      EXPECT_EQ(area.flash.Writes(), writes);
    }
    const auto shaped = fonts.Shape("פרק", 0, {}, 30, true);
    ASSERT_EQ(shaped.ink.size(), 3U);
    EXPECT_EQ(shaped.pixels, 56U);
    EXPECT_EQ(map.MappedBytes(), Pack::kPageBytes);
    fonts.ClearPage();
    EXPECT_EQ(map.MappedBytes(), 0U);
  }
  EXPECT_EQ(area.flash.Erases(), 0U);
  EXPECT_EQ(area.flash.Refused(), 0U);
}

// Opens an EPUB that has its own font, which imports the book, and then opens
// it again after a restart. The heading and the paragraphs name that font.
//
// In the heading, the book's font draws the Hebrew and the digits. In the
// paragraphs, it draws only the Hebrew. The reading face draws the digits and
// other ordinary text, and fonts on the card draw the Arabic and the
// Devanagari.
void CheckEmbeddedFaces(bool compact, bool fromLibrary = false) {
  using Fonts = bn::fonts::BookFonts;
  BookWorker worker;
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_RUNTIME_PACK);
  core::MemoryByteMap map(pack);
  SourceArea area(pack);
  std::size_t writes = 0;
  draw::GlyphStore store;
  Fixture trial;
  trial.image = pack;
  trial.display.Resize({.width = 480, .height = 800});
  // The reading face must draw the Latin word, although the word has a U+FEFF.
  auto book = test::BookOfChapters(1, 1, "123 said&#xFEFF;—no פרק</p><p dir='rtl'>السَّلَامُ</p><p>क्षि");
  if (fromLibrary) {
    trial.openFirst = false;
    trial.pageChrome = true;
    for (auto& item : book) {
      const auto pos = item.contents.find("<dc:title>Chapters</dc:title>");
      if (pos != std::string::npos) {
        item.contents.replace(pos, std::string_view("<dc:title>Chapters</dc:title>").size(),
                              "<dc:title>Ж מפליגים בישראל</dc:title><dc:creator>السَّلَامُ</dc:creator>");
      }
    }
  }
  auto& html = book.back().contents;
  html.insert(html.find("</head>"), R"(<link rel="stylesheet" type="text/css" href="../text.css"/>)");
  html.insert(html.find("<p>"), R"(<h1 dir="rtl">פרק 123 ראשון</h1>)");
  book.push_back({"OPS/text.css",
                  "@font-face{font-family:Test;src:url(face.ttf)} h1, p {font-family:Test,serif;font-weight:normal}"});
  const auto file = ReadBytes(BN_TEST_EMBEDDED_FACE);
  ASSERT_FALSE(file.empty());
  book.push_back({"OPS/face.ttf", std::string(file.begin(), file.end())});
  trial.storage.Put(Fixture::EpubOf("book"), test::Epub(book));
  trial.storage.Put("/fonts/NotoNaskhArabic-Regular.ttf", ReadBytes(BN_TEST_ARABIC));
  trial.storage.Put("/fonts/NotoSansDevanagari-Regular.ttf", ReadBytes(BN_TEST_INDIC));
  std::vector<std::uint8_t> files(1024 * std::size_t{1024}), pictures(256 * std::size_t{1024});
  if (compact) {
    files.clear();
    pictures.clear();
    trial.giveUpMemory = true;
    trial.placementLimit = 1536;
  }
  Fonts fonts(worker, trial.storage, files, pictures);
  ASSERT_TRUE(fonts.UseFlash(map, area));
  test::FakeInput pending;
  test::ShapedBookRuns standard(map, store, library, fonts);
  trial.runFaces = &standard.runs;
  trial.runPictureBytes = standard.runs.PageBytes();
  for (unsigned boot = 0; boot < 2; ++boot) {
    trial.Start();
    standard.viewer = trial.viewer;
    auto& region = trial.switcher->UseGlyphSource(standard);
    if (compact) {
      worker.ink = &standard.Ink();
      fonts.UsePageInk(*worker.ink);
      worker.switcher = trial.switcher.get();
      worker.region = &region;
    }
    if (!fromLibrary && boot == 1) {
      // Hold a press across the start of a warm open. The font loader
      // should yield with work left even when all the faces are cached.
      trial.switcher->WatchInput(pending);
      pending.Press(core::Button::kDown, trial.clock.now);
      for (int turn = 0; turn < 1000 && !fonts.Opening() && !trial.viewer->HasPage(); ++turn) {
        trial.display.busy = false;
        trial.switcher->Tick();
      }
      ASSERT_TRUE(fonts.Opening());
      trial.switcher->Tick();
      EXPECT_TRUE(fonts.Opening());
      core::InputEvent event{};
      ASSERT_TRUE(pending.Next(event));
    }
    trial.Settle();
    if (fromLibrary && boot == 0) {
      ASSERT_NE(trial.switcher->Library(), nullptr);
      EXPECT_FALSE(fonts.Active());
      EXPECT_GE(standard.ids.size(), 15U) << trial.AllLines();
      EXPECT_GT(standard.pictures.Count(), 0U) << trial.AllLines();
      EXPECT_EQ(area.flash.Writes(), 0U);
      trial.Go(core::Button::kConfirm);
      ASSERT_TRUE(trial.viewer->HasPage()) << trial.AllLines();
      trial.Wait(reader::BookViewer::kSaveAfterUs + 20000);
    }
    EXPECT_EQ(fonts.FaceCount(), 3U) << trial.AllLines();
    layout::FileCapital initial;
    layout::CapitalJob cap{layout::CapitalJob::Action::kMeasure, initial, 96 * 64, "W", {}};
    ASSERT_TRUE(fonts.CapitalWork(cap, epub::CssFamilyKey("Test")));
    ASSERT_NE(initial.external, 0);
    ASSERT_EQ(initial.count, 1);
    const auto& ink = initial.letters[0].ink;
    std::vector<std::uint8_t> picture(draw::PictureBytes(ink.width, ink.height));
    cap.action = layout::CapitalJob::Action::kPaint;
    cap.picture = picture;
    ASSERT_TRUE(fonts.CapitalWork(cap, 0));
    EXPECT_TRUE(std::ranges::any_of(picture, [](auto byte) { return byte != 0; }));
    if (compact) {
      EXPECT_GT(fonts.FlashBytes(), 0U);
      EXPECT_GT(area.flash.Writes(), 0U);
      EXPECT_GT(standard.Ink().Used(), 0U);
    } else {
      EXPECT_EQ(fonts.FlashBytes(), 0U);
      EXPECT_EQ(area.flash.Writes(), 0U);
    }
    if (boot == 0) {
      writes = area.flash.Writes();
    } else {
      EXPECT_EQ(area.flash.Writes(), writes);
    }
    std::vector<unsigned> expected;
    for (const auto& g : font_tool::kHebrew) {
      if (g.glyph != 3) {
        expected.push_back(g.glyph);  // Spaces have no ink.
      }
    }
    expected.insert(expected.end(), {207, 208, 204});
    for (const auto& g : font_tool::kArabic) {
      expected.push_back(g.glyph);
    }
    for (const auto& g : font_tool::kIndic) {
      expected.push_back(g.glyph);
    }
    if (fromLibrary) {
      EXPECT_GT(standard.ids.size(), expected.size());
    } else {
      EXPECT_EQ(standard.ids, expected);
    }
    EXPECT_GT(standard.pictures.Count(), 0U);
    fonts.OpenBook({});
    fonts.ClearPage();
    trial.Stop();
    standard.GiveBackMemory();
  }
}

TEST(FontReader, DrawsScriptMetadataInLibraryAndChromeUsingSharedMemory) { CheckEmbeddedFaces(true, true); }

TEST(FontReader, SelectsEmbeddedFacesInTheViewerAndReopensTheBook) { CheckEmbeddedFaces(false); }
TEST(FontReader, SelectsEmbeddedFacesFromFlashWithSharedPageMemory) { CheckEmbeddedFaces(true); }
#endif

TEST(FontReader, OpensFromLibraryAndResumesWithRuntimeTextAndInstalledChrome) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  core::MemoryByteMap map(pack, 65536, 30);
  core::MemoryNorFlash flash(std::span<std::uint8_t>(pack).subspan(draw::BuiltinFace::kStoreAt));
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
  std::unique_ptr<BookRuns> source;
  Fixture trial;
  trial.image.assign(pack.begin(), pack.begin() + draw::BuiltinFace::kImageLimit);
  trial.display.Resize({.width = 480, .height = 800});
  trial.margin = reader::kBookMargin;
  trial.openFirst = false;
  trial.pageChrome = true;
  trial.storage.Put(Fixture::EpubOf("book"), ReadBytes(BN_TEST_MENU_BOOK));
  trial.storage.Put(Fixture::EpubOf("mixed"), ReadBytes(BN_TEST_MIXED_BOOK));

  const auto boot = [&] {
    trial.Stop();
    source = std::make_unique<BookRuns>(map, store, library);
    source->preferBody = true;
    source->retention = bn::fonts::PageGlyphs::Retention::kAcrossPages;
    trial.runFaces = &source->runs;
    trial.runPictureBytes = source->runs.PageBytes();
    trial.Start();
    source->viewer = trial.viewer;
    trial.switcher->UseGlyphSource(*source);
    trial.Settle();
  };
  const auto check = [&] {
    unsigned runtime = 0;
    unsigned installed = 0;
    unsigned hintGlyphs = 0;
    for (const auto& g : trial.viewer->Glyphs()) {
      if (g.kind == Placed::Kind::kStored) {
        ++runtime;
        if (trial.viewer->TextOpen()) {
          ASSERT_LT(g.picture, source->pictures.Count());
          if (source->pictures.SizeAt(g.picture) == trial.viewer->Size()) {
            EXPECT_EQ(source->pictures.RoleAt(g.picture), trial.viewer->Role());
          } else {
            ++hintGlyphs;
          }
        }
        EXPECT_EQ(source->Picture(g.picture).size(), draw::PictureBytes(g.width, g.height));
      } else if (g.kind == Placed::Kind::kGlyph) {
        ++installed;
      }
    }
    EXPECT_GT(runtime, 0U);
    EXPECT_GT(installed, 0U);
    // The Text page draws its sample from the font file, and also the minus sign
    // of the hint over Left, because that character has no installed glyph.
    // Neither is book text.
    EXPECT_EQ(hintGlyphs, trial.viewer->TextOpen() ? 1U : 0U);
    EXPECT_EQ(source->coverage.runtime, runtime);
    EXPECT_EQ(source->coverage.bookRuntime, trial.viewer->MenuOpen() ? 0U : runtime);
    EXPECT_EQ(source->coverage.interface, installed);
  };
  boot();
  ASSERT_NE(trial.switcher->Library(), nullptr);
  EXPECT_EQ(source->opens, 0U);
  trial.Go(core::Button::kConfirm);
  ASSERT_TRUE(trial.viewer->HasPage()) << trial.AllLines();
  check();
  const auto size = trial.viewer->Size();
  ASSERT_TRUE(trial.Choose({"Text"}, true));
  trial.Go(core::Button::kDown);
  const auto before = source->opens;
  trial.Go(core::Button::kRight);
  EXPECT_EQ(trial.viewer->Size(), size + 1);
  ASSERT_TRUE(trial.viewer->TextOpen());
  EXPECT_EQ(source->opens - before, 1U);
  check();
  trial.Go(core::Button::kBack);
  trial.Go(core::Button::kBack);
  ASSERT_FALSE(trial.viewer->MenuOpen());
  trial.Go(core::Button::kDown);
  check();
  const auto first = trial.viewer->First();
  const auto next = trial.viewer->Next();
  trial.Wait(reader::BookViewer::kSaveAfterUs + 20000);
  boot();
  ASSERT_TRUE(trial.viewer->HasPage()) << trial.AllLines();
  EXPECT_EQ(trial.viewer->Size(), size + 1);
  EXPECT_EQ(trial.viewer->First(), first);
  EXPECT_EQ(trial.viewer->Next(), next);
  check();

  ASSERT_TRUE(trial.Choose({"Library", "mixed"})) << trial.AllLines();
  ASSERT_TRUE(trial.viewer->HasPage());
  check();
  // Find the accented letter by its glyph number and size. The installed glyphs
  // of the page's header and footer do not prove that the book used the font
  // file.
  const auto& plan = source->runs.FileFor({})->Plan();
  const draw::GlyphKey key{.font = plan.Checksum(),
                           .glyph = plan.FontGlyph(plan.Index(U'é')),
                           .size = trial.viewer->Size(),
                           .rules = bn::fonts::kGlyphRules};
  draw::StoredGlyph accent;
  ASSERT_TRUE(draw::StoredGlyph::Read(store.Find(key), accent));
  EXPECT_TRUE(std::ranges::any_of(trial.viewer->Glyphs(), [&](const Placed& g) {
    return g.kind == Placed::Kind::kStored && std::ranges::equal(source->Picture(g.picture), accent.picture);
  }));
  ASSERT_TRUE(trial.Choose({"Text"}, true));
  const auto serif = RuntimeInk(trial, *source);
  const auto previous = source->opens;
  trial.Go(core::Button::kRight);
  ASSERT_TRUE(trial.viewer->TextOpen());
  EXPECT_EQ(trial.viewer->Role(), draw::FaceRole::kSans);
  EXPECT_EQ(source->opens - previous, 1U);
  check();
  EXPECT_NE(RuntimeInk(trial, *source), serif);
  trial.Go(core::Button::kBack);
  trial.Go(core::Button::kBack);
  EXPECT_EQ(trial.viewer->Role(), draw::FaceRole::kSans);
  check();
}

TEST(FontReader, BorrowsUnusedPlacementBytesForLargePagesAndReloadsThemFromCard) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  core::MemoryByteMap map(pack, 65536, 30);
  core::MemoryNorFlash flash(std::span<std::uint8_t>(pack).subspan(draw::BuiltinFace::kStoreAt));
  enum class Mode : std::uint8_t { kFlash, kRam, kCold, kWarm, kPrefer };
  for (const auto size : std::array<std::uint16_t, 3>{31, 32, 38}) {
    const bool many = size == 31;
    const auto book = ReadBytes(many ? BN_TEST_HANDLES_BOOK : BN_TEST_PICTURES_BOOK);
    SCOPED_TRACE(size);
    test::FakeStorage storage;
    ASSERT_EQ(storage.Start(), core::StorageStatus::kOk);
    std::array<std::uint32_t, 4> ink{};
    std::array<std::uint32_t, 4> placements{};
    for (const auto mode : {Mode::kFlash, Mode::kRam, Mode::kCold, Mode::kWarm, Mode::kPrefer}) {
      const bool warm = mode == Mode::kWarm || mode == Mode::kPrefer;
      SCOPED_TRACE(std::to_underlying(mode));
      draw::GlyphStore store;
      if (mode == Mode::kFlash) {
        ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
      }
      std::array<std::uint8_t, bn::fonts::CardGlyphs::kScratch> scratch{};
      bn::fonts::CardGlyphs card(storage, "/glyphs", scratch);
      BookRuns source(map, store, library);
      if (many && mode == Mode::kFlash) {
        // This run is the reference, so it needs room for all handles.
        source.runs.Configure(8388608);
      }
      std::array<std::uint8_t, bn::fonts::MetricCache::kWideBytes> bytes{};
      bn::fonts::MetricCache metrics(bytes, bn::fonts::MetricCache::Policy::kFifo, size);
      source.preferBody = mode == Mode::kPrefer;
      if (mode == Mode::kCold || warm) {
        if (many) {
          ASSERT_EQ(metrics.Load(storage, "/metrics"), warm);
          source.metrics = &metrics;
        }
        source.card = &card;
        source.reads = bn::fonts::CardGlyphs::Reads::kJoined;
        source.retention = bn::fonts::PageGlyphs::Retention::kAcrossPages;
      }
      Fixture trial;
      ASSERT_NO_FATAL_FAILURE(OpenRuntimeBook(trial, source, pack, book, draw::FaceRole::kSerif, size));
      draw::FontImage fonts;
      ASSERT_EQ(fonts.Open(trial.image), draw::FontStatus::kOk);
      for (std::size_t step = 0; step < ink.size(); ++step) {
        if (step != 0) {
          trial.Go(step == 2 ? core::Button::kUp : core::Button::kDown);
        }
        while (source.WorkWaiting()) {
          source.Step();
        }
        const bn::trials::MixedPage page(trial.viewer->Glyphs(), fonts, source);
        ASSERT_GT(page.runtime, 0U);
        ASSERT_EQ(page.failed, 0U);
        EXPECT_EQ(page.installed, 0U);
        if (mode == Mode::kFlash) {
          const auto label = "px" + std::to_string(size) + "_" + std::to_string(step) + "_";
          const auto first = trial.viewer->First();
          const auto next = trial.viewer->Next();
          const auto illustration = bn::trials::MixedPage::Illustration(trial.viewer->Pictures());
          if (!illustration) {
            FAIL() << "Missing illustration checksum";
          }
          RecordProperty(label + "first", std::to_string(first.block) + "+" + std::to_string(first.into));
          RecordProperty(label + "next", std::to_string(next.block) + "+" + std::to_string(next.into));
          RecordProperty(label + "illustration", std::to_string(*illustration));
          RecordProperty(label + "placements", std::to_string(page.placements));
          RecordProperty(label + "pictures", std::to_string(page.pictures));
          RecordProperty(label + "unique", std::to_string(source.pictures.Count()));
          EXPECT_EQ(source.pictures.ExtraHandles(), 0U);
          RecordProperty(label + "runtime", std::to_string(page.runtime));
          ink[step] = page.pictures;
          placements[step] = page.placements;
          EXPECT_EQ(source.pictures.SpillBytes(), 0U);
        } else {
          EXPECT_EQ(page.pictures, ink[step]);
          EXPECT_EQ(page.placements, placements[step]);
          if (many && step % 2 == 0) {
            EXPECT_GT(source.pictures.ExtraHandles(), 0U);
            EXPECT_GT(source.pictures.HandleBytes(), 0U);
          } else {
            EXPECT_EQ(source.pictures.HandleBytes(), 0U);
          }
          if (step == 0 && (many || sizeof(void*) == 8 || size == 38)) {
            EXPECT_GT(source.pictures.SpillBytes(), 0U);
          }
        }
        if (source.preferBody && many && step % 2 == 1) {
          EXPECT_EQ(source.pictures.Count(), 24U);
          EXPECT_EQ(source.pictures.Reused(), source.pictures.Count());
        }
        if (warm) {
          EXPECT_EQ(source.drawOpens, 0U);
          EXPECT_EQ(source.saved, 0U);
        }
        if (mode == Mode::kCold && step == 0) {
          EXPECT_EQ(source.saved, source.pictures.Count());
          if (many) {
            EXPECT_EQ(source.batches, 3U);
            EXPECT_EQ(source.opens, 6U);
            EXPECT_GT(metrics.Count(), bn::fonts::MetricCache::kCapacity);
            RecordProperty("large_page_metrics", metrics.Count());
            ASSERT_TRUE(metrics.Save(storage, "/metrics"));
          }
        }
        if (many && warm) {
          EXPECT_EQ(source.opens, 0U);
          EXPECT_FALSE(metrics.Pending());
        }
      }
      trial.Stop();
    }
  }
}

TEST(FontReader, SharesMeasurementsAcrossBooksAndSizeChanges) {
  using Cache = bn::fonts::MetricCache;
  using enum draw::FaceRole;
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  core::MemoryByteMap map(pack, 65536, 30);
  // On a 64-bit host, the page at 32 pixels does not fit in the smallest
  // profile without flash. The test compares measurements, so bitmaps can come
  // from flash.
  core::MemoryNorFlash flash(std::span<std::uint8_t>(pack).subspan(draw::BuiltinFace::kStoreAt));
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
  const auto pictures = ReadBytes(BN_TEST_PICTURES_BOOK);
  const auto scaled = ReadBytes(BN_TEST_SCALED_BOOK);
  struct Visit {
    draw::FaceRole kind{};
    std::uint16_t size{};
    bool other = false;
  };
  constexpr Visit kVisits[] = {{kSerif, 31}, {kSans, 31},        {kSerif, 31}, {kSans, 31},  {kSerif, 28},
                               {kSerif, 31}, {kSerif, 31, true}, {kSerif, 31}, {kSerif, 29}, {kSerif, 31},
                               {kSerif, 30}, {kSerif, 31},       {kSerif, 32}, {kSerif, 31}};
  std::array<std::uint32_t, std::size(kVisits)> placements{};
  std::array<std::uint32_t, std::size(kVisits)> pixels{};
  struct Mode {
    Cache::Policy policy{};
    bool bySize = false;
  };
  constexpr Mode kModes[] = {{Cache::Policy::kOriginalLimit},
                             {Cache::Policy::kFifo},
                             {Cache::Policy::kSecondChance},
                             {Cache::Policy::kFifo, true}};
  for (const auto [policy, bySize] : kModes) {
    test::FakeStorage card;
    ASSERT_EQ(card.Start(), core::StorageStatus::kOk);
    const auto mode = bySize ? "bySize" : "policy" + std::to_string(std::to_underlying(policy));
    std::size_t step = 0;
    for (const auto& visit : kVisits) {
      const auto label = mode + "_visit" + std::to_string(step);
      SCOPED_TRACE(label);
      std::array<std::uint8_t, Cache::kBytes> bytes{};
      Cache cache(bytes, policy, bySize ? visit.size : std::uint16_t{0});
      const auto path = bySize ? "/m" + std::to_string(visit.size) + ".bin" : "/metrics";
      const auto present = bySize ? card.Has(path) : step != 0;
      ASSERT_EQ(cache.Load(card, path), present);
      BookRuns source(map, store, library);
      source.metrics = &cache;
      Fixture trial;
      ASSERT_NO_FATAL_FAILURE(
          OpenRuntimeBook(trial, source, pack, visit.other ? scaled : pictures, visit.kind, visit.size));
      draw::FontImage fonts;
      ASSERT_EQ(fonts.Open(trial.image), draw::FontStatus::kOk);
      const bn::trials::MixedPage page(trial.viewer->Glyphs(), fonts, source);
      EXPECT_EQ(page.failed, 0U);
      ASSERT_GT(page.runtime, 0U);
      if (policy == Cache::Policy::kOriginalLimit) {
        placements[step] = page.placements;
        pixels[step] = page.pictures;
      } else {
        EXPECT_EQ(placements[step], page.placements);
        EXPECT_EQ(pixels[step], page.pictures);
      }
      if (step == 2 || step == 3) {
        EXPECT_EQ(source.opens == 0, policy != Cache::Policy::kOriginalLimit);
      }
      if (visit.other) {
        // The first book uses every glyph of the second.
        EXPECT_EQ(source.opens, 0U);
        EXPECT_GT(source.cached, 0U);
      }
      if (visit.size == 28) {
        RecordProperty(label + "_placements", std::to_string(page.placements));
        RecordProperty(label + "_pictures", std::to_string(page.pictures));
      }
      RecordProperty(label + "_opens", std::to_string(source.opens));
      RecordProperty(label + "_count", std::to_string(cache.Count()));
      if (bySize && step >= 2 && visit.size == 31) {
        EXPECT_EQ(source.opens, 0U);
        EXPECT_FALSE(cache.Pending());
      }
      EXPECT_EQ(cache.Save(card, path), source.opens != 0);
      trial.Stop();
      ++step;
    }
    RecordProperty(mode + "_reads", std::to_string(card.reads.size()));
    RecordProperty(mode + "_writes", std::to_string(card.written.size()));
    if (policy == Cache::Policy::kFifo) {
      // With one file for each size, only the first visit to each of the five
      // sizes and the first change of family add measurements.
      EXPECT_EQ(card.reads.size(), std::size(kVisits) - (bySize ? 5U : 1U));
      EXPECT_EQ(card.written.size(), bySize ? 6U : 9U);
      for (const auto& calls : {&card.reads, &card.written}) {
        for (const auto& call : *calls) {
          EXPECT_GE(call.size, 68U + 12U);
          EXPECT_LE(call.size, Cache::kBytes);
          EXPECT_EQ((call.size - 68U) % 12U, 0U);
        }
      }
    }
  }
}

enum class RunBook : std::uint8_t {
  kFamilies,
  kStyles,
  kScaled,
  kPictures,
  kPicturesInRam,
  kHot,
  kHotInRam,
  kCard,
  kMetrics,
  kSplit
};

void RecordRunPage(const std::string& label, const reader::BookViewer& viewer, const bn::trials::MixedPage& report) {
  const auto here = viewer.First();
  const auto next = viewer.Next();
  testing::Test::RecordProperty(label + "_first", std::to_string(here.block) + "+" + std::to_string(here.into));
  testing::Test::RecordProperty(label + "_next", std::to_string(next.block) + "+" + std::to_string(next.into));
  testing::Test::RecordProperty(label + "_runtime", std::to_string(report.runtime));
  testing::Test::RecordProperty(label + "_installed", std::to_string(report.installed));
  testing::Test::RecordProperty(label + "_placements", std::to_string(report.placements));
  testing::Test::RecordProperty(label + "_pictures", std::to_string(report.pictures));
}

void CompareBookRuns(RunBook sample, std::size_t psram = 0,
                     bn::fonts::CardGlyphs::Reads reads = bn::fonts::CardGlyphs::Reads::kSeparate, bool a4 = false) {
  const bool styles = sample == RunBook::kStyles;
  const bool scaled = !styles && sample != RunBook::kFamilies;
  const bool useMetrics = sample == RunBook::kMetrics || sample == RunBook::kSplit;
  const bool useCard = useMetrics || sample == RunBook::kCard;
  const bool hot = useCard || sample == RunBook::kHot || sample == RunBook::kHotInRam;
  const bool flashClosed = useCard || sample == RunBook::kPicturesInRam || sample == RunBook::kHotInRam;
  const bool crowded = hot || flashClosed || sample == RunBook::kPictures;
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  core::MemoryByteMap map(pack, 65536, 30);
  core::MemoryNorFlash flash(std::span<std::uint8_t>(pack).subspan(draw::BuiltinFace::kStoreAt));
  const auto book =
      ReadBytes(styles ? BN_TEST_STYLES_BOOK
                       : (crowded ? BN_TEST_PICTURES_BOOK : (scaled ? BN_TEST_SCALED_BOOK : BN_TEST_RUNS_BOOK)));
  const std::uint16_t bodySize = scaled ? 31 : 30;
  ASSERT_FALSE(book.empty());
  for (const auto kind : {draw::FaceRole::kSerif, draw::FaceRole::kSans}) {
    SCOPED_TRACE(static_cast<int>(kind));
    draw::GlyphStore store;
    if (!flashClosed) {
      ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
    }
    std::unique_ptr<BookRuns> source;
    Fixture control;
    Fixture trial;
    for (auto* fixture : {&control, &trial}) {
      fixture->image.assign(pack.begin(), pack.begin() + draw::BuiltinFace::kImageLimit);
      if (a4) {
        fixture->display.Resize({.width = 552, .height = 768, .cornerRadius = 64});
        fixture->pixelsPerInch = 238;
      } else {
        fixture->display.Resize({.width = 480, .height = 800});
      }
      fixture->margin = reader::kBookMargin;
      fixture->storage.Put(Fixture::EpubOf("book"), book);
      const auto made = core::MakeDirectories(fixture->storage, reader::kReaderFolder);
      ASSERT_TRUE(made == core::StorageStatus::kOk || made == core::StorageStatus::kExists);
      reader::ReaderSettings settings;
      settings.kind = kind;
      settings.bodySize = {bodySize, fixture->pixelsPerInch};
      reader::SettingsFile file(fixture->storage);
      ASSERT_EQ(file.Write(reader::kSettingsPath, settings), core::SlotStatus::kOk);
    }
    // Only the control can use installed glyphs for the book. The other viewer
    // uses the real partition and its table of families.
    trial.image = ReadBytes(BN_RUNTIME_PACK);
    ASSERT_EQ(trial.image.size(), draw::BuiltinFace::kPartitionBytes);
    if (scaled) {
      control.image = ReadBytes(BN_TEST_SCALED_IMAGE);
      ASSERT_FALSE(control.image.empty());
    }
    std::array<std::uint8_t, bn::fonts::CardGlyphs::kScratch> scratch{};
    std::array<std::uint8_t, bn::fonts::MetricCache::kBytes> metricBytes{};
    bn::fonts::MetricCache metrics(metricBytes);
    bn::fonts::CardGlyphs::IndexCache index;
    bn::fonts::CardGlyphs card(trial.storage, "/glyphs", scratch, bn::fonts::CardGlyphs::kDefaultLimit, &index);
    const auto start = [&] {
      control.StartAgain();
      source = std::make_unique<BookRuns>(map, store, library);
      if (useMetrics) {
        metricBytes.fill(0);
        EXPECT_EQ(metrics.Load(trial.storage, "/metrics"), trial.storage.Has("/metrics"));
        source->metrics = &metrics;
      }
      source->reads = reads;
      if (sample == RunBook::kSplit) {
        source->growth = bn::fonts::CardGlyphs::Growth::kOnCollision;
      }
      source->card = useCard ? &card : nullptr;
      if (useCard) {
        index.Configure(bn::fonts::FontBudget::ForPsram(psram).CardIndexPages());
      }
      source->runs.Configure(psram);
      if (hot) {
        source->retention = bn::fonts::PageGlyphs::Retention::kAcrossPages;
      }
      trial.runFaces = &source->runs;
      trial.runPictureBytes = source->runs.PageBytes();
      trial.Start();
      source->viewer = trial.viewer;
      EXPECT_EQ(trial.viewer->BitmapBytes().size(), reader::BookViewer::kBitmapBytes - trial.runPictureBytes);
      trial.switcher->UseGlyphSource(*source);
      trial.Settle();
    };
    draw::FontImage fonts;
    ASSERT_EQ(fonts.Open(trial.image), draw::FontStatus::kOk);
    for (std::size_t i = 0; i < fonts.Faces(); ++i) {
      const auto role = fonts.FaceAt(i).Role();
      ASSERT_TRUE(role == draw::FaceRole::kUi || role == draw::FaceRole::kFallback);
    }
    EXPECT_EQ(draw::FontCatalog(fonts).Name({kind}), kind == draw::FaceRole::kSerif ? "Noto Serif" : "Noto Sans");
    unsigned step = 0;
    const auto check = [&](bool first) {
      ASSERT_NO_FATAL_FAILURE(CompareRuntimePage(control, trial, *source));
      EXPECT_TRUE(control.viewer->Setting().LayoutChecksum());
      const auto identity = trial.viewer->Setting().LayoutChecksum();
      ASSERT_TRUE(identity);
      EXPECT_NE(identity, fonts.LayoutChecksum());
      EXPECT_EQ(identity, source->runs.LayoutChecksum(*fonts.LayoutChecksum()));
      ASSERT_EQ(trial.viewer->Size(), bodySize);
      const auto page = trial.viewer->Glyphs();
      const bn::trials::MixedPage report(page, fonts, *source);
      EXPECT_EQ(report.failed, 0U);
      EXPECT_EQ(report.installed, 0U);
      EXPECT_GT(report.runtime, 0U);
      const auto& pictures = source->pictures;
      const auto illustration = bn::trials::MixedPage::Illustration(trial.viewer->Pictures());
      ASSERT_TRUE(illustration);
      EXPECT_EQ(*illustration != 0, crowded && first);
      EXPECT_EQ(illustration, bn::trials::MixedPage::Illustration(control.viewer->Pictures()));
      EXPECT_EQ(pictures.RamCount(), flashClosed || hot ? pictures.Count() : 0U);
      if (!hot || step == 0 || step == 4) {
        EXPECT_EQ(pictures.Reused(), 0U);
      } else if (step == 5) {
        // Since the restart, the viewer has shown only page two.
        EXPECT_GT(pictures.Reused(), 0U);
        EXPECT_LT(pictures.Reused(), pictures.Count());
      } else {
        EXPECT_EQ(pictures.Reused(), pictures.Count());
        EXPECT_EQ(pictures.Totals().drawn, 0U);
      }
      unsigned small = 0;
      unsigned distinct = 0;
      for (std::size_t i = 0; i < pictures.Count(); ++i) {
        if (pictures.RoleAt(i) == kind && pictures.SizeAt(i) == bodySize) {
          ++distinct;
        }
      }
      if (crowded && first) {
        EXPECT_GT(distinct, bn::fonts::RuntimeSelection::kCapacity);
      }
      std::array<unsigned, 3> roles{};
      for (const auto& glyph : page) {
        ASSERT_EQ(glyph.kind, Placed::Kind::kStored);
        ASSERT_LT(glyph.picture, pictures.Count());
        const auto role = pictures.RoleAt(glyph.picture);
        ++roles[std::to_underlying(role)];
        const auto pixels = pictures.SizeAt(glyph.picture);
        if (crowded && first && role == kind && pixels == 25) {
          ++small;
        } else {
          ASSERT_EQ(pixels, !scaled || role == kind ? bodySize : (role == draw::FaceRole::kMono ? 37 : 26));
        }
      }
      EXPECT_EQ(small > 0, crowded && first);
      const auto body = std::to_underlying(kind);
      EXPECT_GT(roles[body], 100U);
      EXPECT_EQ(roles[1U - body], first ? (styles ? 12U : 6U) : 0U);
      EXPECT_EQ(roles[2], first ? 6U : 0U);
      const auto label = std::string(kind == draw::FaceRole::kSerif ? "serif" : "sans") + std::to_string(++step);
      RecordRunPage(label, *trial.viewer, report);
      testing::Test::RecordProperty(label + "_illustration", std::to_string(*illustration));
    };
    const auto turn = [&](core::Button button) {
      control.Go(button);
      trial.Go(button);
      check(button == core::Button::kUp);
    };
    start();
    ASSERT_NO_FATAL_FAILURE(check(true));
    if (styles) {
      // Four styles of the serif and the sans, and the regular monospace.
      EXPECT_GE(source->opens, 9U);
      if (kind == draw::FaceRole::kSerif) {
        EXPECT_EQ(source->drawOpens, 9U);
      }
    } else if (crowded) {
      // At most five selections for the layout, and five for the placement.
      EXPECT_LE(source->opens, psram != 0 ? 5U : 10U);
    } else {
      EXPECT_EQ(source->opens, 3U);
    }
    EXPECT_GT(source->drawn, 0U);
    if (useCard) {
      // Finish the background work, which the simulated panel does not start.
      while (source->WorkWaiting()) {
        source->Step();
      }
      EXPECT_EQ(source->saved, 64U);
      if (sample == RunBook::kSplit) {
        testing::Test::RecordProperty(kind == draw::FaceRole::kSerif ? "serif_splits" : "sans_splits", source->splits);
        EXPECT_GT(source->splits, 0U);
      }
    }
    if (useMetrics) {
      EXPECT_LE(source->opens, 5U);
      EXPECT_GT(source->cached, 0U);
      ASSERT_TRUE(metrics.Save(trial.storage, "/metrics"));
    }
    const auto measurements = source->opens;
    const auto openingDraws = source->drawn;
    const auto openingOpens = source->drawOpens;
    ASSERT_NO_FATAL_FAILURE(turn(core::Button::kDown));
    if (hot) {
      // The second family can read the first's six monospace glyphs from flash.
      // Neither opens a font file again to draw.
      EXPECT_EQ(openingDraws, flashClosed || kind == draw::FaceRole::kSerif ? 64U : 58U);
      EXPECT_EQ(source->drawn, openingDraws);
      EXPECT_EQ(source->drawOpens, openingOpens);
    }
    const auto where = trial.Where();
    ASSERT_GT(trial.viewer->First().into, 0U);
    ASSERT_NO_FATAL_FAILURE(turn(core::Button::kUp));
    ASSERT_NO_FATAL_FAILURE(turn(core::Button::kDown));
    for (auto* fixture : {&control, &trial}) {
      fixture->Wait(reader::BookViewer::kSaveAfterUs + 20000);
      ASSERT_EQ(fixture->LeftAt("book"), where);
    }
    if (useMetrics) {
      EXPECT_EQ(source->opens, measurements);
      EXPECT_FALSE(metrics.Pending());
    }
    if (psram != 0) {
      EXPECT_EQ(source->opens, measurements);
      EXPECT_EQ(trial.runPictureBytes, 0U);
    }
    trial.Stop();
    source.reset();
    EXPECT_EQ(map.MappedBytes(), 0U);
    store.Close();
    if (!flashClosed) {
      ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
    }
    start();
    ASSERT_NO_FATAL_FAILURE(check(false));
    if (useCard) {
      EXPECT_EQ(source->loaded.joined > 0, reads == bn::fonts::CardGlyphs::Reads::kJoined);
    }
    EXPECT_EQ(trial.Where(), where);
    ASSERT_NO_FATAL_FAILURE(turn(core::Button::kUp));
    ASSERT_NO_FATAL_FAILURE(turn(core::Button::kDown));
    EXPECT_EQ(source->drawn != 0, flashClosed && !useCard);
    if (useMetrics) {
      EXPECT_EQ(source->opens, 0U);
      EXPECT_GT(source->cached, 0U);
      EXPECT_FALSE(metrics.Pending());
    }
    if (useCard) {
      EXPECT_EQ(source->drawOpens, 0U);
      EXPECT_EQ(source->saved, 0U);
      EXPECT_GT(source->loaded.hits, 0U);
    }
    if (scaled && !crowded) {
      // Change the size in the Text menu. All three slots change, and then the
      // first size must return.
      for (auto* fixture : {&control, &trial}) {
        fixture->Go(core::Button::kUp);
      }
      const auto original = trial.viewer->Next();
      ASSERT_TRUE(control.ChooseText("Size", "3 of 8"));
      ASSERT_TRUE(trial.Choose({"Text"}, true));
      trial.Go(core::Button::kDown);
      trial.Go(core::Button::kLeft);
      EXPECT_EQ(trial.viewer->Size(), 30);
      while (trial.viewer->MenuOpen()) {
        trial.Go(core::Button::kBack);
      }
      ASSERT_NO_FATAL_FAILURE(CompareRuntimePage(control, trial, *source));
      EXPECT_NE(trial.viewer->Next(), original);
      ASSERT_TRUE(control.ChooseText("Size", "4 of 8"));
      ASSERT_TRUE(trial.ChooseText("Size", "31 px"));
      ASSERT_NO_FATAL_FAILURE(CompareRuntimePage(control, trial, *source));
      EXPECT_EQ(trial.viewer->Next(), original);
    }
  }
}

void CheckSizeLimits(bool filesOnly, bool symbols = false);

TEST(FontReader, KeepsInstalledFallbackBetweenRuntimeRunsAtBothSizeLimits) { CheckSizeLimits(false); }

TEST(FontReader, ClampsCssSizesAndRendersBoldMonoWithoutInstalledReadingFaces) { CheckSizeLimits(true); }

TEST(FontReader, RendersSymbolsAtBothSizeLimitsAcrossTurnsAndResume) { CheckSizeLimits(true, true); }

void CheckSizeLimits(bool filesOnly, bool symbols) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> close(library, FT_Done_FreeType);
  auto pack = ReadBytes(BN_TEST_PACK);
  ASSERT_EQ(pack.size(), draw::BuiltinFace::kPartitionBytes);
  const auto book = ReadBytes(symbols ? BN_TEST_SYMBOLS_BOOK : BN_TEST_EDGES_BOOK);
  const auto installed = ReadBytes(filesOnly ? BN_RUNTIME_PACK : BN_TEST_EDGES_IMAGE);
  ASSERT_FALSE(book.empty());
  draw::FontImage fonts;
  ASSERT_EQ(fonts.Open(installed), draw::FontStatus::kOk);
  // The map has room for the three plans and one font file.
  core::MemoryByteMap map(pack, 65536, symbols ? 22 : 17);
  core::MemoryNorFlash flash(std::span<std::uint8_t>(pack).subspan(draw::BuiltinFace::kStoreAt));
  using draw::FaceRole;
  for (const auto size : std::array<std::uint16_t, 2>{22, 38}) {
    for (const auto kind : {FaceRole::kSerif, FaceRole::kSans}) {
      const auto label = std::string(kind == FaceRole::kSerif ? "serif" : "sans") + std::to_string(size);
      SCOPED_TRACE(label);
      Fixture trial;
      trial.image = installed;
      trial.display.Resize({.width = 480, .height = 800});
      trial.margin = reader::kBookMargin;
      trial.storage.Put(Fixture::EpubOf("book"), book);
      const auto made = core::MakeDirectories(trial.storage, reader::kReaderFolder);
      ASSERT_TRUE(made == core::StorageStatus::kOk || made == core::StorageStatus::kExists);
      reader::ReaderSettings settings;
      settings.kind = kind;
      settings.bodySize = {size, trial.pixelsPerInch};
      reader::SettingsFile file(trial.storage);
      ASSERT_EQ(file.Write(reader::kSettingsPath, settings), core::SlotStatus::kOk);

      std::array<std::uint8_t, bn::fonts::MetricCache::kWideBytes> bytes{};
      bn::fonts::MetricCache metrics(bytes, bn::fonts::MetricCache::Policy::kFifo, size);
      metrics.Clear();
      std::array<std::uint32_t, 2> ink{};
      std::array<std::uint32_t, 2> positions{};
      std::string saved;
      unsigned step = 0;
      for (const bool resume : {false, true}) {
        draw::GlyphStore store;
        ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
        BookRuns source(map, store, library);
        source.metrics = &metrics;
        source.retention = bn::fonts::PageGlyphs::Retention::kAcrossPages;
        trial.runFaces = &source.runs;
        trial.runPictureBytes = source.runs.PageBytes();
        trial.Start();
        source.viewer = trial.viewer;
        trial.switcher->UseGlyphSource(source);
        trial.Settle();
        if (resume) {
          ASSERT_EQ(trial.Where(), saved);
        }
        const auto firstTurn = resume ? 1U : 0U;
        for (auto turn = firstTurn; turn < 4; ++turn) {
          if (turn != firstTurn) {
            trial.Go(turn == 2 ? core::Button::kUp : core::Button::kDown);
          }
          ASSERT_EQ(trial.viewer->Size(), size);
          const auto page = trial.viewer->Glyphs();
          const bn::trials::MixedPage report(page, fonts, source);
          ASSERT_EQ(report.failed, 0U);
          ASSERT_GT(report.runtime, 0U);
          const auto index = turn % 2;
          ASSERT_EQ(report.installed, index == 0 && !filesOnly ? 2U : 0U);
          if (index == 0) {
            // Only the run with installed fonts uses installed bitmaps for the
            // letters whose size is outside 18 to 47 pixels.
            ASSERT_GE(page.size(), 17U);
            const auto edge = size == 22 ? 0U : 6U;
            for (const auto i : {edge, edge + 1, 10U, 11U}) {
              const auto& g = page[i];
              const bool mono = i == 10 || i == 11;
              if (filesOnly || mono) {
                ASSERT_EQ(g.kind, Placed::Kind::kStored) << i;
                EXPECT_EQ(source.pictures.RoleAt(g.picture), mono ? FaceRole::kMono : kind);
                EXPECT_EQ(source.pictures.SizeAt(g.picture), mono ? size : (size == 22 ? 18 : 47));
                continue;
              }
              ASSERT_EQ(g.kind, Placed::Kind::kGlyph) << i;
              const auto face = fonts.FaceForPicture(g.picture, draw::PictureBytes(g.width, g.height));
              EXPECT_EQ(face.Role(), kind);
              EXPECT_EQ(face.Style(), 0);
              EXPECT_EQ(face.Size(), size == 22 ? 22 : 34);
              constexpr std::u32string_view kLetters = U"abcdefgh12ZX34AV";
              draw::Glyph expected;
              ASSERT_TRUE(face.Find(kLetters[i], expected));
              EXPECT_EQ(g.picture, expected.pictureAt);
            }
            // The mixed letters, including one outside the Basic Multilingual
            // Plane, have the size of the body text.
            ASSERT_GE(page.size(), 29U);
            for (const auto& g : page.subspan(16, 8)) {
              ASSERT_EQ(g.kind, Placed::Kind::kStored);
              EXPECT_EQ(source.pictures.SizeAt(g.picture), size);
              EXPECT_EQ(source.pictures.RoleAt(g.picture), kind);
            }
            for (std::size_t i = 24; i < 29; ++i) {
              ASSERT_EQ(page[i].kind, Placed::Kind::kStored);
              EXPECT_EQ(source.pictures.SizeAt(page[i].picture), size);
              EXPECT_EQ(source.pictures.RoleAt(page[i].picture), i == 24 || i == 26 ? kind : FaceRole::kMono);
            }
            if (symbols) {
              std::size_t count = 0;
              for (const auto& g : page) {
                if (g.kind == Placed::Kind::kStored && source.pictures.RoleAt(g.picture) == FaceRole::kFallback) {
                  ++count;
                  EXPECT_EQ(source.pictures.SizeAt(g.picture), size);
                }
              }
              EXPECT_EQ(count, 8U);
            }
            ASSERT_EQ(page[2].kind, Placed::Kind::kStored);
            ASSERT_EQ(page[4].kind, Placed::Kind::kStored);
            EXPECT_EQ(source.pictures.SizeAt(page[2].picture), size == 22 ? 18 : 31);
            EXPECT_EQ(source.pictures.SizeAt(page[4].picture), size == 22 ? 27 : 47);
            ASSERT_EQ(page[12].kind, Placed::Kind::kStored);
            EXPECT_EQ(source.pictures.RoleAt(page[12].picture), FaceRole::kMono);
          }
          if (!resume && turn < 2) {
            ink[index] = report.pictures;
            positions[index] = report.placements;
          }
          EXPECT_EQ(report.pictures, ink[index]);
          EXPECT_EQ(report.placements, positions[index]);
          RecordRunPage(label + "_" + std::to_string(++step), *trial.viewer, report);
        }
        if (resume) {
          EXPECT_EQ(source.opens, 0U);
          EXPECT_EQ(source.drawOpens, 0U);
        }
        saved = trial.Where();
        ASSERT_GT(trial.viewer->First().into, 0U);
        trial.Wait(reader::BookViewer::kSaveAfterUs + 20000);
        ASSERT_EQ(trial.LeftAt("book"), saved);
        trial.Stop();
      }
      EXPECT_EQ(map.MappedBytes(), 0U);
    }
  }
}

TEST(FontReader, TurnsAndResumesWithEveryBuiltInStyle) { CompareBookRuns(RunBook::kStyles); }

TEST(FontReader, ResolvesBookRunsAcrossFamiliesAndReopensWithOnlyPictureHits) { CompareBookRuns(RunBook::kFamilies); }

TEST(FontReader, KeepsFourSizesAcrossTurnsAndResume) { CompareBookRuns(RunBook::kPictures); }
TEST(FontReader, KeepsFourSizesWithoutFlash) { CompareBookRuns(RunBook::kPicturesInRam); }

TEST(FontReader, RestoresFourSizesFromCardWithPsram) { CompareBookRuns(RunBook::kCard, 8388608); }
TEST(FontReader, RestoresFourSizesFromCardWithoutFlash) { CompareBookRuns(RunBook::kCard); }

TEST(FontReader, RestoresMeasurementsAndPicturesAcrossTurnsAndResume) {
  CompareBookRuns(RunBook::kMetrics, 0, bn::fonts::CardGlyphs::Reads::kJoined);
}

TEST(FontReader, RestoresPicturesAfterSplittingTheDirectory) {
  CompareBookRuns(RunBook::kSplit, 0, bn::fonts::CardGlyphs::Reads::kJoined);
}

TEST(FontReader, JoinsCardReadsOnX4) { CompareBookRuns(RunBook::kCard, 0, bn::fonts::CardGlyphs::Reads::kJoined); }

TEST(FontReader, JoinsCardReadsOnA4) {
  CompareBookRuns(RunBook::kCard, 8388608, bn::fonts::CardGlyphs::Reads::kJoined, true);
}

TEST(FontReader, ReusesFourSizesWithIndependentPsramStorage) { CompareBookRuns(RunBook::kHotInRam, 8388608); }

TEST(FontReader, ReusesFourSizesAcrossTurnsAndReloadsFlashOnResume) { CompareBookRuns(RunBook::kHot); }
TEST(FontReader, ReusesFourSizesAcrossTurnsWithoutFlash) { CompareBookRuns(RunBook::kHotInRam); }

TEST(FontReader, ScalesMixedFamiliesWithoutInstalledSizesAndResumes) { CompareBookRuns(RunBook::kScaled); }

class MixedSource final : public ui::GlyphPanel::GlyphSource, public bn::trials::DemandSizes::Worker {
 public:
  MixedSource(FT_Face face, draw::GlyphStore& store, std::size_t count)
      : faces(count), runtime(faces), face_(face), store_(store) {}

  void MeasureSize(bn::fonts::RuntimeFace& selection, std::uint16_t pixels,
                   std::span<std::uint8_t> remaining) noexcept override {
    ASSERT_NE(decoder, nullptr);
    ASSERT_TRUE(decoder->ReleaseDecoderMemory());
    measured.push_back(pixels);
    EXPECT_TRUE(selection.Measure(face_, sample, work, remaining, pixels));
  }

  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) noexcept override { return runtime.Handle(glyph); }

  void Resolve(const draw::FontImage&, std::span<Placed> page) noexcept override {
    runtime.Begin();
    for (const auto& placed : page) {
      if (placed.kind == Placed::Kind::kStored) {
        ASSERT_TRUE(runtime.Request(placed.picture, store_));
      }
    }
    if (runtime.Totals().misses != 0) {
      if (decoder) {
        ASSERT_TRUE(decoder->ReleaseDecoderMemory());
      }
      ASSERT_TRUE(runtime.Draw(face_, store_, work));
    }
    const auto counts = runtime.Totals();
    drawn += counts.drawn;
    hits += counts.hits;
  }

  std::span<const std::uint8_t> Picture(std::uint32_t handle) const noexcept override {
    return runtime.PictureAt(handle);
  }

  std::array<std::uint8_t, bn::fonts::FontBudget::kSmallTableBytes> storage{};
  bn::fonts::RuntimeSelection sample;
  std::vector<bn::fonts::RuntimeFace> faces;
  bn::trials::RuntimeSizes runtime;
  reader::PagePictures* decoder = nullptr;
  std::optional<bn::trials::DemandSizes> demand;
  std::vector<std::uint16_t> measured;
  bn::fonts::RuntimeFace::Work work;
  unsigned drawn = 0;
  unsigned hits = 0;

 private:
  FT_Face face_;
  draw::GlyphStore& store_;
};

// Restarts at the same saved line with new tables in each run. The glyph store
// does not depend on the seed for a single size.
void ComparePageSeed(Fixture& control, Fixture& trial, MixedSource& source, draw::GlyphStore& store,
                     core::MemoryNorFlash& flash, std::uint16_t visible) {
  using Demand = bn::trials::DemandSizes;
  const auto where = trial.Where();
  const auto shown = trial.display.shownLevels;
  const auto body = trial.viewer->Size();
  std::array<std::uint8_t, bn::fonts::RuntimeFace::kMaxSeedBytes> saved{};
  if (!source.demand) {
    FAIL() << "The page seed comparison needs on-demand sizes";
  }
  const auto bytes = source.demand->SavePageSeed(saved);
  ASSERT_GT(bytes, 4U);
  const auto seed = std::span(saved).first(bytes);
  EXPECT_EQ(source.demand->SavePageSeed(seed.first(bytes - 1)), 0U);
  testing::Test::RecordProperty("page_seed_bytes", std::to_string(bytes));
  testing::Test::RecordProperty("page_seed_px", visible);
  const auto fixed = ReadBytes(BN_TEST_BODY_SEED);
  ASSERT_FALSE(fixed.empty());

  struct Run {
    std::string name;
    std::span<const std::uint8_t> page;
    bool hit = false;
    bool fixed = false;
    bool cold = false;
  };
  const auto run = [&](const Run& policy) {
    SCOPED_TRACE(policy.name);
    trial.Stop();
    if (policy.cold) {
      ASSERT_NO_FATAL_FAILURE(ErasePictures(store));
    }
    store.Close();
    ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
    source.measured.clear();
    source.drawn = 0;
    for (auto& face : source.faces) {
      face.Reset();
    }
    source.storage.fill(0);
    auto& demand =
        source.demand.emplace(source, source.sample, std::span(source.faces).first<Demand::kSizes>(), source.storage);
    trial.paragraphFace = &demand;
    trial.Start();
    ASSERT_EQ(trial.viewer->Size(), body);
    source.decoder = &trial.viewer->Pictures();
    trial.switcher->UseGlyphSource(source);
    std::vector<std::uint16_t> missing{demand.SizeFor(body, 830), body, demand.SizeFor(body, 1230)};
    ASSERT_EQ(demand.RestorePageSeed(policy.page), policy.hit);
    if (policy.hit) {
      std::erase(missing, visible);
    }
    if (policy.fixed) {
      // The seed's size can also be a size from the style sheet, or be restored
      // already.
      ASSERT_EQ(demand.Seed(30, fixed), std::ranges::contains(missing, 30));
      std::erase(missing, 30);
    }
    ASSERT_TRUE(source.measured.empty());
    trial.Settle();
    ASSERT_NO_FATAL_FAILURE(CompareRuntimePage(control, trial, source));
    EXPECT_EQ(trial.Where(), where);
    EXPECT_EQ(trial.display.shownLevels, shown);
    EXPECT_EQ(source.drawn != 0, policy.cold);
    std::vector<std::uint16_t> measured;
    if (std::ranges::contains(missing, visible)) {
      measured.push_back(visible);
    }
    EXPECT_EQ(source.measured, measured);
    testing::Test::RecordProperty(policy.name + "_resume_measures", std::to_string(source.measured.size()));
    const auto before = source.measured.size();
    // A seed cannot replace a face that is in use, even if the seed is valid.
    EXPECT_FALSE(demand.RestorePageSeed(seed));
    trial.Go(core::Button::kUp);
    control.Go(core::Button::kUp);
    ASSERT_NO_FATAL_FAILURE(CompareRuntimePage(control, trial, source));
    EXPECT_EQ(trial.viewer->First().block, 0U);
    EXPECT_EQ(demand.SavePageSeed(saved), 0U);
    testing::Test::RecordProperty(policy.name + "_back_measures", std::to_string(source.measured.size() - before));
    EXPECT_TRUE(std::ranges::is_permutation(source.measured, missing));
    trial.Go(core::Button::kDown);
    control.Go(core::Button::kDown);
    ASSERT_NO_FATAL_FAILURE(CompareRuntimePage(control, trial, source));
    EXPECT_EQ(trial.Where(), where);
    EXPECT_EQ(source.measured.size(), missing.size());
    std::array<std::uint8_t, bn::fonts::RuntimeFace::kMaxSeedBytes> again{};
    ASSERT_EQ(demand.SavePageSeed(again), bytes);
    EXPECT_TRUE(std::ranges::equal(std::span(again).first(bytes), seed));
  };
  ASSERT_NO_FATAL_FAILURE(run({.name = "empty", .page = {}}));
  ASSERT_NO_FATAL_FAILURE(run({.name = "fixed", .page = {}, .fixed = true}));
  ASSERT_NO_FATAL_FAILURE(run({.name = "saved", .page = seed, .hit = true}));
  ASSERT_NO_FATAL_FAILURE(run({.name = "both", .page = seed, .hit = true, .fixed = true}));
  ASSERT_NO_FATAL_FAILURE(run({.name = "cold", .page = seed, .hit = true, .cold = true}));
  auto damaged = saved;
  damaged[bytes - 1] ^= 1U;
  ASSERT_NO_FATAL_FAILURE(run({.name = "damaged", .page = std::span(damaged).first(bytes)}));
}

void CheckMixedBook(std::uint16_t body, std::span<const std::uint16_t> pixels, bool onDemand = false,
                    std::span<const std::uint8_t> bodySeed = {}, const char* sizesBook = BN_TEST_SIZES_BOOK) {
  const bool scaled = pixels.size() > 1;
  std::string offline;
  for (const auto size : pixels) {
    offline += std::to_string(size) + " ";
  }
  if (!scaled) {
    offline = std::to_string(body) + " " + offline;
  }
  const auto bytes = ReadBytes(std::string(BN_TEST_NOTO_DIR) + "/NotoSerif-Regular.ttf");
  const auto data = ReadBytes(BN_TEST_READER_PLAN);
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, data));
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> closeLibrary(library, FT_Done_FreeType);
  FT_Face face = nullptr;
  ASSERT_EQ(FT_New_Memory_Face(library, bytes.data(), static_cast<FT_Long>(bytes.size()), 0, &face), 0);
  const std::unique_ptr<FT_FaceRec_, decltype(&FT_Done_Face)> closeFace(face, FT_Done_Face);

  std::vector<std::uint8_t> memory(8 * core::NorFlash::kSectorBytes, 0xff);
  core::MemoryNorFlash flash(memory);
  draw::GlyphStore store;
  std::unique_ptr<MixedSource> source;
  Fixture control;
  Fixture trial;
  trial.giveUpMemory = onDemand;
  for (auto* fixture : {&control, &trial}) {
    const std::string sizes = fixture == &control ? offline : std::to_string(body);
    const auto built = font_tool::BuildImage(font_tool::ReadPreset(
        "sizes " + sizes + "\ncharacters U+0020-U+007E U+00E9 U+2010\nserif regular NotoSerif-Regular.ttf\n",
        BN_TEST_NOTO_DIR));
    ASSERT_TRUE(built.ok) << built.error;
    fixture->image = built.image;
    fixture->display.Resize({.width = 480, .height = 800});
    fixture->margin = reader::kBookMargin;
    const auto book = ReadBytes(scaled ? sizesBook : (fixture == &control ? BN_TEST_CONTROL_BOOK : BN_TEST_MIXED_BOOK));
    ASSERT_FALSE(book.empty());
    fixture->storage.Put(Fixture::EpubOf("book"), book);
    if (scaled) {
      // Both cards have the same preferred size. The source can supply 30
      // pixels even if another size is the only one installed.
      const auto made = core::MakeDirectories(fixture->storage, reader::kReaderFolder);
      ASSERT_TRUE(made == core::StorageStatus::kOk || made == core::StorageStatus::kExists);
      reader::ReaderSettings settings;
      settings.bodySize = {body, fixture->pixelsPerInch};
      reader::SettingsFile file(fixture->storage);
      ASSERT_EQ(file.Write(reader::kSettingsPath, settings), core::SlotStatus::kOk);
    }
  }
  const auto start = [&](bool reverse = false) {
    trial.Stop();
    store.Close();
    ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
    source = std::make_unique<MixedSource>(face, store, pixels.size());
    ASSERT_TRUE(source->sample.Select(plan, bn::trials::kRuntimeSample));
    if (onDemand) {
      constexpr auto kCount = bn::trials::DemandSizes::kSizes;
      ASSERT_EQ(pixels.size(), kCount);
      auto& demand = source->demand.emplace(*source, source->sample, std::span(source->faces).first<kCount>(),
                                            pixels.first<kCount>(), source->storage);
      if (!bodySeed.empty()) {
        ASSERT_TRUE(demand.Seed(body, bodySeed));
        EXPECT_EQ(source->faces[1].Tables().data(), bodySeed.data());
        EXPECT_TRUE(demand.For("office", body).Valid());
        EXPECT_FALSE(demand.Seed(body, bodySeed));
      }
      EXPECT_FALSE(demand.For("office", 17).Valid());
      EXPECT_FALSE(demand.For("office at the café", pixels[1]).Valid());
      EXPECT_FALSE(demand.For("office 9", pixels[2]).Valid());
      EXPECT_TRUE(source->measured.empty());
    } else {
      std::vector<std::uint16_t> order(pixels.begin(), pixels.end());
      if (reverse) {
        std::ranges::reverse(order);
      }
      ASSERT_TRUE(source->runtime.Measure(face, source->sample, source->work, source->storage, order));
      for (const auto size : pixels) {
        ASSERT_TRUE(source->runtime.For("office", size).Valid());
        EXPECT_FALSE(source->runtime.For("office at the café", size).Valid());
        EXPECT_FALSE(source->runtime.For("office 9", size).Valid());
        EXPECT_FALSE(source->runtime.For("office Ω", size).Valid());
      }
      EXPECT_FALSE(source->runtime.For("office", 17).Valid());
    }
    EXPECT_FALSE(source->runtime.Request(0xffffffffU, store));
    EXPECT_TRUE(source->runtime.PictureAt(0xffffffffU).empty());
    trial.Start();
    if (source->demand) {
      ASSERT_GT(trial.switcher->WorkspaceBytes(), 0U);
      source->decoder = &trial.viewer->Pictures();
      trial.viewer->UseParagraphFace(*source->demand);
    } else if (scaled) {
      trial.viewer->UseParagraphFace(source->runtime);
    } else {
      trial.viewer->UseParagraphFace(source->faces.front());
    }
    trial.switcher->UseGlyphSource(*source);
    trial.Settle();
    EXPECT_EQ(control.viewer->Size(), body);
    EXPECT_EQ(trial.viewer->Size(), body);
    EXPECT_EQ(trial.viewer->Setting().Steps().size(), 1U);
    CompareRuntimePage(control, trial, *source);
  };
  control.StartAgain();
  ASSERT_NO_FATAL_FAILURE(start());
  ASSERT_GE(test::viewer::PictureTop(trial, reader::kBookMargin, 40, 30), 0) << trial.AllLines();
  ASSERT_GT(source->drawn, 0U);
  const auto first = trial.display.shownLevels;
  // The whole paragraph with the é must come from the installed face, including
  // its ASCII letters. Check the face of every other line too.
  const auto page = trial.viewer->Glyphs();
  const auto lines = trial.viewer->Lines();
  const auto fallback = scaled ? 3U : 1U;
  const auto opening = scaled ? 4U : 3U;
  ASSERT_GE(lines.size(), opening);
  for (std::size_t i = 0; i < opening; ++i) {
    const auto top = reader::kBookMargin + lines[i].top;
    unsigned count = 0;
    for (const auto& placed : page) {
      if (placed.y >= static_cast<int>(top) && placed.y < static_cast<int>(top + lines[i].height)) {
        if (i == fallback) {
          EXPECT_EQ(placed.kind, Placed::Kind::kGlyph);
        } else {
          EXPECT_EQ(placed.kind, Placed::Kind::kStored);
          EXPECT_EQ(placed.picture / bn::fonts::kSelectionLimit, scaled ? i : 0U);
        }
        ++count;
      }
    }
    ASSERT_GT(count, 0U) << i;
  }
  draw::FontImage fonts;
  ASSERT_EQ(fonts.Open(trial.image), draw::FontStatus::kOk);
  const auto record = [&](const std::string& name, bool illustrated, const bn::trials::MixedPage& check) {
    EXPECT_EQ(check.failed, 0U);
    EXPECT_GT(check.runtime, 0U);
    EXPECT_EQ(check.installed != 0, illustrated);
    const auto picture = bn::trials::MixedPage::Illustration(trial.viewer->Pictures());
    ASSERT_TRUE(picture);
    EXPECT_EQ(*picture != 0, illustrated);
    const auto next = trial.viewer->Next();
    testing::Test::RecordProperty(name + "_next", std::to_string(next.block) + "+" + std::to_string(next.into));
    testing::Test::RecordProperty(name + "_installed", std::to_string(check.installed));
    testing::Test::RecordProperty(name + "_runtime", std::to_string(check.runtime));
    testing::Test::RecordProperty(name + "_placements", std::to_string(check.placements));
    testing::Test::RecordProperty(name + "_pictures", std::to_string(check.pictures));
    testing::Test::RecordProperty(name + "_illustration", std::to_string(*picture));
  };
  const bn::trials::MixedPage openingPage(trial.viewer->Glyphs(), fonts, *source);
  record("first", true, openingPage);
  std::size_t tables = 0;
  for (const auto& selection : source->faces) {
    tables += selection.Tables().size();
  }
  testing::Test::RecordProperty("table_bytes", std::to_string(tables));
  std::vector<std::uint16_t> toMeasure(pixels.begin(), pixels.end());
  if (!bodySeed.empty()) {
    std::erase(toMeasure, body);
  }
  if (onDemand) {
    EXPECT_EQ(source->measured, toMeasure);
  } else if (scaled) {
    // The keys in flash do not depend on the order of the slots.
    const auto drawn = source->drawn;
    ASSERT_NO_FATAL_FAILURE(start(true));
    EXPECT_EQ(source->drawn, 0U);
    EXPECT_EQ(source->hits, drawn);
    EXPECT_EQ(trial.display.shownLevels, first);
    testing::Test::RecordProperty("first_hits", std::to_string(drawn));
    // The comparison with a device includes the handles in the checksum of the
    // placements, so restore the original order.
    ASSERT_NO_FATAL_FAILURE(start());
    EXPECT_EQ(source->drawn, 0U);
  }

  const auto turn = [&](core::Button button) {
    control.Go(button);
    trial.Go(button);
    CompareRuntimePage(control, trial, *source);
  };
  ASSERT_NO_FATAL_FAILURE(turn(core::Button::kDown));
  ASSERT_GT(trial.viewer->First().into, 0U) << trial.AllLines();
  record("second", false, {trial.viewer->Glyphs(), fonts, *source});
  const auto where = trial.Where();
  const auto shown = trial.display.shownLevels;
  ASSERT_NO_FATAL_FAILURE(turn(core::Button::kUp));
  EXPECT_EQ(trial.display.shownLevels, first);
  ASSERT_NO_FATAL_FAILURE(turn(core::Button::kDown));
  ASSERT_EQ(trial.Where(), where);
  for (auto* fixture : {&control, &trial}) {
    fixture->Wait(reader::BookViewer::kSaveAfterUs + 20000);
    ASSERT_EQ(fixture->LeftAt("book"), where);
  }
  control.StartAgain();
  ASSERT_NO_FATAL_FAILURE(start());
  EXPECT_EQ(trial.Where(), where);
  EXPECT_EQ(trial.display.shownLevels, shown);
  EXPECT_EQ(source->drawn, 0U);
  if (onDemand) {
    EXPECT_EQ(source->measured, std::vector<std::uint16_t>{pixels.front()});
  }
  const auto hits = source->hits;
  ASSERT_GT(hits, 0U);
  trial.Stop();
  ASSERT_NO_FATAL_FAILURE(ErasePictures(store));
  ASSERT_NO_FATAL_FAILURE(start());
  EXPECT_EQ(trial.Where(), where);
  EXPECT_EQ(trial.display.shownLevels, shown);
  EXPECT_EQ(source->drawn, hits);
  if (onDemand) {
    EXPECT_EQ(source->measured, std::vector<std::uint16_t>{pixels.front()});
    ASSERT_NO_FATAL_FAILURE(turn(core::Button::kUp));
    EXPECT_EQ(trial.display.shownLevels, first);
    // Going back can request the larger sizes in reverse order, but the handles
    // must not change.
    EXPECT_TRUE(std::ranges::is_permutation(source->measured, toMeasure));
    const bn::trials::MixedPage back(trial.viewer->Glyphs(), fonts, *source);
    EXPECT_EQ(back.failed, 0U);
    EXPECT_EQ(back.placements, openingPage.placements);
    EXPECT_EQ(back.pictures, openingPage.pictures);
    ASSERT_NO_FATAL_FAILURE(turn(core::Button::kDown));
    EXPECT_EQ(trial.Where(), where);
    EXPECT_EQ(trial.display.shownLevels, shown);
    EXPECT_TRUE(std::ranges::is_permutation(source->measured, toMeasure));
  }
  if (onDemand && bodySeed.empty()) {
    ComparePageSeed(control, trial, *source, store, flash, pixels.front());
  }
  testing::Test::RecordProperty("resume", where);
  testing::Test::RecordProperty("resume_hits", std::to_string(hits));
}

TEST(FontReader, FallsBackForOneParagraphAndResumesAt31Pixels) { CheckMixedBook(30, std::array<std::uint16_t, 1>{31}); }

TEST(FontReader, ReadsThreeSizesOnOnePage) { CheckMixedBook(30, std::array<std::uint16_t, 3>{25, 30, 37}); }

TEST(FontReader, MeasuresOnlyTheSavedSizeUntilTurningBack) {
  CheckMixedBook(30, std::array<std::uint16_t, 3>{25, 30, 37}, true);
}

TEST(FontReader, UsesTheBodySeedWithoutMeasuringOrCopyingTheMiddleSize) {
  const auto seed = ReadBytes(BN_TEST_BODY_SEED);
  ASSERT_FALSE(seed.empty());
  CheckMixedBook(30, std::array<std::uint16_t, 3>{25, 30, 37}, true, seed);
}

class RuntimeBodySize : public testing::TestWithParam<std::uint16_t> {};

TEST_P(RuntimeBodySize, FitsAllThreeSizesAndResumesWithOne) {
  const auto body = GetParam();
  const auto scaled = [body](unsigned percent) { return static_cast<std::uint16_t>((body * percent + 50) / 100); };
  CheckMixedBook(body, std::array<std::uint16_t, 3>{scaled(83), body, scaled(123)}, true, {}, BN_TEST_RANGE_BOOK);
}

INSTANTIATE_TEST_SUITE_P(Reader, RuntimeBodySize, testing::Range<std::uint16_t>(22, 39));

TEST(FontReader, ReflowsAtAdjacentPreferredSizesWithOnlyOneInstalledSize) {
  const auto bytes = ReadBytes(std::string(BN_TEST_NOTO_DIR) + "/NotoSerif-Regular.ttf");
  const auto data = ReadBytes(BN_TEST_READER_PLAN);
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, data));
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> closeLibrary(library, FT_Done_FreeType);
  FT_Face face = nullptr;
  ASSERT_EQ(FT_New_Memory_Face(library, bytes.data(), static_cast<FT_Long>(bytes.size()), 0, &face), 0);
  const std::unique_ptr<FT_FaceRec_, decltype(&FT_Done_Face)> closeFace(face, FT_Done_Face);

  std::vector<std::uint8_t> memory(8 * core::NorFlash::kSectorBytes, 0xff);
  core::MemoryNorFlash flash(memory);
  draw::GlyphStore store;
  ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
  constexpr auto kCount = bn::trials::DemandSizes::kSizes;
  MixedSource source(face, store, kCount);
  ASSERT_TRUE(source.sample.Select(plan, bn::trials::kRuntimeSample));
  const auto book = ReadBytes(BN_TEST_MENU_BOOK);
  ASSERT_FALSE(book.empty());
  Fixture control;
  Fixture trial;
  trial.giveUpMemory = true;
  for (auto* fixture : {&control, &trial}) {
    const std::string sizes = fixture == &control ? "24 25 26 29 30 31 36 37 38" : "30";
    const auto built = font_tool::BuildImage(font_tool::ReadPreset(
        "sizes " + sizes + "\ncharacters U+0020-U+007E U+2010\nserif regular NotoSerif-Regular.ttf\n",
        BN_TEST_NOTO_DIR));
    ASSERT_TRUE(built.ok) << built.error;
    fixture->image = built.image;
    fixture->display.Resize({.width = 480, .height = 800});
    fixture->margin = 24;  // The menu trial on an X4 has the same margin.
    fixture->storage.Put(Fixture::EpubOf("book"), book);
  }
  // An X4 reads the same EPUB with other installed fonts. Compare only book
  // pages, where every glyph comes from the font file.
  draw::FontImage fonts;
  ASSERT_EQ(fonts.Open(trial.image), draw::FontStatus::kOk);
  unsigned visit = 0;
  const auto record = [&] {
    const auto name = "page" + std::to_string(++visit);
    const auto first = trial.viewer->First();
    const auto next = trial.viewer->Next();
    const bn::trials::MixedPage check(trial.viewer->Glyphs(), fonts, source);
    EXPECT_EQ(check.failed, 0U);
    EXPECT_EQ(check.installed, 0U);
    EXPECT_GT(check.runtime, 0U);
    RecordProperty(name + "_body", trial.viewer->Size());
    RecordProperty(name + "_first", std::to_string(first.block) + "+" + std::to_string(first.into));
    RecordProperty(name + "_next", std::to_string(next.block) + "+" + std::to_string(next.into));
    RecordProperty(name + "_runtime", std::to_string(check.runtime));
    RecordProperty(name + "_placements", std::to_string(check.placements));
    RecordProperty(name + "_pictures", std::to_string(check.pictures));
  };
  const auto open = [&] {
    control.StartAgain();
    trial.paragraphFace =
        &source.demand.emplace(source, source.sample, std::span(source.faces).first<kCount>(), source.storage);
    trial.Start();
    source.decoder = &trial.viewer->Pictures();
    trial.switcher->UseGlyphSource(source);
    trial.Settle();
    ASSERT_EQ(trial.viewer->Setting().Steps().size(), 1U);
    EXPECT_EQ(trial.viewer->Setting().Steps().front(), 30);
    ASSERT_NO_FATAL_FAILURE(CompareRuntimePage(control, trial, source));
    record();
  };
  const auto choose = [&](std::uint16_t pixels, const char* installed) {
    SCOPED_TRACE(pixels);
    const auto anchor = trial.viewer->First();
    ASSERT_TRUE(control.ChooseText("Size", installed)) << control.AllLines();
    ASSERT_TRUE(trial.Choose({"Text"}, true));
    const auto previous = trial.viewer->Size();
    trial.Press(core::Button::kDown);
    trial.TickUntilRefreshing();
    ASSERT_TRUE(trial.display.busy);
    for (int step = 0; step < std::abs(int{pixels} - int{previous}); ++step) {
      trial.Press(pixels < previous ? core::Button::kLeft : core::Button::kRight);
    }
    trial.TickWhileBusy();
    EXPECT_EQ(source.faces[1].Size(), previous);
    trial.Settle();
    EXPECT_EQ(trial.viewer->ShownMenuText(trial.viewer->ShownMenuMark()).value, std::to_string(pixels) + " px");
    EXPECT_EQ(trial.viewer->Size(), pixels);
    // The sample uses the new size. Its labels are installed glyphs.
    const auto sample = trial.viewer->Glyphs();
    EXPECT_TRUE(std::ranges::any_of(sample, [](const Placed& g) { return g.kind == Placed::Kind::kStored; }));
    EXPECT_TRUE(std::ranges::any_of(sample, [](const Placed& g) { return g.kind == Placed::Kind::kGlyph; }));
    EXPECT_EQ(source.faces[1].Size(), pixels);
    while (trial.viewer->MenuOpen()) {
      trial.Go(core::Button::kBack);
    }
    ASSERT_NO_FATAL_FAILURE(CompareRuntimePage(control, trial, source));
    // The new line can begin earlier, but must have the same word.
    const auto& first = trial.viewer->Lines().front();
    EXPECT_EQ(first.block, anchor.block);
    EXPECT_LE(first.begin, anchor.into);
    EXPECT_GT(first.end, anchor.into);
    record();
  };
  ASSERT_NO_FATAL_FAILURE(open());
  const auto middle = trial.viewer->Next();
  ASSERT_NO_FATAL_FAILURE(choose(29, "4 of 9"));
  EXPECT_NE(trial.viewer->Next(), middle);
  EXPECT_EQ(source.faces[0].Size(), 24);
  EXPECT_EQ(source.faces[2].Size(), 36);
  ASSERT_NO_FATAL_FAILURE(choose(31, "6 of 9"));
  EXPECT_NE(trial.viewer->Next(), middle);
  EXPECT_EQ(source.faces[0].Size(), 26);
  EXPECT_EQ(source.faces[2].Size(), 38);
  const auto drawn = source.drawn;
  ASSERT_NO_FATAL_FAILURE(choose(30, "5 of 9"));
  EXPECT_EQ(trial.viewer->Next(), middle);
  EXPECT_EQ(source.drawn, drawn);

  // Change the size on a page that begins inside a paragraph.
  for (auto* fixture : {&control, &trial}) {
    fixture->Go(core::Button::kDown);
  }
  ASSERT_NO_FATAL_FAILURE(CompareRuntimePage(control, trial, source));
  record();
  ASSERT_GT(trial.viewer->First().into, 0U);
  ASSERT_NO_FATAL_FAILURE(choose(31, "6 of 9"));
  const auto where = trial.Where();
  EXPECT_EQ(source.faces[0].Count(), 0U);
  EXPECT_EQ(source.faces[2].Count(), 0U);
  const auto shown = trial.display.shownLevels;
  for (auto* fixture : {&control, &trial}) {
    fixture->Wait(reader::BookViewer::kSaveAfterUs + 20000);
    ASSERT_EQ(fixture->LeftAt("book"), where);
    fixture->Stop();
  }
  store.Close();
  ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
  source.measured.clear();
  const auto beforeResume = source.drawn;
  ASSERT_NO_FATAL_FAILURE(open());
  EXPECT_EQ(source.measured, (std::vector<std::uint16_t>{31}));
  EXPECT_EQ(source.drawn, beforeResume);
  EXPECT_EQ(trial.viewer->Size(), 31);
  EXPECT_EQ(trial.Where(), where);
  EXPECT_EQ(trial.display.shownLevels, shown);
  ComparePageSeed(control, trial, source, store, flash, 31);
}

TEST(FontReader, RejectsStalePageMetricsBeforeMeasuring) {
  const auto font = ReadBytes(std::string(BN_TEST_NOTO_DIR) + "/NotoSerif-Regular.ttf");
  const auto data = ReadBytes(BN_TEST_READER_PLAN);
  const auto seed = ReadBytes(BN_TEST_BODY_SEED);
  ASSERT_GT(seed.size(), 4U);
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(font, data));
  bn::fonts::RuntimeSelection sample;
  ASSERT_TRUE(sample.Select(plan, bn::trials::kRuntimeSample));
  using Demand = bn::trials::DemandSizes;
  struct Quiet final : Demand::Worker {
    void MeasureSize(bn::fonts::RuntimeFace&, std::uint16_t, std::span<std::uint8_t>) noexcept override {
      ADD_FAILURE() << "Loading a seed must not call the worker";
    }
  } worker;
  std::array<bn::fonts::RuntimeFace, Demand::kSizes> faces;
  std::vector<std::uint8_t> storage(seed.size());
  const auto reject = [&](const bn::fonts::RuntimeSelection& other) {
    Demand demand(worker, other, faces, storage);
    demand.ChooseBody(30);
    EXPECT_FALSE(demand.RestorePageSeed(seed));
    EXPECT_EQ(faces[1].Count(), 0U);
  };

  // Another selection of glyphs with the same number of glyphs.
  auto text = std::string(bn::trials::kRuntimeSample);
  std::ranges::replace(text, 'W', 'Y');
  bn::fonts::RuntimeSelection other;
  ASSERT_TRUE(other.Select(plan, text));
  ASSERT_EQ(other.Indices().size(), sample.Indices().size());
  ASSERT_FALSE(std::ranges::equal(other.Indices(), sample.Indices()));
  reject(other);

  // Another font file, where the selected glyphs have the same indices.
  auto changed = font;
  changed.push_back(0);
  SizeMetrics metrics;
  ASSERT_TRUE(metrics.Open(changed, draw::FaceRole::kSerif, font_tool::DefaultCharacters()));
  const auto image = metrics.PlanImage();
  draw::FacePlan replacement;
  ASSERT_TRUE(replacement.Bind(changed, image));
  ASSERT_NE(plan.Checksum(), replacement.Checksum());
  bn::fonts::RuntimeSelection updated;
  ASSERT_TRUE(updated.Select(replacement, bn::trials::kRuntimeSample));
  ASSERT_TRUE(std::ranges::equal(updated.Indices(), sample.Indices()));
  reject(updated);

  Demand small(worker, sample, faces, std::span(storage).first(seed.size() - 1));
  small.ChooseBody(30);
  EXPECT_FALSE(small.RestorePageSeed(seed));
  Demand demand(worker, sample, faces, storage);
  demand.ChooseBody(31);
  EXPECT_FALSE(demand.RestorePageSeed(seed));
  demand.ChooseBody(30);
  EXPECT_FALSE(demand.RestorePageSeed(std::span(seed).first(seed.size() - 1)));
  EXPECT_EQ(demand.SavePageSeed(storage), 0U);
  std::ranges::copy(seed, storage.begin());
  ASSERT_TRUE(demand.RestorePageSeed(storage));
  EXPECT_EQ(faces[1].Tables().data(), storage.data());
  ASSERT_TRUE(demand.For("office", 30).Valid());
  demand.ChooseBody(31);
  EXPECT_EQ(faces[1].Count(), 0U);
}

TEST(FontReader, KeepsTheSameFallbackIfTheWorkerCannotMeasureASize) {
  const auto bytes = ReadBytes(std::string(BN_TEST_NOTO_DIR) + "/NotoSerif-Regular.ttf");
  const auto data = ReadBytes(BN_TEST_READER_PLAN);
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, data));
  struct Busy final : bn::trials::DemandSizes::Worker {
    void MeasureSize(bn::fonts::RuntimeFace&, std::uint16_t pixels, std::span<std::uint8_t>) noexcept override {
      requests.push_back(pixels);
    }
    std::vector<std::uint16_t> requests;
  } worker;
  bn::fonts::RuntimeSelection sample;
  ASSERT_TRUE(sample.Select(plan, bn::trials::kRuntimeSample));
  std::array<bn::fonts::RuntimeFace, bn::trials::DemandSizes::kSizes> faces;
  constexpr std::array<std::uint16_t, 3> kSizes{25, 30, 37};
  std::array<std::uint8_t, bn::fonts::FontBudget::kSmallTableBytes> storage{};
  bn::trials::DemandSizes demand(worker, sample, faces, kSizes, storage);
  auto seed = ReadBytes(BN_TEST_BODY_SEED);
  ASSERT_GT(seed.size(), 4U);
  EXPECT_FALSE(demand.Seed(30, {}));
  EXPECT_FALSE(demand.Seed(30, std::span(seed).first(seed.size() - 1)));
  EXPECT_FALSE(demand.Seed(30, ReadBytes(BN_TEST_READER_SEED)));
  seed.back() ^= 1U;
  EXPECT_FALSE(demand.Seed(30, seed));
  seed.back() ^= 1U;
  EXPECT_FALSE(demand.Seed(25, seed));
  EXPECT_FALSE(demand.For("office", 37).Valid());
  EXPECT_FALSE(demand.For("office", 37).Valid());
  EXPECT_FALSE(demand.For("flight", 25).Valid());
  EXPECT_FALSE(demand.For("office", 30).Valid());
  EXPECT_FALSE(demand.Seed(30, seed));
  EXPECT_FALSE(demand.RestorePageSeed(seed));
  EXPECT_FALSE(demand.For("office", 30).Valid());
  EXPECT_EQ(worker.requests, (std::vector<std::uint16_t>{37, 25, 30}));
}

TEST(FontReader, ScalesTheSameBookFromAnotherBodySize) { CheckMixedBook(31, std::array<std::uint16_t, 3>{26, 31, 38}); }

TEST(FontReader, ChoosesOneFaceAcrossTextItemsAndForcedBreaksEvenAfterResume) {
  const auto bytes = ReadBytes(std::string(BN_TEST_NOTO_DIR) + "/NotoSerif-Regular.ttf");
  const auto data = ReadBytes(BN_TEST_READER_PLAN);
  draw::FacePlan plan;
  ASSERT_TRUE(plan.Bind(bytes, data));
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  const std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)> closeLibrary(library, FT_Done_FreeType);
  FT_Face face = nullptr;
  ASSERT_EQ(FT_New_Memory_Face(library, bytes.data(), static_cast<FT_Long>(bytes.size()), 0, &face), 0);
  const std::unique_ptr<FT_FaceRec_, decltype(&FT_Done_Face)> closeFace(face, FT_Done_Face);

  // The segment writer splits the text at 1,020 bytes, inside the ffi of
  // "office".
  std::string text = "AV office\n\n";
  while (text.size() + 12 < 1018) {
    text += "A soft wind ";
  }
  text.append(1018 - text.size(), 'a');
  text += "office\nA waffle. The first flight came in.";
  bn::epub::BlockStyle style;
  style.has = bn::epub::kBlockSize;
  style.size = 1230;
  for (const bool fallback : {false, true}) {
    SCOPED_TRACE(fallback);
    // Only the last item can have a missing glyph. If the paragraph ends in é,
    // the first page must already use the installed face at 30 pixels.
    std::vector<std::uint8_t> memory(8 * core::NorFlash::kSectorBytes, 0xff);
    core::MemoryNorFlash flash(memory);
    draw::GlyphStore store;
    ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
    MixedSource source(face, store, 1);
    ASSERT_TRUE(source.sample.Select(plan, bn::trials::kRuntimeSample));
    ASSERT_TRUE(
        source.runtime.Measure(face, source.sample, source.work, source.storage, std::array<std::uint16_t, 1>{37}));
    Fixture control;
    Fixture trial;
    for (auto* fixture : {&control, &trial}) {
      const std::string sizes = fixture == &control && !fallback ? "30 37" : "30";
      const auto built = font_tool::BuildImage(font_tool::ReadPreset(
          "sizes " + sizes + "\ncharacters U+0020-U+007E U+00E9 U+2010\nserif regular NotoSerif-Regular.ttf\n",
          BN_TEST_NOTO_DIR));
      ASSERT_TRUE(built.ok) << built.error;
      fixture->image = built.image;
      fixture->display.Resize({.width = 480, .height = 800});
      fixture->margin = reader::kBookMargin;
      fixture->Book("book",
                    {{.imported = true, .blocks = {test::BookParagraph(fallback ? text + " café" : text, style)}}});
    }
    const auto check = [&] {
      ASSERT_NO_FATAL_FAILURE(CompareRuntimePage(control, trial, source));
      for (const auto& glyph : trial.viewer->Glyphs()) {
        ASSERT_EQ(glyph.kind, fallback ? Placed::Kind::kGlyph : Placed::Kind::kStored);
      }
    };
    const auto start = [&] {
      control.StartAgain();
      trial.Start();
      trial.viewer->UseParagraphFace(source.runtime);
      trial.switcher->UseGlyphSource(source);
      trial.Settle();
      check();
    };
    ASSERT_NO_FATAL_FAILURE(start());
    EXPECT_EQ(source.drawn == 0, fallback);
    ASSERT_LT(trial.viewer->Next().into, 1020U);
    control.Go(core::Button::kDown);
    trial.Go(core::Button::kDown);
    ASSERT_NO_FATAL_FAILURE(check());
    const auto where = trial.Where();
    ASSERT_GT(trial.viewer->First().into, 0U);
    for (auto* fixture : {&control, &trial}) {
      fixture->Wait(reader::BookViewer::kSaveAfterUs + 20000);
      ASSERT_EQ(fixture->LeftAt("book"), where);
    }
    ASSERT_NO_FATAL_FAILURE(start());
    EXPECT_EQ(trial.Where(), where);
    while (trial.viewer->Next().block == 0) {
      const auto previous = trial.Where();
      control.Go(core::Button::kDown);
      trial.Go(core::Button::kDown);
      ASSERT_NE(trial.Where(), previous);
      ASSERT_NO_FATAL_FAILURE(check());
    }
  }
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
  // The last byte before the checksum belongs to a bitmap, which
  // FontImage::Open() does not check.
  auto& last = seed[seed.size() - 5];
  last ^= 1U;
  EXPECT_EQ(measure.Seed(seed), 0U);
  last ^= 1U;
  EXPECT_FALSE(measure.Reuse("office", installed));

  // This plan has the same font file, size, and sampled characters, but other
  // glyph indices and kerning. Only the seed's checksum can tell the two plans
  // apart.
  constexpr std::array<font_tool::CodePoints, 5> kSampled = {
      {{32, 126}, {0x2010, 0x2010}, {0x2013, 0x2014}, {0x2018, 0x2019}, {0x201C, 0x201D}}};
  SizeMetrics subset;
  ASSERT_TRUE(subset.Open(bytes, draw::FaceRole::kSerif, kSampled));
  const auto other = subset.PlanImage();
  draw::FacePlan smaller;
  ASSERT_TRUE(smaller.Bind(bytes, other));
  ASSERT_EQ(smaller.Checksum(), plan.Checksum());
  bn::fonts::RuntimeSelection sample;
  ASSERT_TRUE(sample.Select(smaller, bn::trials::kRuntimeSample));
  bn::fonts::RuntimeFace runtime;
  const auto bodySeed = ReadBytes(BN_TEST_BODY_SEED);
  EXPECT_FALSE(runtime.Seed(sample, 30, bodySeed));
  ReaderMeasure different(smaller);
  EXPECT_EQ(different.Seed(seed), 0U);

  ASSERT_GT(measure.Seed(seed), 0U);
  EXPECT_EQ(measure.Seed(seed), 0U) << "a seed must not replace a selection";
  std::ranges::fill(seed, std::uint8_t{0});
  // The object has its own copy of the seed.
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
  // The selection has the ligatures of ff and fl, but not of ffl.
  EXPECT_TRUE(measure.Reuse("ff fl", installed));
  EXPECT_TRUE(measure.Reuse("ff\nl", installed));
  EXPECT_TRUE(measure.Reuse("f\nfl", installed));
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
  // The right size, but bold.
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
  // One missing character or ligature needs the font file. Prepare() measures
  // only that glyph, and reuses the seed's other measurements.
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
      ASSERT_NO_FATAL_FAILURE(ErasePictures(store));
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
    // On the next page, the picture decoder still has its buffers. The import
    // of the next chapter frees them and replaces the pager.
    control.Go(core::Button::kDown);
    trial.Go(core::Button::kDown);
    ComparePage(control, trial);
    ASSERT_EQ(trial.viewer->Chapter(), 0U) << trial.AllLines();
    EXPECT_GT(source.busyHits, 0U);
    // The layout can continue past the end of a page, so check that both
    // paragraphs were offered, whichever page turn caused it.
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
