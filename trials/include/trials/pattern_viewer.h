#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "core/clock.h"
#include "core/display.h"
#include "core/input.h"
#include "trials/viewer_menu.h"

namespace bn::reader {

// Shows the four pictures of the test pattern, and changes them with the buttons
// or with taps. The application uses it if no other screen is set up.
// docs/panel-and-buttons.md (The test pattern) lists the buttons.
//
// This is the smallest piece of code between a button and the panel. Its trace
// (ui::kSpanPressToRefresh) therefore shows the time from a press to the start of
// the refresh without the work of a real page. To keep that time short, the
// viewer makes the panel write the next picture ahead
// (core::Display::Prepare()), and leaves the drive voltages on for
// kPowerOffAfterUs after a refresh.
//
// The viewer adds up the presses that arrive while the panel is busy, and then
// shows only the final picture. The Power button belongs to the application,
// which calls Sleep().
//
// Call Start() once, and then Tick() often. Tick() does not wait for the panel.
// Used by one task.
class PatternViewer {
 public:
  enum class State : std::uint8_t {
    kNotStarted,
    kReady,
    kFailed,  // The panel failed, its rows are too long for the band, or there was not enough memory.
    kAsleep,  // The panel is asleep, after Sleep() or Close().
  };

  PatternViewer(core::Display& display, core::Clock& clock) noexcept : display_(display), clock_(clock) {}

  // Starts the panel and shows the first picture.
  void Start() noexcept;
  // Handles a button press or a touch, including one in the refresh menu.
  void OnInput(const core::InputEvent& event) noexcept;
  // Shows the next picture, as Down does, for code such as the power check
  // (checks/power_check.h). It does not count as a press, and leaves no
  // press-to-refresh span in the trace.
  void Turn() noexcept;
  // Shows a black screen with a full refresh, and then puts the panel to sleep,
  // in later calls to Tick(). The viewer drops the waiting presses, and ignores
  // new ones. Does nothing unless the viewer is ready.
  void Close() noexcept;
  void Tick() noexcept;
  // Puts the panel to sleep in a later call to Tick(), once any refresh has
  // finished. The picture stays on the panel. The viewer drops the waiting
  // presses, and ignores new ones.
  void Sleep() noexcept;

  State CurrentState() const noexcept { return state_; }
  // The last picture that the viewer passed to the panel, from 1 to 4, or 0
  // before the first. The black screen does not change it.
  std::uint8_t Picture() const noexcept { return picture_; }

  // Returns false while the viewer has work to do, or the panel is busy. While
  // this is true, still call Tick() every few tens of milliseconds, so that the
  // panel can switch its drive voltages off in time.
  bool Idle() const noexcept;

  // The number of pictures that the panel has shown, and the time for the last
  // one, from the request to the Tick() that found it on the panel.
  std::uint32_t Refreshes() const noexcept { return refreshes_; }
  std::uint64_t LastRefreshUs() const noexcept { return lastRefreshUs_; }

  // How long the panel's drive voltages stay on after a refresh.
  static constexpr std::uint64_t kPowerOffAfterUs = 2'000'000;
  // How long the panel may work in one Tick().
  static constexpr std::uint64_t kTickUs = 20'000;

 private:
  // Supplies a picture of the pattern to the panel, in bands of rows.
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

  // The TestPicture::number of the black screen that Close() shows.
  static constexpr std::uint8_t kClosingPicture = 0;

  // The sum of the presses that the viewer has not acted on.
  struct Request {
    bool waiting = false;
    int steps = 0;        // The steps forward, minus the steps back.
    bool redraw = false;  // Whether to refresh with `redrawMode`, even if the picture is the same.
    core::RefreshMode redrawMode = core::RefreshMode::kHalf;
    std::uint64_t pressedAtUs = 0;              // The time of the first press.
    core::Button button = core::Button::kBack;  // The button of the first press.
  };

  void Act(const Request& request) noexcept;
  // Records the time from the press in the trace.
  void RefreshStarted() noexcept;
  void Fail() noexcept;

  // The size of one band: kBandRows rows, or fewer on a panel over 800 pixels
  // wide.
  static constexpr std::size_t kBandBytes = 8000;
  static constexpr std::size_t kBandRows = 80;

  ViewerMenu menu_{ViewerMenu::Kind::kRefresh};
  core::Display& display_;
  core::Clock& clock_;

  State state_ = State::kNotStarted;
  std::uint8_t picture_ = 0;
  bool sleepAsked_ = false;
  bool closeAsked_ = false;  // Whether the viewer still has to show the black screen.
  Request request_;
  // The press that requested the current picture. The time is 0 once the refresh
  // has started, or if no press requested the picture.
  std::uint64_t pressedAtUs_ = 0;
  core::Button pressed_ = core::Button::kBack;
  bool showing_ = false;           // Whether the viewer waits for the panel to show the picture.
  std::uint64_t showAskedUs_ = 0;  // When the viewer requested it.
  std::uint32_t refreshes_ = 0;
  std::uint64_t lastRefreshUs_ = 0;
  // Whether the viewer has called Prepare() for the next picture while the panel
  // held the current one (core::Display::Holding()), and again after that.
  bool preparedHolding_ = false;
  bool preparedAtRest_ = false;

  std::array<TestPicture, 4> pictures_{};
  TestPicture closing_;
  // The rows in a band, and the bands in a picture.
  std::size_t bandRows_ = 0;
  std::size_t bandCount_ = 0;
  // kBandBytes bytes, which Start() allocates, because the application contains
  // this viewer even if it shows another screen.
  std::unique_ptr<std::uint8_t[]> band_;
};

}  // namespace bn::reader
