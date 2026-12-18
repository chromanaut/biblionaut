#pragma once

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
#include "reader/desk.h"
#include "reader/library_screen.h"
#include "reader/screen.h"
#include "reader/settings_keeper.h"

namespace bn::reader {

// The screens that the application shows for reading books, as the one Screen
// that App::Show() takes (docs/screens.md). The shell owns the desk, the
// shelf and the settings keeper that its screens use. It passes each call
// from the application to the screen that has the panel.
//
// The desk and the screens are one block of the heap. On a device without PSRAM,
// the order in which the screens allocate the rest of their memory decides how
// the heap is split up, and so which chapters can be imported
// (reader/page_memory.h).
class Shell final : public Screen {
 public:
  // The parameters are the book viewer's (reader/book_viewer.h), and the display
  // and the fonts image's bytes are the desk's.
  Shell(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
        core::ByteMap& fonts, std::string_view defaultLanguage, std::uint16_t margin, const epub::MemoryBudget& budget);
  ~Shell() override;
  Shell(const Shell&) = delete;
  Shell& operator=(const Shell&) = delete;

  // The book viewer, to set it up before Start().
  BookViewer& Book() noexcept { return book_; }

  void Start() noexcept override { book_.Start(); }
  void OnInput(const core::InputEvent& event) noexcept override;
  void Tick() noexcept override;
  void Sleep() noexcept override;
  bool Resting() const noexcept override { return inLibrary_ ? library_.Resting() : book_.Resting(); }
  bool WorkWaiting() const noexcept override { return inLibrary_ ? library_.WorkWaiting() : book_.WorkWaiting(); }
  bool Idle() const noexcept override { return inLibrary_ ? library_.Idle() : book_.Idle(); }
  const LibraryScreen* Library() const noexcept { return inLibrary_ ? &library_ : nullptr; }
  bool WantsLightSleep() const noexcept override { return book_.WantsLightSleep(); }
  // The same timeout applies while browsing the library.
  std::uint64_t SleepAfterUs() const noexcept override { return book_.SleepAfterUs(); }

 private:
  Desk desk_;
  BookShelf shelf_;
  SettingsKeeper keeper_;
  BookViewer book_;
  LibraryScreen library_;
  bool inLibrary_ = false;
};

}  // namespace bn::reader
