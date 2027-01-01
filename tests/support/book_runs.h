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
#include "fonts/card_glyphs.h"
#include "fonts/file_capital.h"
#include "fonts/glyph_cache.h"
#include "fonts/measurement.h"
#include "fonts/metric_cache.h"
#include "fonts/runtime_face.h"
#include "reader/book_viewer.h"
#include "trials/mixed_page.h"
#include "ui/glyph_panel.h"

namespace bn::test {

// Supplies a glyph panel with the glyphs of the runtime faces, and does the
// font worker's work at once on the calling thread. It opens a font file only
// for the length of one call, as the device does.
class BookRuns : public ui::GlyphPanel::GlyphSource, public fonts::RunFaces::Worker {
  using Placed = ui::GlyphPanel::Placed;
  draw::BuiltinFace::FileChecks checks_;

 public:
  virtual ~BookRuns() = default;
  BookRuns(core::ByteMap& pack, draw::GlyphStore& store, FT_Library library)
      : pack_(pack), store_(store), library_(library) {}

  fonts::RunFaces::Access access = fonts::RunFaces::Access::kPlan;
  bool regularOnly = false;
  unsigned refused = 0;
  unsigned bindings = 0;
  fonts::RunFaces::FileResult OpenFile(draw::BuiltinFace& file, draw::FaceId id) noexcept override {
    ++bindings;
    if (regularOnly && id.style != 0) {
      file.Close();
      return std::unexpected(draw::FontStatus::kBadImage);
    }
    const auto result = fonts::RunFaces::OpenBuiltin(file, pack_, id, checks_, access);
    if (!result && result.error() == draw::FontStatus::kNoRoom) {
      ++refused;
    }
    return result;
  }

  void Prefetch(const draw::BuiltinFace& file, draw::FaceRole, std::uint16_t pixels, std::string_view text,
                draw::LetterForms forms) noexcept override {
    fonts::MetricBatch batch;
    if (!metrics || !batch.Collect(file.Plan(), pixels, text, *metrics, forms)) {
      return;
    }
    ++opens;
    ++batches;
    EXPECT_TRUE(WithFont(file, [&](FT_Face font) { return batch.Measure(font, file.Plan(), work_, *metrics); }));
  }

  using Preparation = fonts::Preparation;
  using Fallback = fonts::RunFaces::Fallback;
  std::optional<Fallback> declined;
  unsigned limits = 0;
  unsigned attempts = 0;
  bool busy = false;

  bool CapitalWork(const draw::BuiltinFace& file, layout::CapitalJob& job) noexcept override {
    return !busy && WithFont(file, [&](FT_Face font) { return fonts::ProcessCapital(font, job); });
  }

  void Declined(Fallback why) noexcept override { declined = why; }

  Preparation Measure(const draw::BuiltinFace& file, const fonts::RuntimeFace::Update& update) noexcept override {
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

  void Load(fonts::PageGlyphs& page) noexcept override {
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

  fonts::MetricCache* metrics = nullptr;
  unsigned batches = 0;
  unsigned cached = 0;
  fonts::CardGlyphs* card = nullptr;
  fonts::CardGlyphs::Reads reads = fonts::CardGlyphs::Reads::kSeparate;
  fonts::CardGlyphs::Counts loaded;
  fonts::CardGlyphs::Growth growth = fonts::CardGlyphs::Growth::kWhenFull;
  unsigned splits = 0;
  unsigned saved = 0;
  bool failed = false;

  bool Draw(fonts::PageGlyphs& page, draw::FaceId id, const draw::BuiltinFace& file) noexcept override {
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

  trials::PageCoverage coverage;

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
  std::array<std::uint8_t, fonts::PageGlyphs::kBytes> buffer{};
  bool preferBody = false;
  fonts::PageGlyphs::Retention retention = fonts::PageGlyphs::Retention::kPage;
  fonts::PageGlyphs pictures;
  unsigned drawOpens = 0;
  unsigned opens = 0;
  std::array<fonts::RuntimeFace, 3> faces;
  std::array<std::uint8_t, fonts::FontBudget::kSmallTableBytes> storage{};
  fonts::RunFaces runs{*this, faces, storage};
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
  fonts::RuntimeFace::Work work_;
};

}  // namespace bn::test
