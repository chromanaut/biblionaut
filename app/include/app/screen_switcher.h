#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

#include "books/book_shelf.h"
#include "books/workspace.h"
#include "core/byte_map.h"
#include "core/clock.h"
#include "core/display.h"
#include "core/input.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "epub/memory_budget.h"
#include "library/library_screen.h"
#include "library/library_stats.h"
#include "library/library_tabs.h"
#include "library/settings_screen.h"
#include "reader/book_viewer.h"
#include "settings/device_settings.h"
#include "settings/settings_session.h"
#include "ui/desk.h"
#include "ui/screen.h"

namespace bn::reader {

// The screens that the application shows for reading books, as the one Screen
// that App::Show() takes (docs/screens.md). The screen switcher owns the desk,
// the shelf and the settings session that its screens use. It passes each call
// from the application to the screen that has the panel.
//
// The desk, the book viewer and the library are one block of the heap. On a device
// without PSRAM, the order in which the screens allocate the rest of their memory
// decides how the heap is split up, and so which chapters can be imported
// (reader/page_memory.h). The settings' screen has a block of its own, only while
// it shows, so that reading a book never pays for it.
class ScreenSwitcher final : public ui::Screen {
 public:
  // The parameters are the book viewer's (reader/book_viewer.h), and the display
  // and the fonts image's bytes are the desk's.
  ScreenSwitcher(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
                 core::ByteMap& fonts, std::string_view defaultLanguage, std::uint16_t margin,
                 const epub::MemoryBudget& budget);
  ~ScreenSwitcher() override;
  ScreenSwitcher(const ScreenSwitcher&) = delete;
  ScreenSwitcher& operator=(const ScreenSwitcher&) = delete;

  // Zero when the viewer uses individual heap allocations.
  std::size_t WorkspaceBytes() const noexcept { return workspace_.Bytes(); }
  // Optional surplus while reading. Reacquire after every import.
  std::span<std::uint8_t> PageCache(std::size_t bytes, std::size_t minimumPrimary) noexcept {
    return workspace_.PageCache(bytes, minimumPrimary);
  }
  // The book viewer, to set it up before Start().
  BookViewer& Book() noexcept { return book_; }

  void WatchInput(const core::Input& input) noexcept {
    book_.WatchInput(input);
    library_.WatchInput(input);
  }

  void OfferGlyphSpace(std::size_t reserved) noexcept { desk_.panel.OfferSpare(reserved); }
  void LimitPlacements(std::size_t count) noexcept { desk_.panel.LimitPlacements(count); }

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

  // Automated page tests start with a book even on a fresh card, or where the
  // device went to sleep in the library.
  void OpenFirstIfMissing() noexcept { openFirst_ = true; }
  void Start() noexcept override;
  void OnInput(const core::InputEvent& event) noexcept override;
  void LightSwitched(std::uint16_t level) noexcept override { Device().LightSwitched(level); }
  void Tick() noexcept override;
  void Sleep() noexcept override;
  void SleepOnEmptyBattery() noexcept override;
  bool Resting() const noexcept override;
  bool WorkWaiting() const noexcept override;
  bool Idle() const noexcept override;
  // The library and the screen shared by Settings and Stats.
  const LibraryScreen* Library() const noexcept { return view_ == View::kLibrary ? &library_ : nullptr; }
  const SettingsScreen* Settings() const noexcept { return settingsScreen_.get(); }
  bool WantsLightSleep() const noexcept override { return book_.WantsLightSleep(); }
  // The same timeout applies while browsing the library.
  std::uint64_t SleepAfterUs() const noexcept override { return book_.SleepAfterUs(); }
  // The first page, note or library page counts, whichever the start shows.
  bool ReadyForTouch() const noexcept override { return book_.ReadyForTouch() || library_.ReadyForTouch(); }
  bool TakeSleepRequest() noexcept override { return view_ == View::kBook && book_.TakeSleepRequest(); }

 private:
  // Opens the book that the settings name, where the card holds it, or shows the
  // library with that book first if the device went to sleep there; on a tour, or
  // for a test, opens the first book; and otherwise shows the library.
  void Begin() noexcept;
  // Lists the first book, or on a tour the book after the open one, a turn
  // at a time, and opens it.
  void BeginListing(bool next) noexcept;
  void ListBooks() noexcept;
  // Shows the library, after the book or after the settings. `touch` is whether
  // the reader last used the screen, and not a button.
  void EnterLibrary(bool touch) noexcept;
  void EnterTab(LibraryTab tab, bool touch) noexcept;
  // Loads the viewer's statistics from the card, and returns what the Stats tab
  // shows of them. If the card fails, the tab says so, and the next opening of
  // the tab tries again.
  LibraryStats LoadLibraryStats() noexcept;
  // What a turn does while the library, or the settings, show.
  void LibraryTurn() noexcept;
  void SettingsTurn() noexcept;
  // Gives the library the viewer's pictures for its covers, and what its row for
  // the open book shows, from the bundle and the page on the panel.
  void TellLibraryOpenBook() noexcept;
  bool WarningDue() const noexcept { return !library_.CardWarning() && book_.CardBlocked(); }
  void ShowCardWarning() noexcept;
  // Saves that the device sleeps in the library, and which part of the book its row
  // there names.
  void SaveAsleepInLibrary() noexcept;
  // Whether to finish saving the old book's page count now, while the library or
  // the settings have nothing to do, or before they put the panel to sleep.
  bool CountSaveDue() const noexcept;

  core::Clock& clock_;
  core::TraceStream& stream_;
  ui::Desk desk_;
  ReaderWorkspace workspace_;
  BookShelf shelf_;
  SettingsSession settings_;
  BookViewer book_;
  LibraryScreen library_;
  std::unique_ptr<SettingsScreen> settingsScreen_;  // Only in kSettings.
  enum class View : std::uint8_t { kListing, kBook, kLibrary, kSettings };
  View view_ = View::kBook;
  // The saved book, while the shelf has opened no book since a start in the library,
  // and otherwise empty. Views the texts in the settings, which stay the same until a
  // book opens.
  LastBook lastBook_;
  bool openFirst_ = false;
  bool listingNext_ = false;  // The listing is for the book after the open one, on a tour.
};

}  // namespace bn::reader
