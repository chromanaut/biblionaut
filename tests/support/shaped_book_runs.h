#pragma once

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "app/screen_switcher.h"
#include "book_runs.h"
#include "books/workspace.h"
#include "core/nor_flash.h"
#include "core/region_heap.h"
#include "draw/builtin_face.h"
#include "fonts/book_fonts.h"
#include "fonts/font_sources.h"

namespace bn::test {
class SourceArea final : public fonts::FontSources::Flash {
 public:
  using Pack = draw::BuiltinFace;
  explicit SourceArea(std::span<std::uint8_t> pack) : flash(pack.subspan(Pack::kSourcesAt, Pack::kSourceBytes)) {}
  bool Replace(std::size_t at, std::span<const std::uint8_t> bytes, bool erase) noexcept override {
    return (!erase || flash.Erase(at / core::NorFlash::kSectorBytes)) && flash.Write(at, bytes);
  }
  core::MemoryNorFlash flash;
};

struct BookWorker final : fonts::BookFonts::Worker {
  using Fonts = fonts::BookFonts;
  reader::ScreenSwitcher* switcher = nullptr;
  reader::WorkspaceRegion* region = nullptr;
  reader::WorkspacePtr<Fonts::Loader> loader;
  Fonts::Loader* BorrowLoader() noexcept override {
    if (switcher && !switcher->Book().Pictures().ReleaseDecoderMemory()) {
      return nullptr;
    }
    loader = reader::MakeIn<Fonts::Loader>(region);
    return loader.get();
  }
  void ReleaseLoader() noexcept override { loader.reset(); }
  unsigned jobs = 0;
  std::size_t workspaceBytes = 64 * std::size_t{1024};
  draw::PageInk* ink = nullptr;
  void OfferGlyphSpace(std::size_t placements) noexcept override {
    if (switcher) {
      switcher->OfferGlyphSpace(placements);
    }
  }
  void Execute(Fonts& job) noexcept override {
    ++jobs;
    if (switcher) {
      ASSERT_TRUE(switcher->Book().Pictures().ReleaseDecoderMemory());
      ASSERT_TRUE(region->Empty());
      ASSERT_GE(region->Available(), 100U * std::size_t{1024});
    }
    std::array<std::uint8_t, 64 * std::size_t{1024}> bytes{};
    ASSERT_LE(workspaceBytes, bytes.size());
    core::RegionHeap heap{std::span(bytes).first(workspaceBytes)};
    job.Perform({&heap, [](void* p, void* old, std::size_t n) -> void* {
                   auto& h = *static_cast<core::RegionHeap*>(p);
                   if (n != 0) {
                     return h.Resize(old, n);
                   }
                   if (old) {
                     h.Free(old);
                   }
                   return nullptr;
                 }});
    if (ink) {
      ink->Offer({});
    }
    EXPECT_EQ(heap.LivePieces(), 0U);
    EXPECT_TRUE(heap.IsConsistent());
  }
};

// Supplies one panel with the glyphs of both the book fonts and the runtime
// faces. Both keep bitmaps in the unused end of that panel's placement list
// (SpareInk()), which a second panel would not share.
class ShapedBookRuns final : public BookRuns {
 public:
  using Fonts = fonts::BookFonts;
  ShapedBookRuns(core::ByteMap& map, draw::GlyphStore& store, FT_Library library, Fonts& fonts)
      : BookRuns(map, store, library), fonts_(fonts) {
    runs.UseShaper(fonts_);
  }
  std::vector<unsigned> ids;
  std::size_t shapedText = 0;
  draw::PageInk& Ink() { return SpareInk(); }
  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) noexcept override {
    if (auto h = fonts_.Handle(glyph)) {
      ids.push_back(glyph.index);
      return h;
    }
    return BookRuns::Handle(glyph);
  }
  void Clear() noexcept override {
    fonts_.ClearPage();
    BookRuns::Clear();
    ids.clear();
  }
  void Resolve(const draw::FontImage& image, std::span<ui::GlyphPanel::Placed> page) noexcept override {
    using Item = ui::GlyphPanel::Placed;
    shapedText = 0;
    bool ordinary = false;
    for (std::size_t i = 0; i < page.size(); ++i) {
      const auto& item = page[i];
      if (item.kind != Item::Kind::kStored) {
        continue;
      }
      if ((item.picture & Fonts::kHandle) == 0) {
        ordinary = true;
      } else {
        EXPECT_FALSE(fonts_.Picture(item.picture).empty());
        if (i < PageTextCount()) {
          ++shapedText;
        }
      }
    }
    if (ordinary) {
      ResolveWhere(image, page, [](std::uint32_t handle) { return (handle & Fonts::kHandle) == 0; });
    } else {
      coverage.Count(page, PageTextCount(), image);
    }
  }
  std::span<const std::uint8_t> Picture(std::uint32_t handle) const noexcept override {
    return (handle & Fonts::kHandle) != 0 ? fonts_.Picture(handle) : BookRuns::Picture(handle);
  }

 private:
  Fonts& fonts_;
};
}  // namespace bn::test
