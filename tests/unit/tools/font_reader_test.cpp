#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include <gtest/gtest.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "bundle_builder.h"
#include "core/checksum.h"
#include "core/nor_flash.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "epub/segment.h"
#include "font/build.h"
#include "font/mixed_page.h"
#include "font/paragraph_trial.h"
#include "font/preset.h"
#include "font/reader_measure.h"
#include "font/runtime_face.h"
#include "font/size_metrics.h"
#include "font_image.h"
#include "layout/chapter_pager.h"
#include "reader/viewers.h"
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

// This viewer has one measured face. Keep the selection fixed until the
// viewer stops, so a local index names the same glyph throughout the page.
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
      // PictureFor can return scratch space shared by all misses.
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
  std::array<std::vector<std::uint8_t>, font_tool::kTrialGlyphs> pictures_;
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
  font_tool::RuntimeFace runtime;
  font_tool::RuntimeFace::Work work;
  EXPECT_FALSE(runtime.Measure(face, plan, work, std::span(storage).first(128)));
  EXPECT_EQ(runtime.Count(), 0U);
  EXPECT_TRUE(runtime.Tables().empty());
  ASSERT_TRUE(runtime.Measure(face, plan, work, storage));
  ASSERT_FALSE(runtime.Measure(face, plan, work, storage));
  SizeMetrics host;
  std::array<std::uint8_t, ReaderMeasure::kTableBytes> tables{};
  ASSERT_TRUE(host.OpenMapped(plan, draw::FaceRole::kSerif, {work.scratch, tables}));
  ASSERT_EQ(host.PrepareParagraph(font_tool::kRuntimeSize, font_tool::kRuntimeSample, font_tool::kTrialGlyphs),
            SizeMetrics::Preparation::kReady);
  ASSERT_TRUE(std::ranges::equal(runtime.Tables(), std::span(tables).first(runtime.Tables().size())));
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
  // One bounded alphabet for the whole book. No chapter scan or reference
  // pixels are needed to prepare the reader's layout image.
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
    ASSERT_EQ(metrics.PrepareParagraph(font_tool::kRuntimeSize, font_tool::kRuntimeSample, font_tool::kTrialGlyphs),
              SizeMetrics::Preparation::kReady);
    ASSERT_EQ(metrics.Face().Size(), 31U);
    ASSERT_GT(metrics.LastMeasured(), 0U);
    trial.image.assign(tables.begin(), tables.end());
    trial.Start();
    trial.shell->UseGlyphSource(source);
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

  // Use the same placement checksum as the X4 trace. It includes the
  // handle, so the device must use this selection and local numbering.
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

class MixedSource final : public ui::GlyphPanel::GlyphSource {
 public:
  MixedSource(FT_Face face, draw::GlyphStore& store, std::size_t count)
      : faces(count), runtime(faces), face_(face), store_(store) {}

  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) noexcept override { return runtime.Handle(glyph); }

  void Resolve(const draw::FontImage&, std::span<Placed> page) noexcept override {
    runtime.Begin();
    for (const auto& placed : page) {
      if (placed.kind == Placed::Kind::kStored) {
        ASSERT_TRUE(runtime.Request(placed.picture, store_));
      }
    }
    if (runtime.Totals().misses != 0) {
      ASSERT_TRUE(runtime.Draw(face_, store_, work));
    }
    const auto counts = runtime.Totals();
    drawn += counts.drawn;
    hits += counts.hits;
  }

  std::span<const std::uint8_t> Picture(std::uint32_t handle) const noexcept override {
    return runtime.PictureAt(handle);
  }

  std::array<std::uint8_t, font_tool::RuntimeSizes::kThreeSizeBytes> storage{};
  std::vector<font_tool::RuntimeFace> faces;
  font_tool::RuntimeSizes runtime;
  font_tool::RuntimeFace::Work work;
  unsigned drawn = 0;
  unsigned hits = 0;

 private:
  FT_Face face_;
  draw::GlyphStore& store_;
};

