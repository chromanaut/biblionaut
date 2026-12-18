#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "core/clock.h"
#include "core/display.h"
#include "core/input.h"
#include "reader/viewer_menu.h"

namespace bn::reader {

// Until the application has pages to show, this is what it does with the panel
// and the buttons: it shows the test pattern, and the buttons step through the
// pattern's four pictures the way they will turn pages.
//
//   at start         picture 1, with a full refresh
//   Down or Right    the next picture, with a fast refresh
//   Up or Left       the previous picture, with a fast refresh
//   Confirm          the same picture again, with a half refresh
//   Back             the same picture again, with a full refresh
//
// The Power button belongs to the application, which uses it to sleep, and
// calls Sleep() to put the panel to sleep.
//
// Code can also turn to the next picture, as Down does (Turn()), and end
// with a screen all black (Close()); the power check does both
// (checks/power_check.h).
//
// This viewer is the smallest piece of code that goes all the way from a
// button to the panel, so its trace is the first measure of how long that
// takes: the trace records each press that leads to a refresh, from the moment
// the button went down to the moment the refresh started, and the panel's own
// time follows.
//
// The viewer records a press made while the panel is busy, and acts on it
// when the panel is free; it adds several such presses up and acts on them
// together. The panel keeps its drive voltages on for two seconds after a
// refresh, for the next press. Once a picture is showing, the viewer has the
// panel write the one after it ahead (core::Display::Prepare()), so that Down
// has only to start the refresh. Nothing here waits: Tick() runs the panel for
// a slice of time and returns.
class PatternViewer {
 public:
  enum class State : std::uint8_t {
    kNotStarted,
    kReady,
    kFailed,  // The panel failed to start, rejected something, or never finished what it was doing.
    kAsleep,  // The application called Sleep(), and the panel is asleep.
  };

  PatternViewer(core::Display& display, core::Clock& clock) noexcept : display_(display), clock_(clock) {}

  // Sets the panel up and shows the first picture.
  void Start() noexcept;
  // Handles button presses and touch events, including the refresh menu.
  void OnInput(const core::InputEvent& event) noexcept;
  // Turns to the next picture, as a press of Down does. It counts as no
  // press, and the trace records no time from a press to the refresh.
  void Turn() noexcept;
  // Ends with a screen all black: once the refresh in progress, if there
  // is one, is over, Tick() shows the screen with a full refresh and then
  // puts the panel to sleep, as Sleep() does. The viewer drops the presses
  // it has not acted on yet, and accepts none from then on. Does nothing
  // unless the viewer is ready.
  void Close() noexcept;
  // Moves on when the panel and the clock allow. Call often.
  void Tick() noexcept;
  // Puts the panel to sleep, so that the device can sleep. Once the refresh in
  // progress, if there is one, is over, Tick() puts the panel to sleep
  // (core::Display::Sleep()), and the state becomes kAsleep. The picture stays
  // on the panel. The viewer drops the presses it has not acted on yet, and
  // accepts none from then on.
  void Sleep() noexcept;

  State CurrentState() const noexcept { return state_; }
  // The picture most recently sent to the panel, 1 to 4: 0 before the first.
  // The screen all black that Close() shows is not counted as one.
  std::uint8_t Picture() const noexcept { return picture_; }

  // Whether Tick() has nothing to do: the panel is not busy, no press is
  // waiting, and the next picture has been written ahead where the panel can
  // accept it. The panel may still be waiting for the clock to switch its
  // voltages off; a Tick() every few tens of milliseconds is enough for that.
  bool Idle() const noexcept;

  // How many refreshes have finished, and how long the last of them took, from
  // the request for it to the Tick() that found the picture on the panel.
  std::uint32_t Refreshes() const noexcept { return refreshes_; }
  std::uint64_t LastRefreshUs() const noexcept { return lastRefreshUs_; }

  // How long the panel's drive voltages stay on after a refresh.
  static constexpr std::uint64_t kPowerOffAfterUs = 2'000'000;
  // How long the panel is given to work in each Tick().
  static constexpr std::uint64_t kTickUs = 20'000;

 private:
  // One of the pattern's pictures, passed to the panel in bands of its rows.
  class TestPicture final : public core::PanelPicture {
   public:
    std::uint32_t Levels() const noexcept override { return 2; }
    std::size_t StripCount() const noexcept override;
    core::PanelRect StripRect(std::size_t index) const noexcept override;
    std::span<const std::uint8_t> Strip(std::size_t index) noexcept override;
    void RefreshStarted() noexcept override;

    PatternViewer* viewer = nullptr;
    std::uint8_t number = 0;  // 1 to 4, or kClosingPicture.
  };

  // The number of the screen all black that Close() shows.
  static constexpr std::uint8_t kClosingPicture = 0;

  // What the buttons have requested that the viewer has not done yet.
  struct Request {
    bool waiting = false;
    int steps = 0;        // Pictures forward, minus pictures back.
    bool redraw = false;  // Show the picture again with `redrawMode`, whether or not it changed.
    core::RefreshMode redrawMode = core::RefreshMode::kHalf;
    std::uint64_t pressedAtUs = 0;              // When the first of the presses was made,
    core::Button button = core::Button::kBack;  // and which button it was.
  };

  void Act(const Request& request) noexcept;
  // The refresh of the requested picture has started.
  void RefreshStarted() noexcept;
  void Fail() noexcept;

  // One band of the picture: 80 rows of the widest panel supported.
  static constexpr std::size_t kBandBytes = 8000;
  static constexpr std::size_t kBandRows = 80;

  ViewerMenu menu_{ViewerMenu::Kind::kRefresh};
  core::Display& display_;
  core::Clock& clock_;

  State state_ = State::kNotStarted;
  std::uint8_t picture_ = 0;  // On the panel, or on its way there.
  bool sleepAsked_ = false;
  bool closeAsked_ = false;  // Close() was called, and the screen all black has not been asked of the panel.
  Request request_;
  // The press that requested the picture on its way, until its refresh has
  // started.
  std::uint64_t pressedAtUs_ = 0;
  core::Button pressed_ = core::Button::kBack;
  // The picture on its way was requested at this time, and has not been
  // found on the panel yet.
  bool showing_ = false;
  std::uint64_t showAskedUs_ = 0;
  std::uint32_t refreshes_ = 0;
  std::uint64_t lastRefreshUs_ = 0;
  // The picture after this one has been written ahead: while the panel still
  // holds this one, and once it has finished with it.
  bool preparedHolding_ = false;
  bool preparedAtRest_ = false;

  std::array<TestPicture, 4> pictures_{};
  TestPicture closing_;
  // Rows of a band, and how many bands make up a picture.
  std::size_t bandRows_ = 0;
  std::size_t bandCount_ = 0;
  // The band the pictures are drawn into: kBandBytes that Start() allocates
  // from the heap. A viewer that is never started, because something else
  // drives the panel, holds none.
  std::unique_ptr<std::uint8_t[]> band_;
};

}  // namespace bn::reader
