#pragma once

#include <memory>

#include "core/input.h"
#include "core/power.h"

namespace bn::hw {

// Filters the desktop's input as a device does. While the application runs, it
// passes on only the keys that the device's firmware can read. Between runs, it
// watches for the gesture that wakes the device. That gesture can be on a key
// that only the power controller can read.
class DesktopInput final : public core::Input {
 public:
  DesktopInput(core::Input& source, core::PowerControls controls) noexcept : source_(source), controls_(controls) {}

  [[nodiscard]] bool Start() noexcept override { return source_.Start(); }
  [[nodiscard]] bool Pending() const noexcept override { return source_.Pending(); }
  [[nodiscard]] bool Next(core::InputEvent& event) noexcept override;
  void TakeTouches() noexcept override { source_.TakeTouches(); }
  [[nodiscard]] core::InputStats Stats() noexcept override { return source_.Stats(); }

  // Discards the events up to the gesture that wakes the device. Returns
  // whether the gesture came.
  [[nodiscard]] bool PollWake() noexcept;
  [[nodiscard]] const char* SleepHelp() const noexcept;
  [[nodiscard]] const char* WakeHelp() const noexcept;

 private:
  core::Input& source_;
  core::PowerControls controls_;
  bool waking_ = false;
};

// A window that shows the simulated panel and the device's buttons.
// docs/panel-and-buttons.md (A window on the desktop) lists the keys and the
// uses of the mouse. Only a build configured with BN_DESKTOP_WINDOW has a
// window, which uses SDL.
//
// Keys, clicks, and touches join the events of BN_INPUT's script. The window
// lights a button while the application treats it as down. The window's title
// names the refresh in progress, or says that the device is asleep. Use the
// window only from the thread that opened it.
class PanelWindow {
 public:
  // Returns a short description of the keys, for the person at the keyboard.
  static const char* KeysHelp() noexcept;

  // Opens a window on the simulated device. If the window cannot open, or if
  // this build has no window, writes the reason to the standard error stream
  // and returns null.
  static std::unique_ptr<PanelWindow> Open();

  PanelWindow() = default;
  virtual ~PanelWindow() = default;
  PanelWindow(const PanelWindow&) = delete;
  PanelWindow& operator=(const PanelWindow&) = delete;

  // Returns the input of the script and the window together.
  virtual core::Input& Buttons() noexcept = 0;

  // Handles the window's events, and redraws the panel if it has changed. Call
  // it in every turn of the application's loop. Returns false once someone has
  // closed the window.
  virtual bool Pump() = 0;
};

}  // namespace bn::hw
