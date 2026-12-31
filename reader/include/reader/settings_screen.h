#pragma once

#include <cstdint>
#include <optional>

#include "core/clock.h"
#include "core/input.h"
#include "core/trace_stream.h"
#include "reader/about.h"
#include "reader/library_tabs.h"
#include "reader/reading_stats.h"
#include "reader/settings_menu.h"
#include "reader/settings_session.h"
#include "ui/desk.h"
#include "ui/panel_cycle.h"
#include "ui/screen_input.h"

namespace bn::reader {

// The Settings and Stats tabs share a screen beside the library: the device's
// settings, which are the same for every book, with About, and the reading
// statistics. It has the panel while it shows, and draws at the shell's desk
// (docs/screens.md).
//
// It writes what the reader chose to the card while the panel refreshes to show the
// choice, so the reader does not wait for the write. A slider can take many values
// on the light's page, so it writes those once the reader has left that page. The
// shell saves whatever is not saved yet before the device sleeps.
//
// The shell makes one each time the reader comes here, and deletes it afterward.
class SettingsScreen final {
 public:
  // All of them, and what `about` points to, outlast it. The desk has started.
  SettingsScreen(ui::Desk& desk, SettingsSession& settings, const AboutDevice& about, core::Clock& clock,
                 core::TraceStream& stream) noexcept
      : desk_(desk),
        settings_(settings),
        clock_(clock),
        stream_(stream),
        menu_(settings.Device(), about, stream),
        cycle_(desk, clock, stream, "settings") {}
  SettingsScreen(const SettingsScreen&) = delete;
  SettingsScreen& operator=(const SettingsScreen&) = delete;
  ~SettingsScreen() = default;

  // Call once, when the desk is free. The mark begins on the first setting.
  void Enter(std::uint16_t margin, bool touch, bool hints, LibraryTab tab = LibraryTab::kSettings,
             const ReadingStats* stats = nullptr) noexcept;
  void OnInput(const core::InputEvent& event) noexcept;
  void Tick() noexcept;
  void Sleep() noexcept;
  bool Sleeping() const noexcept { return !cycle_.Awake(); }
  bool Resting() const noexcept { return cycle_.Resting(); }
  bool Idle() const noexcept;
  bool WorkWaiting() const noexcept;

  // Once Done(), the desk is free, and the shell switches tabs.
  bool Done() const noexcept { return done_; }
  LibraryTab TabAsked() const noexcept { return tabAsked_; }
  // Presses after the one that left belong to the next tab.
  std::optional<core::InputEvent> NextInput() noexcept { return input_.NextInput(); }
  // Whether the reader last used the screen, and not a button.
  bool Touched() const noexcept { return menu_.Shown().Lists().Frame().touch; }
  const ui::ControlMenu& Menu() const noexcept { return menu_.Shown(); }

 private:
  // Whether a choice is to be written to the card.
  bool SaveDue() const noexcept { return menu_.ChoiceMade() && !menu_.Shown().PageOpen(); }
  void Save() noexcept;
  void Draw() noexcept;
  // Acts on the presses that wait, and draws the menu once for all of them.
  void TakePresses() noexcept;

  ui::Desk& desk_;
  SettingsSession& settings_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  SettingsMenu menu_;
  ui::ScreenInput input_;
  ui::PanelCycle cycle_;
  std::uint16_t margin_ = 0;
  bool drawDue_ = false;
  bool done_ = false;
  LibraryTab tabAsked_ = LibraryTab::kLibrary;
};

}  // namespace bn::reader
