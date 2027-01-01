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

// The memory that the book viewer (reader/book_viewer.h) lays out and draws
// pages in, and how the viewer lends it to an import on a device without PSRAM
// (docs/book-viewer.md, What it does).
//
// The memory is the finder's and the drawer's, the page's pictures', the
// panel's, and the memory for a page's bitmaps (BitmapBytes()). The viewer
// passes the panel, the finder, and the drawer to each call, and this class
// owns the rest. An import that does not fit beside all of it fits beside the
// panel's memory and the memory for bitmaps, which the viewer keeps so that it
// can still draw the note that it is preparing the chapter: GivePagesUp() frees
// the rest. An import that does not fit beside those either has them freed
// too (GiveUpAll()). TakeBack() allocates again what either freed, except the
// pictures' memory, which PagePictures allocates as it needs it.
//
// The screen switcher can lend the viewer a workspace for its page and import
// buffers. If it leaves too little room to start, the viewer returns the
// workspace and tries again with individual heap allocations.
class PageMemory {
 public:
  // Bytes for a page's bitmaps (PageDrawer::Target::bitmaps): its drop caps,
  // either one as large as a letter's bitmap can be, 255 pixels each way, or
  // several smaller ones, its markers, and its small inline pictures.
  static constexpr std::size_t kBitmapBytes = 16384;

  // Allocates the memory once the panel has started: the finder's, with
  // `hyphenators`, which outlast this; the drawer's; the memory for bitmaps;
  // and the page's pictures, with what PagePictures takes. Returns false if any
  // of it could not be allocated.
  [[nodiscard]] bool Allocate(ui::GlyphPanel& panel, PageFinder& finder, PageDrawer& drawer,
                              std::span<layout::Hyphenator> hyphenators, core::Storage& storage, core::Clock& clock,
                              std::string_view picturesFolder, std::uint32_t levels,
                              ReaderWorkspace* workspace = nullptr) noexcept;

  // Whether the viewer frees its memory for an import, which a device without
  // PSRAM needs; and whether it has freed some of it.
  void GiveUpToImport() noexcept { givesUp_ = true; }
  bool GivesUp() const noexcept { return givesUp_; }
  bool Out() const noexcept { return out_; }
#ifdef BN_TEST_PAGE_RESTORE
  enum class StartupFailure : std::uint8_t { kNone, kBitmaps, kPictures };
  void FailWithWorkspace(StartupFailure failure) noexcept { startupFailure_ = failure; }
  void FailDrawerRestore() noexcept { failDrawerRestore_ = true; }
#endif

  // GivePagesUp() frees the memory of the finder, the drawer, and the page's
  // pictures. GiveUpAll() also frees the panel's memory and the memory for
  // bitmaps. Each stops the finder and the drawer.
  void GivePagesUp(PageFinder& finder, PageDrawer& drawer) noexcept;
  void GiveUpAll(ui::GlyphPanel& panel, PageFinder& finder, PageDrawer& drawer) noexcept;
  // Allocates again what GivePagesUp() or GiveUpAll() freed, the memory for
  // bitmaps first, from the memory that the importer used, and starts the
  // finder and the drawer. The pictures' memory waits until a picture needs it.
  // Returns false if any of the rest could not be allocated.
  [[nodiscard]] bool TakeBack(ui::GlyphPanel& panel, PageFinder& finder, PageDrawer& drawer) noexcept;

  // The page's pictures, and the memory for its bitmaps, once Allocate() has
  // succeeded.
  bool PictureJobWillWake() const noexcept { return pictures_ && pictures_->JobWillWake(); }
  PagePictures& Pictures() noexcept { return *pictures_; }
  // Before startup only. Share the existing allocation with a page
  // glyph source. Both spans expire when the panel returns its memory.
  void ReserveGlyphBytes(std::size_t bytes) noexcept { glyphBytes_ = bytes <= kBitmapBytes ? bytes : 0; }
  std::span<std::uint8_t> BitmapBytes() noexcept { return {bitmaps_.get(), bitmaps_ ? kBitmapBytes - glyphBytes_ : 0}; }
  std::span<std::uint8_t> GlyphBytes() noexcept {
    return bitmaps_ ? std::span(bitmaps_.get(), kBitmapBytes).last(glyphBytes_) : std::span<std::uint8_t>{};
  }

  // How many times the viewer freed its pages' memory, and all of its memory.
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
