#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

#include "books/page_finder.h"
#include "books/page_pictures.h"
#include "core/clock.h"
#include "core/storage.h"
#include "layout/hyphenator.h"
#include "reader/page_drawer.h"
#include "ui/glyph_panel.h"

namespace bn::reader {

// Allocates the memory with which the book viewer lays out and draws pages, and
// frees it for an import on a device without PSRAM. docs/import-memory.md
// explains the design.
//
// This class owns the page's pictures and the memory for a page's bitmaps. It
// also starts and stops the page finder, the page drawer, and the panel's
// memory, which the viewer owns and passes to each call.
//
// For an import, the viewer calls GivePagesUp(), or GiveUpAll() if the importer
// needs more, and calls TakeBack() afterward. ImportMemory makes these calls.
class PageMemory {
 public:
  // The size of the memory for a page's bitmaps (PageDrawer::Target::bitmaps):
  // its drop caps, its list markers, and its small inline pictures. One drop
  // cap of the largest size, 255 by 255 pixels, fits.
  static constexpr std::size_t kBitmapBytes = 16384;

  // Allocates the memory, and starts the finder and the drawer. Call it once
  // the panel has started. `hyphenators` must outlast this object.
  // `picturesFolder` and `levels` are for PagePictures. After GiveUpToImport(),
  // it first tries to use `workspace`, and then separate allocations. Returns
  // false if an allocation fails.
  [[nodiscard]] bool Allocate(ui::GlyphPanel& panel, PageFinder& finder, PageDrawer& drawer,
                              std::span<layout::Hyphenator> hyphenators, core::Storage& storage, core::Clock& clock,
                              std::string_view picturesFolder, std::uint32_t levels,
                              ReaderWorkspace* workspace = nullptr) noexcept;

  // Makes the viewer free its memory for each import, for a device without
  // PSRAM. Call it before Allocate().
  void GiveUpToImport() noexcept { givesUp_ = true; }
  bool GivesUp() const noexcept { return givesUp_; }
  // Returns whether the viewer has freed memory that TakeBack() must restore.
  bool Out() const noexcept { return out_; }
#ifdef BN_TEST_PAGE_RESTORE
  enum class StartupFailure : std::uint8_t { kNone, kBitmaps, kPictures };
  void FailWithWorkspace(StartupFailure failure) noexcept { startupFailure_ = failure; }
  void FailDrawerRestore() noexcept { failDrawerRestore_ = true; }
#endif

  // Stops the finder and the drawer, and frees their memory and the buffers of
  // the page's pictures. The panel must have finished with the page's pictures.
  void GivePagesUp(PageFinder& finder, PageDrawer& drawer) noexcept;
  // Also frees the panel's memory and the memory for bitmaps. The panel must
  // have finished with the page.
  void GiveUpAll(ui::GlyphPanel& panel, PageFinder& finder, PageDrawer& drawer) noexcept;
  // Allocates again the memory that GivePagesUp() or GiveUpAll() freed, and
  // starts the finder and the drawer. Free the importer first. PagePictures
  // allocates its buffers when it next needs them. Returns false if an
  // allocation fails.
  [[nodiscard]] bool TakeBack(ui::GlyphPanel& panel, PageFinder& finder, PageDrawer& drawer) noexcept;

  // Returns PagePictures::JobWillWake(), or false before Allocate().
  bool PictureJobWillWake() const noexcept { return pictures_ && pictures_->JobWillWake(); }
  // Call only after Allocate() has succeeded.
  PagePictures& Pictures() noexcept { return *pictures_; }
  // Reserves the last `bytes` bytes of the memory for bitmaps for a source of
  // glyphs. GlyphBytes() returns these bytes, and BitmapBytes() returns the
  // rest. Reserves nothing if `bytes` is more than kBitmapBytes. Call it before
  // Allocate(). GiveUpAll() invalidates both spans.
  void ReserveGlyphBytes(std::size_t bytes) noexcept { glyphBytes_ = bytes <= kBitmapBytes ? bytes : 0; }
  std::span<std::uint8_t> BitmapBytes() noexcept { return {bitmaps_.get(), bitmaps_ ? kBitmapBytes - glyphBytes_ : 0}; }
  std::span<std::uint8_t> GlyphBytes() noexcept {
    return bitmaps_ ? std::span(bitmaps_.get(), kBitmapBytes).last(glyphBytes_) : std::span<std::uint8_t>{};
  }

  // The numbers of calls to GivePagesUp() and GiveUpAll().
  std::size_t PagesGivenUp() const noexcept { return pagesGivenUp_; }
  std::size_t MemoryGivenUp() const noexcept { return memoryGivenUp_; }

 private:
  // Passes the memory for bitmaps to the panel.
  void PassBitmapBytes(ui::GlyphPanel& panel) noexcept;

  ReaderWorkspace* workspace_ = nullptr;
  std::unique_ptr<PagePictures> pictures_;
  std::size_t glyphBytes_ = 0;
  std::unique_ptr<std::uint8_t[]> bitmaps_;
  std::span<layout::Hyphenator> hyphenators_;
  bool givesUp_ = false;
  bool out_ = false;
#ifdef BN_TEST_PAGE_RESTORE
  StartupFailure startupFailure_ = StartupFailure::kNone;
  bool failDrawerRestore_ = false;
#endif
  std::size_t pagesGivenUp_ = 0;
  std::size_t memoryGivenUp_ = 0;
};

}  // namespace bn::reader
