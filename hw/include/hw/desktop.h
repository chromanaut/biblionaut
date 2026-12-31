#pragma once

#include <memory>

#include "core/input.h"
#include "core/power.h"

namespace bn::hw {

// The application reads only keys the firmware can read. Between runs the
// simulator watches the same input for the device's wake gesture, including
// on a key wired only to its power controller.
class DesktopInput final : public core::Input {
 public:
  DesktopInput(core::Input& source, core::PowerControls controls) noexcept : source_(source), controls_(controls) {}

  [[nodiscard]] bool Start() noexcept override { return source_.Start(); }
  [[nodiscard]] bool Pending() const noexcept override { return source_.Pending(); }
  [[nodiscard]] bool Next(core::InputEvent& event) noexcept override;
  void TakeTouches() noexcept override { source_.TakeTouches(); }
  [[nodiscard]] core::InputStats Stats() noexcept override { return source_.Stats(); }

  // While asleep, discard events up to the one that wakes the device.
  [[nodiscard]] bool PollWake() noexcept;
  [[nodiscard]] const char* SleepHelp() const noexcept;
  [[nodiscard]] const char* WakeHelp() const noexcept;

 private:
  core::Input& source_;
  core::PowerControls controls_;
  bool waking_ = false;
};

// A window on the desktop shows the simulated panel and the device's buttons.
// Only a build configured with BN_DESKTOP_WINDOW has a window, which uses SDL.
//
// The window places the buttons according to the device profile. Clicking a
// button presses it, as do these keys, for the buttons the device has:
//
//   Left, Right, Up, Down            the buttons of those names
//   Page Up, Page Down               Up and Down, the two on the side
//   Return                           Confirm
//   Escape, Backspace                Back
//   P                                Power
//   R                                rotates the device between reading
//                                    orientation and the panel's own
//   G                                hides the traces that fast refreshes
//                                    leave (PanelGhosts), or shows them
//                                    again
//
// On a device with a touch panel, the mouse button held down on the page
// acts as a finger there, and holds the button that the spot stands for
// (hw/touch_turns.h).
//
// The window draws a button lit while the application has been told that
// the button is down, however it was pressed, including by BN_INPUT's
// script. The window shows a refresh as it progresses (RefreshStage), and
// names the refresh in the window's title while it lasts. The title also
// shows when the device is asleep.
class PanelWindow {
 public:
  // The keys, as above, in a line or two for the person at the keyboard.
  static const char* KeysHelp() noexcept;

  // Opens a window on the simulated device. Keyboard and mouse events
  // join the scripted input from BN_INPUT.
  // Returns null, and writes the reason to the standard error stream, if no
  // window can be opened or this build has no window.
  static std::unique_ptr<PanelWindow> Open();

  PanelWindow() = default;
  virtual ~PanelWindow() = default;
  PanelWindow(const PanelWindow&) = delete;
  PanelWindow& operator=(const PanelWindow&) = delete;

  // The buttons, for the application.
  virtual core::Input& Buttons() noexcept = 0;

  // Processes what has happened in the window, and redraws the panel if it
  // looks different. Call it every turn of the application's loop, from the
  // thread that opened the window. Returns false once the window has been
  // closed.
  virtual bool Pump() = 0;
};

}  // namespace bn::hw
