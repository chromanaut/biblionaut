#pragma once

#include <cstdint>
#include <optional>

#include "core/clock.h"
#include "core/input.h"
#include "core/trace_stream.h"
#include "library/library_stats.h"
#include "library/library_tabs.h"
#include "library/settings_menu.h"
#include "settings/about.h"
#include "settings/settings_session.h"
#include "ui/desk.h"
#include "ui/panel_cycle.h"
#include "ui/screen_input.h"

namespace bn::reader {

// The screen of the Settings and Stats tabs. docs/screens.md (The settings
// beside the library) describes it.
//
// The screen switcher creates this object when the reader opens one of the
// tabs. It calls Enter() once, and then Tick() in each turn of the loop until
// Done().
//
// The screen saves a setting while the panel refreshes to show it. It saves the
// light's sliders only when the reader leaves their page, because the reader
// can move them many times. Before the device sleeps, the switcher saves any
// setting that the screen has not saved.
// LibraryStats saves its own changes.
class SettingsScreen final {
 public:
  // All of these, and everything that `about` points to, must outlast this
  // object. The desk must have started.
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

  // Call this once, when the desk is free. The mark begins on the first row.
  void Enter(std::uint16_t margin, bool hints, LibraryTab tab = LibraryTab::kSettings,
             LibraryStats stats = {}) noexcept;
  void OnInput(const core::InputEvent& event) noexcept;
  void Tick() noexcept;
  void Sleep() noexcept;
  bool Sleeping() const noexcept { return !cycle_.Awake(); }
  bool Resting() const noexcept { return cycle_.Resting(); }
  bool Idle() const noexcept;
  bool WorkWaiting() const noexcept;

  // Returns whether the reader has left the screen. The desk is then free.
  bool Done() const noexcept { return done_; }
  // Returns the tab that the reader chose, or kLibrary if the menu closed.
  LibraryTab TabAsked() const noexcept { return tabAsked_; }
  // Returns the next press that came after the reader left, for the next
  // screen.
  std::optional<core::InputEvent> NextInput() noexcept { return input_.NextInput(); }
  const ui::ControlMenu& Menu() const noexcept { return menu_.Shown(); }

 private:
  // Returns whether the screen must save a choice now. It waits while the
  // light's page is open.
  bool SaveDue() const noexcept { return menu_.ChoiceMade() && !menu_.Shown().PageOpen(); }
  void Save() noexcept;
  void Draw() noexcept;
  // Acts on the presses in the queue, and draws the menu once for all of them.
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
