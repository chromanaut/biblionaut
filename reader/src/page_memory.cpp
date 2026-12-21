#include "reader/page_memory.h"

#include <cstdint>
#include <memory>
#include <new>
#include <span>
#include <string_view>

#include "core/clock.h"
#include "core/storage.h"
#include "layout/hyphenator.h"
#include "reader/glyph_panel.h"
#include "reader/page_drawer.h"
#include "reader/page_finder.h"
#include "reader/page_pictures.h"

namespace bn::reader {

bool PageMemory::Allocate(GlyphPanel& panel, PageFinder& finder, PageDrawer& drawer,
                          std::span<layout::Hyphenator> hyphenators, core::Storage& storage, core::Clock& clock,
                          std::string_view cacheFolder, std::uint32_t levels) noexcept {
  hyphenators_ = hyphenators;
  const bool finderStarted = finder.Start(hyphenators_);
  const bool drawerStarted = drawer.Start();
  letters_.reset(new (std::nothrow) std::uint8_t[kLetterBytes]);
  UseLetters(panel);
  pictures_.reset(new (std::nothrow) PagePictures(storage, clock, cacheFolder, levels, panel.PageWidth()));
  if (pictures_) {
    panel.UsePictureRows(pictures_.get());
  }
  return finderStarted && drawerStarted && letters_ && pictures_;
}

void PageMemory::GivePagesUp(PageFinder& finder, PageDrawer& drawer) noexcept {
  finder.Stop();
  drawer.Stop();
  pictures_->GiveBackMemory(/*keepOwn=*/true);
  out_ = true;
  ++pagesGivenUp_;
}

void PageMemory::GiveUpAll(GlyphPanel& panel, PageFinder& finder, PageDrawer& drawer) noexcept {
  finder.Stop();
  drawer.Stop();
  pictures_->GiveBackMemory();
  panel.GiveBackMemory();
  letters_.reset();
  out_ = true;
  ++memoryGivenUp_;
}

bool PageMemory::TakeBack(GlyphPanel& panel, PageFinder& finder, PageDrawer& drawer) noexcept {
  out_ = false;
  // The letters and the list first, from the memory that the importer used, as
  // at the viewer's Start(), where the viewer freed them.
  if (!letters_) {
    letters_.reset(new (std::nothrow) std::uint8_t[kLetterBytes]);
    UseLetters(panel);
  }
  const bool panelBack = panel.TakeMemoryBack();
  const bool finderStarted = finder.Start(hyphenators_);
#ifdef BN_TEST_PAGE_RESTORE
  // Leave the drawer stopped to simulate a partial restoration without
  // exhausting the host heap or changing any other allocation.
  if (failDrawerRestore_) {
    return false;
  }
#endif
  const bool drawerStarted = drawer.Start();
  return letters_ && panelBack && finderStarted && drawerStarted;
}

void PageMemory::UseLetters(GlyphPanel& panel) noexcept {
  if (letters_) {
    panel.UseOwnPictures({letters_.get(), kLetterBytes});
  }
}

}  // namespace bn::reader
