#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_map.h"
#include "core/clock.h"
#include "core/display.h"
#include "core/input.h"
#include "core/trace_stream.h"
#include "ui/actions.h"
#include "ui/controls.h"
#include "ui/desk.h"
#include "ui/glyph_panel.h"
#include "ui/screen.h"

namespace bn::reader {

// Shows a page with two sliders that set nothing, in place of the test pattern,
// to try the controls (ui/controls.h) on a panel. ViewControls()
// (app/viewers.h) sets it up. In docs/controls.md, Changing a control explains
// what the buttons and a finger do. The controls viewer explains when the viewer
// draws the page again, and what it logs.
//
// Call UseButtonRow() if the device has a row of buttons, then Start() once, and
// then Tick() often. Tick() works for about kSliceUs and does not wait for the
// panel.
//
// Used by one task.
class ControlsViewer final : public ui::Screen {
 public:
  enum class State : std::uint8_t {
    kNotStarted,
    kReady,
    kFailed,  // The fonts image is not usable, the panel failed, or there was not enough memory.
    kAsleep,
  };

  // The margin around the page, in pixels.
  static constexpr std::uint16_t kMargin = 24;
  // About how long one Tick() works, in microseconds.
  static constexpr std::uint64_t kSliceUs = 20'000;

  // `fonts` holds the bytes of the fonts image (draw/font.h). All of these must
  // outlast the viewer.
  ControlsViewer(core::Display& display, core::Clock& clock, core::TraceStream& stream, core::ByteMap& fonts);
  ~ControlsViewer() override;
  ControlsViewer(const ControlsViewer&) = delete;
  ControlsViewer& operator=(const ControlsViewer&) = delete;

  // Sets whether the device has a row of four buttons below the page. If it has,
  // the page labels them, and Confirm marks the next slider. Otherwise Confirm
  // changes the marked slider, because the device may have no Left or Right. The
  // default is false. Call before Start().
  void UseButtonRow(bool has) noexcept;
  bool ButtonRow() const noexcept { return buttonRow_; }

  void Start() noexcept override;
  void OnInput(const core::InputEvent& event) noexcept override;
  void Tick() noexcept override;
  void Sleep() noexcept override;
  bool Resting() const noexcept override { return state_ == State::kAsleep || state_ == State::kFailed; }
  bool WorkWaiting() const noexcept override;

  State CurrentState() const noexcept { return state_; }
  std::span<const ui::Control> Sliders() const noexcept { return sliders_; }
  // How many pages the panel has shown.
  std::size_t Shown() const noexcept { return shown_; }
  // The positions of the rows on the last page drawn, and that page's glyphs.
  const ui::PartSpots& Spots() const noexcept { return spots_; }
  std::span<const ui::GlyphPanel::Placed> Glyphs() const noexcept { return desk_.panel.Glyphs(); }

 private:
  enum class Phase : std::uint8_t {
    kIdle,
    kShowing,  // The panel is showing the page.
  };

  // Draws the page with the current values, and begins to show it.
  void DrawPage() noexcept;
  // Logs the value of slider `index`. `by` names what set it.
  void LogSet(std::size_t index, const char* by) noexcept;
  void Finished() noexcept;
  void Fail() noexcept;

  core::Clock& clock_;
  core::TraceStream& stream_;
  ui::Desk desk_;

  State state_ = State::kNotStarted;
  Phase phase_ = Phase::kIdle;
  bool sleepAsked_ = false;
  bool changed_ = false;  // Whether the page has changed while a finger holds a slider.
  bool dirty_ = false;    // Whether the viewer must draw the page again.
  bool buttonRow_ = false;
  bool firstShown_ = false;
  std::size_t shown_ = 0;

  std::array<ui::Control, 2> sliders_{ui::Control{.value = 50, .most = 100, .step = 5},
                                      ui::Control{.value = 5, .most = 10, .step = 1}};
  ui::ControlPage page_{sliders_, ui::ControlPage::Select::kChange};  // UseButtonRow() replaces it.
  ui::PartSpots spots_;
  ui::MenuFinger finger_;
  std::array<std::uint16_t, 2> drawn_{};  // The values on the last page drawn.
};

}  // namespace bn::reader
