#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/byte_map.h"
#include "core/clock.h"
#include "core/display.h"
#include "core/input.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "epub/memory_budget.h"
#include "reader/book_shelf.h"
#include "reader/book_viewer.h"
#include "reader/device_settings.h"
#include "reader/library_screen.h"
#include "reader/settings_session.h"
#include "reader/workspace.h"
#include "ui/desk.h"
#include "ui/screen.h"

namespace bn::reader {

// The screens that the application shows for reading books, as the one Screen
// that App::Show() takes (docs/screens.md). The shell owns the desk, the
// shelf and the settings session that its screens use. It passes each call
// from the application to the screen that has the panel.
//
// The desk and the screens are one block of the heap. On a device without PSRAM,
// the order in which the screens allocate the rest of their memory decides how
// the heap is split up, and so which chapters can be imported
// (reader/page_memory.h).
class Shell final : public ui::Screen {
 public:
  // The parameters are the book viewer's (reader/book_viewer.h), and the display
  // and the fonts image's bytes are the desk's.
  Shell(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
        core::ByteMap& fonts, std::string_view defaultLanguage, std::uint16_t margin, const epub::MemoryBudget& budget);
  ~Shell() override;
  Shell(const Shell&) = delete;
  Shell& operator=(const Shell&) = delete;

  // Zero when the viewer uses individual heap allocations.
  std::size_t WorkspaceBytes() const noexcept { return workspace_.Bytes(); }
  // The book viewer, to set it up before Start().
  BookViewer& Book() noexcept { return book_; }

  // Install before the first page. A glyph source can borrow the decoder's
  // workspace while resolving a page, if the decoder is not using it.
  WorkspaceRegion& UseGlyphSource(ui::GlyphPanel::GlyphSource& source) noexcept {
    desk_.panel.UseGlyphSource(source);
    return workspace_.Primary();
  }

  // Has a half refresh show the first page, whichever screen draws it. Call
  // before Start().
  void StartWithHalfRefresh() noexcept { desk_.panel.StartWithHalfRefresh(); }

  DeviceSettings& Device() noexcept { return settings_.Device(); }

  // Automated page tests start with a book even on a fresh card.
  void OpenFirstIfMissing() noexcept { openFirst_ = true; }
  void Start() noexcept override;
  void OnInput(const core::InputEvent& event) noexcept override;
  void LightSwitched(std::uint16_t level) noexcept override { Device().LightSwitched(level); }
  void Tick() noexcept override;
  void Sleep() noexcept override;
  bool Resting() const noexcept override {
    return view_ == View::kLibrary ? library_.Resting() && !book_.SavingCount() : book_.Resting();
  }
  bool WorkWaiting() const noexcept override {
    return WarningDue() || view_ == View::kListing ||
           (view_ == View::kLibrary ? library_.WorkWaiting() || LibrarySaveDue() : book_.WorkWaiting());
  }
  bool Idle() const noexcept override {
    return !WarningDue() && view_ != View::kListing &&
           (view_ == View::kLibrary ? library_.Idle() && !book_.SavingCount() : book_.Idle());
  }
  const LibraryScreen* Library() const noexcept { return view_ == View::kLibrary ? &library_ : nullptr; }
  bool WantsLightSleep() const noexcept override { return book_.WantsLightSleep(); }
  // The same timeout applies while browsing the library.
  std::uint64_t SleepAfterUs() const noexcept override { return book_.SleepAfterUs(); }
  // The first page, note or library page counts, whichever the start shows.
  bool ReadyForTouch() const noexcept override { return book_.ReadyForTouch() || library_.ReadyForTouch(); }
  bool TakeSleepRequest() noexcept override { return view_ == View::kBook && book_.TakeSleepRequest(); }

 private:
  // Opens the book that the settings name, where the card holds it; on a
  // tour, or for a test, the first book; and otherwise shows the library.
  void Begin() noexcept;
  // Lists the first book, or on a tour the book after the open one, a turn
  // at a time, and opens it.
  void BeginListing(bool next) noexcept;
  void ListBooks() noexcept;
  void EnterLibrary() noexcept;
  // Gives the library the viewer's pictures for its covers, and what its row for
  // the open book shows, from the bundle and the page on the panel.
  void TellLibraryOpenBook() noexcept;
  bool WarningDue() const noexcept { return !library_.CardWarning() && book_.CardBlocked(); }
  void ShowCardWarning() noexcept;
  bool LibrarySaveDue() const noexcept { return book_.SavingCount() && (library_.Idle() || library_.Sleeping()); }

  ui::Desk desk_;
  ReaderWorkspace workspace_;
  BookShelf shelf_;
  SettingsSession settings_;
  BookViewer book_;
  LibraryScreen library_;
  enum class View : std::uint8_t { kListing, kBook, kLibrary };
  View view_ = View::kBook;
  bool openFirst_ = false;
  bool listingNext_ = false;  // The listing is for the book after the open one, on a tour.
};

}  // namespace bn::reader
