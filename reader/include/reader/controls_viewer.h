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
#include "draw/font.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "reader/controls.h"
#include "reader/glyph_panel.h"
#include "reader/menu_drawer.h"
#include "reader/screen.h"

namespace bn::reader {

// What the application shows in place of the test pattern when it is asked to
// (ViewControls(), reader/viewers.h): a page of controls (reader/controls.h)
// that sets nothing, for trying the controls on a panel, with the buttons and
// with a finger, apart from the screens that use them. It has two sliders:
//
//   Light     0 to 100, in steps of 5
//   Warmth    0 to 10, in steps of 1
//
// The buttons act on the page as its actions do (reader/actions.h): Right
// raises the marked slider, Left lowers it, and Up, Down and Confirm mark the
// other. On a touch panel, a finger sets a slider where it lands on its
// row and follows the finger as it slides (ControlPage::Finger()). Back, by
// button or by touch, leaves the page as it is.
//
// The viewer draws the page with MenuDrawer, with Back in its title bar once a
// finger has touched the panel, and with what the buttons do at its foot on a
// device with a row of them there (UseButtonRow()). It draws the page again
// after each press that changes it, with a fast refresh, once the panel is
// free. While a finger holds a slider, it draws nothing, and draws the page
// once when the finger lifts: each refresh during a slide would leave a
// trace of the old knob, and on a real panel would show the value too late
// to steer by. A screen whose slider sets something the person can see or
// feel at once, such as a light, sets it at each move. While a page's
// refresh has not begun, the viewer abandons it for one with the newer
// values.
//
// It logs each value that a button sets, and the value a slider has when the
// finger that holds it lifts. For each page shown, it logs the values it
// shows, the refresh, and how long it took; and after the first, where the
// sliders' rows are on the page.
//
// Nothing here waits: Tick() works for about kSliceUs and returns.
class ControlsViewer final : public Screen {
 public:
  enum class State : std::uint8_t {
    kNotStarted,
    kReady,
    kFailed,  // The image is not a fonts image, the panel failed, or there was no memory.
    kAsleep,
  };

  // The space left around the page, in pixels.
  static constexpr std::uint16_t kMargin = 24;
  // How long Tick() gives the panel before it returns.
  static constexpr std::uint64_t kSliceUs = 20'000;

  // `fonts` holds the bytes of the fonts image (draw/font.h); it outlives
  // the viewer.
  ControlsViewer(core::Display& display, core::Clock& clock, core::TraceStream& stream, core::ByteMap& fonts);
  ~ControlsViewer() override;
  ControlsViewer(const ControlsViewer&) = delete;
  ControlsViewer& operator=(const ControlsViewer&) = delete;

  // Whether the device has a row of four buttons below the page, which the page
  // then labels; it does not unless this says so. Call before Start(). On a
  // device with the row, Confirm marks the next slider. A device without it
  // may have no Left or Right, as the Metalio E-Ink 4 Plus has none, so there
  // Confirm changes the marked slider (ControlPage::Select::kChange).
  void UseButtonRow(bool has) noexcept;
  bool ButtonRow() const noexcept { return buttonRow_; }

  void Start() noexcept override;
  void OnInput(const core::InputEvent& event) noexcept override;
  void Tick() noexcept override;
  void Sleep() noexcept override;
  bool Resting() const noexcept override { return state_ == State::kAsleep || state_ == State::kFailed; }
  bool WorkWaiting() const noexcept override;
  bool TakesTouches() const noexcept override { return true; }

  State CurrentState() const noexcept { return state_; }
  // The sliders, as the buttons and the finger have left them.
  std::span<const Control> Sliders() const noexcept { return sliders_; }
  // How many pages have been shown, and where the last one drawn put its
  // rows.
  std::size_t Shown() const noexcept { return shown_; }
  const RowSpots& Spots() const noexcept { return spots_; }
  // The page laid out last.
  std::span<const GlyphPanel::Placed> Glyphs() const noexcept { return panel_.Glyphs(); }

 private:
  enum class Phase : std::uint8_t {
    kIdle,
    kShowing,  // The panel showing the page.
  };

  // Lays out the page with the sliders' values now, and asks the panel to
  // show it.
  void DrawPage() noexcept;
  // Logs that slider `index` is set, by a button or a finger's lift.
  void LogSet(std::size_t index, const char* by) noexcept;
  void Finished() noexcept;
  void Fail() noexcept;

  core::Display& display_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  core::ByteMap& fontMap_;

  State state_ = State::kNotStarted;
  Phase phase_ = Phase::kIdle;
  bool sleepAsked_ = false;
  bool changed_ = false;  // The page has changed while a finger holds a slider,
  bool dirty_ = false;    // and has changed since it was drawn, with no finger holding one.
  bool touched_ = false;  // A finger has touched the panel.
  bool buttonRow_ = false;
  bool firstShown_ = false;
  std::size_t shown_ = 0;

  draw::FontImage fonts_;
  layout::FaceMeasure measure_;
  layout::FaceSetting setting_{fonts_, measure_};
  MenuDrawer drawer_{setting_, measure_};
  GlyphPanel panel_;

  std::array<Control, 2> sliders_{Control{.value = 50, .most = 100, .step = 5},
                                  Control{.value = 5, .most = 10, .step = 1}};
  ControlPage page_{sliders_, ControlPage::Select::kChange};  // As for a device without a row of buttons.
  RowSpots spots_;
  std::array<std::uint16_t, 2> drawn_{};  // The values on the page drawn last.
};

}  // namespace bn::reader
