#pragma once

#include <cstdint>
#include <string_view>

#include "core/clock.h"
#include "core/trace_stream.h"
#include "ui/desk.h"
#include "ui/glyph_panel.h"
#include "ui/screen_input.h"

namespace bn::ui {

// Runs the panel for a screen that shows one page at a time: shows a page,
// starts the panel again after a failure, and puts the panel to sleep. The
// screen decides what to draw and when (docs/screens.md, Following the panel).
//
// In each turn, check these in order:
//
//   1. Resting(): do nothing more.
//   2. Down(): the panel failed. Call TryAgain(). If it returns true, draw the
//      page again.
//   3. Showing(): call Follow().
//   4. Awake() is false: the device is about to sleep. Finish other work, wait
//      for the panel to be at rest, and then call SleepStep() in each turn
//      until Resting().
//
// Used by one task.
class PanelCycle final {
 public:
  // The longest time that Follow() works. It can take longer, because the panel
  // finishes the strip that it has begun.
  static constexpr std::uint64_t kTurnUs = 20'000;

  // `who` begins each log line. All four must outlast this object.
  PanelCycle(Desk& desk, core::Clock& clock, core::TraceStream& stream, std::string_view who) noexcept
      : desk_(desk), clock_(clock), stream_(stream), who_(who) {}

  // Call when the screen gets the desk. Forgets a failure and a request to
  // sleep.
  void Begin() noexcept {
    showing_ = false;
    down_ = false;
    stage_ = Stage::kAwake;
  }

  // Begins to show the page that the screen has drawn. The panel must be at
  // rest.
  void Show(GlyphPanel::Change change) noexcept;
  // Returns whether the panel is still showing the page.
  bool Showing() const noexcept { return showing_; }
  // Advances the page that the panel is showing, and tells `input` when the
  // panel has shown it (ScreenInput::Shown()). Skips the page's grays if a press
  // is ready in `input`, a request to sleep is waiting, or `hurry` is set.
  // Returns kShown once the panel has shown the page, and kWaiting if the screen
  // can do other work meanwhile. Before it returns kFailed, it calls Failed().
  GlyphPanel::Turn Follow(std::uint64_t now, ScreenInput& input, bool hurry = false) noexcept;
  // Returns the time at which the panel finished showing the last page.
  std::uint64_t ShownAt() const noexcept { return shownAt_; }
  // Returns whether the panel has ever shown a page of the screen, or has
  // failed (Screen::ReadyForTouch()). Begin() forgets a failure, but not that
  // the panel has shown a page.
  bool ReadyForTouch() const noexcept { return shown_ || down_; }

  // Call when the panel has failed. Logs that, and discards the presses,
  // because the reader would not see their effect.
  void Failed(ScreenInput& input) noexcept;
  bool Down() const noexcept { return down_; }
  // Starts the panel again if `input` has a press, and discards the press.
  // Returns whether the panel started. The screen must then draw its page, and
  // `input` drops taps until the panel shows it. If a request to sleep is
  // waiting, leaves the panel as it is, and Resting() becomes true.
  [[nodiscard]] bool TryAgain(ScreenInput& input) noexcept;

  // Requests sleep, and discards the presses.
  void Sleep(ScreenInput& input) noexcept;
  bool Awake() const noexcept { return stage_ == Stage::kAwake; }
  // Returns whether sleep is requested and the band is not drawn yet.
  bool SleepAsked() const noexcept { return stage_ == Stage::kAsked; }
  // Returns whether the panel is asleep, or can do nothing more.
  bool Resting() const noexcept { return stage_ == Stage::kAsleep; }
  // Does the next step: draws `line` in a band at the foot of the page, and
  // then puts the panel to sleep. Call only if the panel is at rest.
  void SleepStep(std::string_view line, std::uint16_t margin) noexcept;
  // Makes SleepStep() leave the page as it is, without a band.
  void SkipBand() noexcept { stage_ = Stage::kBand; }
  // Call if the screen cannot draw. Resting() then returns true.
  void GiveUp() noexcept { stage_ = Stage::kAsleep; }

 private:
  enum class Stage : std::uint8_t { kAwake, kAsked, kBand, kAsleep };

  Desk& desk_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  std::string_view who_;
  std::uint64_t shownAt_ = 0;
  bool showing_ = false;
  bool shown_ = false;
  bool down_ = false;
  Stage stage_ = Stage::kAwake;
};

}  // namespace bn::ui
