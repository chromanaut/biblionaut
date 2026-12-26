#pragma once

#include "core/input.h"

namespace bn::reader {

// A test that a build switch makes the firmware run on its device, to find
// out how the device behaves. The storage check and the book check are two
// of them. The application is given a check with App::Add(). It begins the
// check when it starts, and again at each press of the Power button, and
// the check does a little of its work each time the application gives it
// a turn.
//
// The application begins, runs and destroys its checks only through this
// interface, so that a firmware built without a check's switch does not
// contain the check's code.
class DeviceCheck {
 public:
  DeviceCheck() noexcept = default;
  DeviceCheck(const DeviceCheck&) = delete;
  DeviceCheck& operator=(const DeviceCheck&) = delete;
  virtual ~DeviceCheck() = default;

  // Starts a run from the beginning, unless one is under way.
  virtual void Begin() noexcept = 0;

  // Does the next piece of a run, if one is under way.
  virtual void Tick() noexcept = 0;

  // Whether the check has pending work that the next Tick() would continue.
  // While any check has such work, the application's loop keeps the pauses
  // between its turns short, and the device does not sleep.
  virtual bool Working() const noexcept = 0;

  // Whether the next Tick() has work that it can do at once. While a check
  // has, the application's loop runs its turns one after another, with a
  // pause only now and then (App::PauseUs()). A check returns false while it
  // waits for something, even where Working() is true: for the clock, or for
  // the serial line to send the lines that the check has just logged.
  // Otherwise the loop would run turns that do nothing, or the check would
  // log lines faster than the serial line sends them, and lose some.
  virtual bool WorkWaiting() const noexcept { return false; }

  // Whether the application begins the check at start even where storage
  // is not ready, as it does for a check that still has something to
  // report without a card. A press of Power begins every check, whatever
  // storage answers.
  virtual bool BeginsWithoutStorage() const noexcept { return false; }
  // Receives every button event that the application receives.
  virtual void OnInput(const core::InputEvent& /*event*/) noexcept {}
};

}  // namespace bn::reader
