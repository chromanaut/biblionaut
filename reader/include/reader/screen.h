#pragma once

#include "core/input.h"

namespace bn::reader {

// Something that has the panel and the buttons in place of the test
// pattern, such as the drawing viewer (reader/drawing_viewer.h). The
// application is given one with App::Show(), and calls it only through
// this interface, so that a build that requests no screen contains none
// of its code.
class Screen {
 public:
  virtual ~Screen() = default;

  // Initializes the panel and shows the screen's first picture. Storage, if
  // there is any, is ready by the time the application calls this.
  virtual void Start() noexcept = 0;
  // Handles a button event.
  virtual void OnInput(const core::InputEvent& event) noexcept = 0;
  // Advances its work when the panel and the clock allow. Call often; it
  // never waits.
  virtual void Tick() noexcept = 0;
  // Puts the panel to sleep, so that the device can sleep, once whatever
  // the screen is doing allows.
  virtual void Sleep() noexcept = 0;
  // Whether the device can sleep now: the panel is asleep, or the screen
  // can do nothing more with it.
  virtual bool Resting() const noexcept = 0;
  // Whether the screen has work it can do now, without waiting for the
  // panel, the clock or a button. If it has, the loop need not pause before
  // the next turn (App::PauseUs()).
  virtual bool WorkWaiting() const noexcept { return false; }
  // Whether the screen waits for nothing but a press: the panel is at rest,
  // and the screen has nothing to do now or soon that it must not leave
  // half done. The device may then sleep lightly between turns (App::Idle()).
  // A screen that does not say so keeps the device awake while it runs.
  virtual bool Idle() const noexcept { return false; }
  // Whether the application should ask the device to sleep lightly while
  // the screen is idle (core::PowerMode::kLightSleep). The application asks
  // once, before Start(): a port may allocate memory for light sleep, and
  // gets it before the screen allocates the rest of its own.
  virtual bool WantsLightSleep() const noexcept { return false; }
  // Whether it handles a finger's events (core::InputEventKind::kTouch and
  // the moves and the lift after it) itself. To a screen that does not, the
  // application passes the press and the release of the button that a touch
  // stands for (TouchButton(), reader/actions.h), and nothing for a move or
  // a lift.
  virtual bool TakesTouches() const noexcept { return false; }

 protected:
  Screen() = default;
  Screen(const Screen&) = default;
  Screen& operator=(const Screen&) = default;
  Screen(Screen&&) = default;
  Screen& operator=(Screen&&) = default;
};

}  // namespace bn::reader
