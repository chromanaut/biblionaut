#pragma once

#include <cstdint>
#include <string_view>

#include "core/clock.h"
#include "core/trace_stream.h"
#include "ui/desk.h"
#include "ui/glyph_panel.h"
#include "ui/screen_input.h"

namespace bn::ui {

// What a screen that shows one page at a time does with the panel, whatever is on
// the page: it follows a page until the panel has shown it, starts the panel again
// after a failure, and puts the panel to sleep. The library and the settings each
// have one. The screen keeps what it draws, and when.
//
// At each turn, the screen asks in this order:
//
//   1. Resting(): there is nothing more to do.
//   2. Down(): the panel failed. TryAgain() starts it again at the next press, and
//      the screen then draws its page once more.
//   3. Showing(): the panel is showing a page. Follow() advances it.
//   4. Awake() is false: the device is to sleep. Once the screen has nothing to finish
//      and the panel is at rest, SleepStep() draws the band and then puts the
//      panel to sleep.
//
// Used by one task.
class PanelCycle final {
 public:
  // The most time that Follow() works for before it returns, but for the end of
  // the strip that it is on.
  static constexpr std::uint64_t kTurnUs = 20'000;

  // `who` begins each line that it logs. All four outlast it.
  PanelCycle(Desk& desk, core::Clock& clock, core::TraceStream& stream, std::string_view who) noexcept
      : desk_(desk), clock_(clock), stream_(stream), who_(who) {}

  // The screen has the desk from now on. Forgets a failure and a request to sleep.
  void Begin() noexcept {
    showing_ = false;
    down_ = false;
    stage_ = Stage::kAwake;
  }

  // Shows what the screen has drawn at the desk. The panel must be at rest.
  void Show(GlyphPanel::Change change) noexcept;
  // Whether the panel has not finished showing it.
  bool Showing() const noexcept { return showing_; }
  // Advances the page that the panel is showing, whose refresh a press in `input`,
  // a request to sleep or `hurry` cuts short. Returns what the panel did: kShown,
  // once, when it has shown the page; kFailed once Failed() has been called for it;
  // and kWaiting while it needs nothing, when the screen can do other work.
  GlyphPanel::Turn Follow(std::uint64_t now, ScreenInput& input, bool hurry = false) noexcept;
  // When it finished showing the last page.
  std::uint64_t ShownAt() const noexcept { return shownAt_; }
  // Whether the panel has shown a page of the screen, or has failed
  // (Screen::ReadyForTouch()). Begin() does not reset this.
  bool ReadyForTouch() const noexcept { return shown_ || down_; }

  // The panel failed: drops the presses, whose effect nobody would see, and waits
  // for another.
  void Failed(ScreenInput& input) noexcept;
  bool Down() const noexcept { return down_; }
  // While the panel is down: starts it again if `input` has a press, which it
  // drops. Returns whether the panel started, and the screen draws its page. A
  // panel that is down needs nothing before the device sleeps.
  [[nodiscard]] bool TryAgain(ScreenInput& input) noexcept;

  // Asks for sleep, and drops the presses.
  void Sleep(ScreenInput& input) noexcept;
  bool Awake() const noexcept { return stage_ == Stage::kAwake; }
  bool SleepAsked() const noexcept { return stage_ == Stage::kAsked; }
  // The panel is asleep, or there is nothing more to do with it.
  bool Resting() const noexcept { return stage_ == Stage::kAsleep; }
  // Takes the next step to sleep: draws `line` in a band across the page's foot, or
  // puts the panel to sleep once it has shown that.
  void SleepStep(std::string_view line, std::uint16_t margin) noexcept;
  // Leaves the page as it is, in place of drawing the band.
  void SkipBand() noexcept { stage_ = Stage::kBand; }
  // The screen cannot draw.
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