void CheckMixedBook(std::uint16_t body, std::span<const std::uint16_t> pixels) {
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
  for (auto* fixture : {&control, &trial}) {
    const std::string sizes = fixture == &control ? offline : std::to_string(body);
    const auto built = font_tool::BuildImage(font_tool::ReadPreset(
        "sizes " + sizes + "\ncharacters U+0020-U+007E U+00E9 U+2010\nserif regular NotoSerif-Regular.ttf\n",
        BN_TEST_NOTO_DIR));
    ASSERT_TRUE(built.ok) << built.error;
    fixture->image = built.image;
    fixture->display.Resize({.width = 480, .height = 800});
    fixture->margin = reader::kBookMargin;
    const auto book =
        ReadBytes(scaled ? BN_TEST_SIZES_BOOK : (fixture == &control ? BN_TEST_CONTROL_BOOK : BN_TEST_MIXED_BOOK));
    ASSERT_FALSE(book.empty());
    fixture->storage.Put(Fixture::EpubOf("book"), book);
  }
  const auto start = [&](bool reverse = false) {
    trial.Stop();
    store.Close();
    ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
    source = std::make_unique<MixedSource>(face, store, pixels.size());
    std::vector<std::uint16_t> order(pixels.begin(), pixels.end());
    if (reverse) {
      std::ranges::reverse(order);
    }
    ASSERT_TRUE(source->runtime.Measure(face, plan, source->work, source->storage, order));
    for (const auto size : pixels) {
      ASSERT_TRUE(source->runtime.For("office", size).Valid());
      EXPECT_FALSE(source->runtime.For("office at the café", size).Valid());
      EXPECT_FALSE(source->runtime.For("office 9", size).Valid());
      EXPECT_FALSE(source->runtime.For("office Ω", size).Valid());
    }
    EXPECT_FALSE(source->runtime.For("office", 17).Valid());
    EXPECT_FALSE(source->runtime.Request(0xffffffffU, store));
    EXPECT_TRUE(source->runtime.PictureAt(0xffffffffU).empty());
    trial.Start();
    if (scaled) {
      trial.viewer->UseParagraphFace(source->runtime);
    } else {
      trial.viewer->UseParagraphFace(source->faces.front());
    }
    trial.shell->UseGlyphSource(*source);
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
  // Even the ASCII prefix of the paragraph containing é must come
  // from the installed face. Check the selection for every other line.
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
          EXPECT_EQ(placed.picture / font_tool::kTrialGlyphs, scaled ? i : 0U);
        }
        ++count;
      }
    }
    ASSERT_GT(count, 0U) << i;
  }
  draw::FontImage fonts;
  ASSERT_EQ(fonts.Open(trial.image), draw::FontStatus::kOk);
  const auto record = [&](const std::string& name, bool illustrated) {
    const font_tool::MixedPage check(trial.viewer->Glyphs(), fonts, *source);
    EXPECT_EQ(check.failed, 0U);
    EXPECT_GT(check.runtime, 0U);
    EXPECT_EQ(check.installed != 0, illustrated);
    const auto picture = font_tool::MixedPage::Illustration(trial.viewer->Pictures());
    ASSERT_TRUE(picture);
    EXPECT_EQ(*picture != 0, illustrated);
    testing::Test::RecordProperty(name + "_installed", std::to_string(check.installed));
    testing::Test::RecordProperty(name + "_runtime", std::to_string(check.runtime));
    testing::Test::RecordProperty(name + "_placements", std::to_string(check.placements));
    testing::Test::RecordProperty(name + "_pictures", std::to_string(check.pictures));
    testing::Test::RecordProperty(name + "_illustration", std::to_string(*picture));
  };
  record("first", true);
  if (scaled) {
    // Flash keys must survive a different slot order after restart.
    const auto drawn = source->drawn;
    ASSERT_NO_FATAL_FAILURE(start(true));
    EXPECT_EQ(source->drawn, 0U);
    EXPECT_EQ(source->hits, drawn);
    EXPECT_EQ(trial.display.shownLevels, first);
    testing::Test::RecordProperty("first_hits", std::to_string(drawn));
    std::size_t tables = 0;
    for (const auto& selection : source->faces) {
      tables += selection.Tables().size();
    }
    testing::Test::RecordProperty("table_bytes", std::to_string(tables));
    // The device comparison includes page handles in the placement CRC.
    // Keep the same order for the first and second page records.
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
  record("second", false);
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
  const auto hits = source->hits;
  ASSERT_GT(hits, 0U);
  trial.Stop();
  ASSERT_NO_FATAL_FAILURE(ErasePictures(store));
  ASSERT_NO_FATAL_FAILURE(start());
  EXPECT_EQ(trial.Where(), where);
  EXPECT_EQ(trial.display.shownLevels, shown);
  EXPECT_EQ(source->drawn, hits);
  testing::Test::RecordProperty("resume", where);
  testing::Test::RecordProperty("resume_hits", std::to_string(hits));
}

TEST(FontReader, FallsBackForOneParagraphAndResumesAt31Pixels) { CheckMixedBook(30, std::array<std::uint16_t, 1>{31}); }

TEST(FontReader, ReadsThreeSizesOnOnePage) { CheckMixedBook(30, std::array<std::uint16_t, 3>{25, 30, 37}); }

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

  // The writer splits after 1,020 bytes, inside the ffi in "office".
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
    // Only the last item has a missing glyph. The first page must
    // already use the installed 30 px face if the paragraph ends in é.
    std::vector<std::uint8_t> memory(8 * core::NorFlash::kSectorBytes, 0xff);
    core::MemoryNorFlash flash(memory);
    draw::GlyphStore store;
    ASSERT_EQ(store.Open(flash), draw::GlyphStoreStatus::kOk);
    MixedSource source(face, store, 1);
    ASSERT_TRUE(source.runtime.Measure(face, plan, source.work, source.storage, std::array<std::uint16_t, 1>{37}));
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
      trial.shell->UseGlyphSource(source);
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
