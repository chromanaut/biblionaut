#pragma once

#include "core/input.h"

namespace bn::reader {

// A test of the device that a build switch adds to the firmware, such as the
// storage check. Pass it to App::Add(). The application begins it at the start
// and at each press of Power, and then calls Tick() in each turn of the loop.
//
// The application uses a check only through this interface, so a firmware
// contains the code of a check only if its switch is on.
class DeviceCheck {
 public:
  DeviceCheck() noexcept = default;
  DeviceCheck(const DeviceCheck&) = delete;
  DeviceCheck& operator=(const DeviceCheck&) = delete;
  virtual ~DeviceCheck() = default;

  // Starts a run, unless one is in progress.
  virtual void Begin() noexcept = 0;

  // Does the next part of the run, if one is in progress. To keep the buttons
  // and the panel working, returns after about 20 ms.
  virtual void Tick() noexcept = 0;

  // Returns whether the check needs the device awake, as it usually does
  // during a run. The application is then not idle (App::Idle()), so the
  // device does not sleep between two turns.
  virtual bool Working() const noexcept = 0;

  // Returns whether the next Tick() has work that it can do now. The loop then
  // runs without its usual pauses (App::PauseUs()). Return false while the
  // check waits for the clock, or for the serial line to send the lines that
  // the check has logged. Otherwise the check can log faster than the serial
  // line sends, and lose some of its lines.
  virtual bool WorkWaiting() const noexcept { return false; }

  // Returns whether the application should begin the check at the start even if
  // storage is not ready. A press of Power begins every check in any case.
  virtual bool BeginsWithoutStorage() const noexcept { return false; }
  // Receives every input event that the application receives.
  virtual void OnInput(const core::InputEvent& /*event*/) noexcept {}
};

}  // namespace bn::reader
