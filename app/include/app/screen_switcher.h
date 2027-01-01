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
#include "core/power.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "epub/memory_budget.h"
#include "library/library_screen.h"
#include "library/library_stats.h"
#include "library/library_tabs.h"
#include "library/settings_screen.h"
#include "reader/book_viewer.h"
#include "settings/about.h"
#include "settings/device_settings.h"
#include "settings/settings_session.h"
#include "ui/desk.h"
#include "ui/screen.h"

namespace bn::reader {

// The screen that the application runs for reading books (App::Show()). It owns
// the book viewer, the library, and the screen of the Settings and Stats tabs,
// and passes each call from the application to the screen that has the panel. It
// also owns what those screens share: the desk, the book shelf, the settings
// session, and the workspace. docs/screens.md explains the design.
//
// Set the switcher up before Start(). ViewBook() (app/viewers.h) does this for
// an application.
//
// The switcher is one block of the heap, except the screen of the Settings and
// Stats tabs, which it allocates only while that screen has the panel. On a
// device without PSRAM, the order in which the screens allocate the rest of
// their memory decides which chapters can be imported (reader/page_memory.h).
class ScreenSwitcher final : public ui::Screen {
 public:
  // The book viewer's header explains the parameters (reader/book_viewer.h).
  ScreenSwitcher(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
                 core::ByteMap& fonts, std::string_view defaultLanguage, std::uint16_t margin,
                 const epub::MemoryBudget& budget);
  ~ScreenSwitcher() override;
  ScreenSwitcher(const ScreenSwitcher&) = delete;
  ScreenSwitcher& operator=(const ScreenSwitcher&) = delete;

  // Returns the size of the workspace, or 0 if the viewer allocates each piece
  // of memory separately.
  std::size_t WorkspaceBytes() const noexcept { return workspace_.Bytes(); }
  // Returns memory of the workspace that the viewer does not need for pages
  // (ReaderWorkspace::PageCache()). Call this before each use, because an import
  // can reclaim the memory.
  std::span<std::uint8_t> PageCache(std::size_t bytes, std::size_t minimumPrimary) noexcept {
    return workspace_.PageCache(bytes, minimumPrimary);
  }
  // The book viewer, to set it up before Start().
  BookViewer& Book() noexcept { return book_; }

  // Sets the device's name and serial number, which About in the library's
  // Settings tab shows (AboutDevice). Both must outlast the switcher.
  void NameDevice(std::string_view name, std::string_view serialNumber) noexcept {
    device_ = {.name = name, .serialNumber = serialNumber, .fonts = &desk_.fonts, .bodySizes = {}};
  }

  // The application owns the queue and drains it between ticks.
  // The switcher and both screens can check it between steps.
  void WatchInput(const core::Input& input) noexcept {
    pendingInput_ = &input;
    book_.WatchInput(input);
    library_.WatchInput(input);
  }

  void OfferGlyphSpace(std::size_t reserved) noexcept { desk_.panel.OfferSpare(reserved); }
  void LimitPlacements(std::size_t count) noexcept { desk_.panel.LimitPlacements(count); }

  // Sets where the panel gets its glyphs. Call it before the first page. Returns
  // the decoder's region of the workspace, which `source` may use while it
  // prepares a page's glyphs, if the decoder is not using the region.
  WorkspaceRegion& UseGlyphSource(ui::GlyphPanel::GlyphSource& source) noexcept {
    desk_.panel.UseGlyphSource(source);
    return workspace_.Primary();
  }

  // Uses a half refresh, not a full one, for the first page that any of the
  // screens shows. Call it before Start().
  void StartWithHalfRefresh() noexcept { desk_.panel.StartWithHalfRefresh(); }

  DeviceSettings& Device() noexcept { return settings_.Device(); }
  // Sets how the power key works, which determines whether the menus offer
  // Sleep, and what the sleep screen says about waking the device. Call before
  // Start().
  void SetPowerControls(core::PowerControls controls) noexcept {
    Device().OfferSleep(controls.key == core::PowerKey::kWakeOnly);
    desk_.wake = controls.wake;
  }

  // For automated tests: starts in a book even if the settings name none, or if
  // the device went to sleep in the library.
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
  // The library, or null while another screen has the panel.
  const LibraryScreen* Library() const noexcept { return view_ == View::kLibrary ? &library_ : nullptr; }
  // The screen of the Settings and Stats tabs, or null while another screen has
  // the panel.
  const SettingsScreen* Settings() const noexcept { return settingsScreen_.get(); }
  bool WantsLightSleep() const noexcept override { return book_.WantsLightSleep(); }
  // The library uses the book viewer's timeout.
  std::uint64_t SleepAfterUs() const noexcept override { return book_.SleepAfterUs(); }
  bool ReadyForTouch() const noexcept override { return book_.ReadyForTouch() || library_.ReadyForTouch(); }
  bool TakeSleepRequest() noexcept override { return Device().TakeSleepRequest(); }

 private:
  // Opens the book or shows the library, as docs/screens.md (The screen
  // switcher) explains.
  void Begin() noexcept;
  // Begins to list the folder for the first book, or, with `next`, for the book
  // after the open one. ListBooks() does one turn of the listing, and opens the
  // book that it finds.
  void BeginListing(bool next) noexcept;
  void ListBooks() noexcept;
  // Shows the library at `place`. An empty place is the library's first page.
  void EnterLibrary(const LibraryPlace& place = {}) noexcept;
  void EnterTab(LibraryTab tab) noexcept;
  // Loads the viewer's statistics from the card for the Stats tab. If the card
  // fails, the tab shows a message instead.
  LibraryStats LoadLibraryStats() noexcept;
  // Runs one turn while the library has the panel.
  void LibraryTurn() noexcept;
  // Runs one turn while the screen of the Settings and Stats tabs has the panel.
  void SettingsTurn() noexcept;
  // Lets the library make its covers in the viewer's memory for pictures, and
  // gives the library the texts of the open book's row.
  void TellLibraryOpenBook() noexcept;
  bool WarningDue() const noexcept { return !library_.CardWarning() && book_.CardBlocked(); }
  void ShowCardWarning() noexcept;
  // Saves three things for the next start: a flag to show the library, the
  // library's place, and the title of the book's part for the last book's row.
  void SaveAsleepInLibrary() noexcept;
  // Returns whether to save the next part of the open book's page count in this
  // turn: the screen that has the panel is idle, or waits to sleep.
  bool CountSaveDue() const noexcept;

  core::Clock& clock_;
  const core::Input* pendingInput_ = nullptr;
  core::TraceStream& stream_;
  ui::Desk desk_;
  ReaderWorkspace workspace_;
  BookShelf shelf_;
  SettingsSession settings_;
  BookViewer book_;
  LibraryScreen library_;
  AboutDevice device_;
  std::unique_ptr<SettingsScreen> settingsScreen_;  // Allocated only in View::kSettings.
  enum class View : std::uint8_t { kListing, kBook, kLibrary, kSettings };
  View view_ = View::kBook;
  // The saved book, if the run started in the library and has not opened a book
  // yet. Otherwise empty. Its texts are views into the settings, which do not
  // change them until a book opens.
  LastBook lastBook_;
  bool openFirst_ = false;
  bool listingNext_ = false;  // Whether the listing looks for the book after the open one, on a tour.
};

}  // namespace bn::reader
