#include "reader/page_memory.h"

#include <cstdint>
#include <memory>
#include <new>
#include <span>
#include <string_view>

#include "books/page_finder.h"
#include "books/page_pictures.h"
#include "core/clock.h"
#include "core/storage.h"
#include "layout/hyphenator.h"
#include "reader/page_drawer.h"
#include "reader/workspace_sizes.h"
#include "ui/glyph_panel.h"

namespace bn::reader {

bool PageMemory::Allocate(ui::GlyphPanel& panel, PageFinder& finder, PageDrawer& drawer,
                          std::span<layout::Hyphenator> hyphenators, core::Storage& storage, core::Clock& clock,
                          std::string_view picturesFolder, std::uint32_t levels, ReaderWorkspace* workspace) noexcept {
  hyphenators_ = hyphenators;
  const auto reserve = [&]() {
#ifdef BN_TEST_PAGE_RESTORE
    if (startupFailure_ == StartupFailure::kBitmaps) {
      return false;
    }
#endif
    // Allocate the memory for bitmaps before the small workspace block can
    // split the last free span that is big enough for it. Keep the heap
    // fallback's order.
    bitmaps_.reset(new (std::nothrow) std::uint8_t[kBitmapBytes]);
    if (!bitmaps_ || !workspace->Reserve(WorkspaceSizesFor(panel.PageWidth()))) {
      bitmaps_.reset();
      return false;
    }
    return true;
  };
  const auto start = [&]() {
    auto* layout = workspace_ ? &workspace_->Secondary() : nullptr;
    if (!finder.Start(hyphenators_, layout) || !drawer.Start(layout)) {
      return false;
    }
    if (!workspace_) {
      bitmaps_.reset(new (std::nothrow) std::uint8_t[kBitmapBytes]);
      if (!bitmaps_) {
        return false;
      }
    }
#ifdef BN_TEST_PAGE_RESTORE
    if (workspace_ && startupFailure_ == StartupFailure::kPictures) {
      return false;
    }
#endif
    pictures_.reset(new (std::nothrow)
                        PagePictures(storage, clock, picturesFolder, levels, panel.PageWidth(), workspace_));
    return pictures_ != nullptr;
  };

  if (givesUp_ && workspace && reserve()) {
    workspace_ = workspace;
    if (!start()) {
      // The reservation can leave too little room for the page pictures.
      // Return every borrower before the heap can reuse any block.
      drawer.Stop();
      finder.Stop();
      bitmaps_.reset();
      if (!workspace_->Unreserve()) {
        return false;
      }
      workspace_ = nullptr;
    }
  }
  if (!workspace_ && !start()) {
    return false;
  }
  PassBitmapBytes(panel);
  panel.UsePictureRows(pictures_.get());
  return true;
}

void PageMemory::GivePagesUp(PageFinder& finder, PageDrawer& drawer) noexcept {
  finder.Stop();
  drawer.Stop();
  pictures_->GiveBackMemory(/*keepBitmaps=*/true);
  out_ = true;
  ++pagesGivenUp_;
}

void PageMemory::GiveUpAll(ui::GlyphPanel& panel, PageFinder& finder, PageDrawer& drawer) noexcept {
  finder.Stop();
  drawer.Stop();
  pictures_->GiveBackMemory();
  panel.GiveBackMemory();
  bitmaps_.reset();
  out_ = true;
  ++memoryGivenUp_;
}

bool PageMemory::TakeBack(ui::GlyphPanel& panel, PageFinder& finder, PageDrawer& drawer) noexcept {
  if (workspace_ && !workspace_->SwitchTo(ReaderWorkspace::Use::kPages)) {
    return false;
  }
  out_ = false;
  // The memory for bitmaps and the list first, from the memory that the
  // importer used, as at the viewer's Start(), where the viewer freed them.
  if (!bitmaps_) {
    bitmaps_.reset(new (std::nothrow) std::uint8_t[kBitmapBytes]);
    PassBitmapBytes(panel);
  }
  const bool panelBack = panel.TakeMemoryBack();
  const bool finderStarted = finder.Start(hyphenators_, workspace_ ? &workspace_->Secondary() : nullptr);
#ifdef BN_TEST_PAGE_RESTORE
  // Leave the drawer stopped to simulate a partial restoration without
  // exhausting the host heap or changing any other allocation.
  if (failDrawerRestore_) {
    return false;
  }
#endif
  const bool drawerStarted = drawer.Start(workspace_ ? &workspace_->Secondary() : nullptr);
  return bitmaps_ && panelBack && finderStarted && drawerStarted;
}

void PageMemory::PassBitmapBytes(ui::GlyphPanel& panel) noexcept {
  if (bitmaps_) {
    panel.UseBitmaps(BitmapBytes());
  }
}

}  // namespace bn::reader
