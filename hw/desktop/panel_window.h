#pragma once

#include <memory>

#include "core/clock.h"
#include "core/input.h"
#include "desktop/sim_display.h"
#include "desktop/sim_power.h"

// A window on the desktop: the simulated panel as it would look at each
// moment, in a drawing of the device with its buttons.

namespace bn::hw {

// Only a build configured with BN_DESKTOP_WINDOW has a window, which uses SDL.
//
// The device is the one that `display` simulates. The window draws its
// buttons where the device's profile places them (DeviceLayout). Clicking a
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

  // Opens a window onto `display` and `power`, with buttons from the
  // keyboard and from `script` (the desktop's BN_INPUT) alongside them.
  // Returns null, and writes the reason to the standard error stream, if no
  // window can be opened or this build has no window.
  static std::unique_ptr<PanelWindow> Open(core::Clock& clock, SimDisplay& display, const SimPower& power,
                                           core::Input& script);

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
