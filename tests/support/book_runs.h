#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include <gtest/gtest.h>
#include FT_FREETYPE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

#include "core/byte_map.h"
#include "draw/builtin_face.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "font/card_glyphs.h"
#include "font/file_capital.h"
#include "font/metric_cache.h"
#include "font/mixed_page.h"
#include "font/runtime_face.h"
#include "font/size_metrics.h"
#include "reader/book_viewer.h"
#include "ui/glyph_panel.h"

namespace bn::test {

// The host does a worker's job synchronously. Borrow each file only for
// the duration of the call, just as the device does.
class BookRuns : public ui::GlyphPanel::GlyphSource, public font_tool::RunFaces::Worker {
  using Placed = ui::GlyphPanel::Placed;
  draw::BuiltinFace::FileChecks checks_;

 public:
  virtual ~BookRuns() = default;
  BookRuns(core::ByteMap& pack, draw::GlyphStore& store, FT_Library library)
      : pack_(pack), store_(store), library_(library) {}

  font_tool::RunFaces::Access access = font_tool::RunFaces::Access::kPlan;
  bool regularOnly = false;
  unsigned refused = 0;
  unsigned bindings = 0;
  font_tool::RunFaces::FileResult OpenFile(draw::BuiltinFace& file, draw::FaceId id) noexcept override {
    ++bindings;
    if (regularOnly && id.style != 0) {
      file.Close();
      return std::unexpected(draw::FontStatus::kBadImage);
    }
    const auto result = font_tool::RunFaces::OpenBuiltin(file, pack_, id, checks_, access);
    if (!result && result.error() == draw::FontStatus::kNoRoom) {
      ++refused;
    }
    return result;
  }

  void Prefetch(const draw::BuiltinFace& file, draw::FaceRole, std::uint16_t pixels, std::string_view text,
                draw::LetterForms forms) noexcept override {
    font_tool::MetricBatch batch;
    if (!metrics || !batch.Collect(file.Plan(), pixels, text, *metrics, forms)) {
      return;
    }
    ++opens;
    ++batches;
    EXPECT_TRUE(WithFont(file, [&](FT_Face font) { return batch.Measure(font, file.Plan(), work_, *metrics); }));
  }

  using Preparation = font_tool::SizeMetrics::Preparation;
  using Fallback = font_tool::RunFaces::Fallback;
  std::optional<Fallback> declined;
  unsigned limits = 0;
  unsigned attempts = 0;
  bool busy = false;

  bool CapitalWork(const draw::BuiltinFace& file, layout::CapitalJob& job) noexcept override {
    return !busy && WithFont(file, [&](FT_Face font) { return font_tool::ProcessCapital(font, job); });
  }

  void Declined(Fallback why) noexcept override { declined = why; }

  Preparation Measure(const draw::BuiltinFace& file, const font_tool::RuntimeFace::Update& update) noexcept override {
    ++attempts;
    if (busy) {
      return Preparation::kFailed;
    }
    auto result = update.Apply(nullptr, work_, metrics, file.Metrics(update.pixels));
    if (result == Preparation::kNeedFont) {
      ++opens;
      if (!WithFont(file, [&](FT_Face font) {
            result = update.Apply(font, work_, metrics);
            return true;
          })) {
        return Preparation::kFailed;
      }
    } else if (result == Preparation::kReady) {
      ++cached;
    }
    limits += static_cast<unsigned>(result == Preparation::kLimit);
    return result;
  }

  void Load(font_tool::PageGlyphs& page) noexcept override {
    if (card) {
      loaded = card->Load(page, reads);
    }
  }
  bool WorkWaiting() const noexcept override { return card != nullptr && pictures.Pending() != 0 && !failed; }
  void Step() noexcept override {
    const auto result = card->Save(pictures, growth);
    splits += result.splits;
    saved += result.saved;
    failed = result.saved == 0;
  }

  font_tool::MetricCache* metrics = nullptr;
  unsigned batches = 0;
  unsigned cached = 0;
  font_tool::CardGlyphs* card = nullptr;
  font_tool::CardGlyphs::Reads reads = font_tool::CardGlyphs::Reads::kSeparate;
  font_tool::CardGlyphs::Counts loaded;
  font_tool::CardGlyphs::Growth growth = font_tool::CardGlyphs::Growth::kWhenFull;
  unsigned splits = 0;
  unsigned saved = 0;
  bool failed = false;

  bool Draw(font_tool::PageGlyphs& page, draw::FaceId id, const draw::BuiltinFace& file) noexcept override {
    ++drawOpens;
    return WithFont(file, [&](FT_Face font) { return page.Draw(font, id, file.Plan(), store_, work_); });
  }

  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) noexcept override {
    if (!pictures.Bound()) {
      runs.BindPage(pictures, viewer ? viewer->GlyphBytes() : std::span<std::uint8_t>(buffer), retention);
    }
    return runs.Handle(glyph, pictures, &SpareInk());
  }
  void Clear() noexcept override { pictures.Clear(); }
  void GiveBackMemory() noexcept override { pictures = {}; }

  font_tool::PageCoverage coverage;

  void Resolve(const draw::FontImage& fonts, std::span<Placed> page) noexcept override {
    ResolveWhere(fonts, page, [](std::uint32_t) { return true; });
  }

  void ResolveWhere(const draw::FontImage& fonts, std::span<Placed> page, auto requested) noexcept {
    coverage.Count(page, PageTextCount(), fonts);
    pictures.Begin(&SpareInk());
    if (preferBody && viewer) {
      pictures.Prefer(viewer->Role(), viewer->Size());
    }
    for (const auto& placed : page) {
      if (placed.kind == Placed::Kind::kStored && requested(placed.picture)) {
        ASSERT_TRUE(pictures.Request(placed.picture));
      }
    }
    ASSERT_TRUE(runs.Resolve(pictures, store_));
    drawn += pictures.Totals().drawn;
  }

  std::span<const std::uint8_t> Picture(std::uint32_t handle) const noexcept override {
    return pictures.PictureAt(handle);
  }

  reader::BookViewer* viewer = nullptr;
  std::array<std::uint8_t, font_tool::PageGlyphs::kBytes> buffer{};
  bool preferBody = false;
  font_tool::PageGlyphs::Retention retention = font_tool::PageGlyphs::Retention::kPage;
  font_tool::PageGlyphs pictures;
  unsigned drawOpens = 0;
  unsigned opens = 0;
  std::array<font_tool::RuntimeFace, 3> faces;
  std::array<std::uint8_t, font_tool::RuntimeSizes::kThreeSizeBytes> storage{};
  font_tool::RunFaces runs{*this, faces, storage};
  unsigned drawn = 0;

 private:
  bool WithFont(const draw::BuiltinFace& file, const auto& use) {
    FT_Face font = nullptr;
    const draw::BuiltinFace::MappedFont mapped(file);
    const auto bytes = mapped.Bytes();
    if (bytes.empty()) {
      return false;
    }
    if (FT_New_Memory_Face(library_, bytes.data(), static_cast<FT_Long>(bytes.size()), 0, &font) != 0) {
      return false;
    }
    const std::unique_ptr<FT_FaceRec_, decltype(&FT_Done_Face)> close(font, FT_Done_Face);
    return use(font);
  }
  core::ByteMap& pack_;
  draw::GlyphStore& store_;
  FT_Library library_;
  font_tool::RuntimeFace::Work work_;
};

}  // namespace bn::test
