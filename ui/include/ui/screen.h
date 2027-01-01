#pragma once

#include <cstdint>

#include "core/input.h"

namespace bn::ui {

// Something that has the panel and the buttons in place of the test
// pattern, such as the drawing viewer (trials/drawing_viewer.h). The
// application is given one with App::Show(), and calls it only through
// this interface, so that a build that requests no screen contains none
// of its code.
class Screen {
 public:
  virtual ~Screen() = default;

  // Initializes the panel and shows the screen's first picture. Storage, if
  // there is any, is ready by the time the application calls this.
  virtual void Start() noexcept = 0;
  // Handles a button or finger event.
  virtual void OnInput(const core::InputEvent& event) noexcept = 0;
  // The application's light shortcut changed the level, in thousandths.
  virtual void LightSwitched(std::uint16_t /*level*/) noexcept {}
  // Advances its work when the panel and the clock allow. Call often; it
  // never waits.
  virtual void Tick() noexcept = 0;
  // Puts the panel to sleep, so that the device can sleep, once whatever
  // the screen is doing allows.
  virtual void Sleep() noexcept = 0;
  // Puts the panel to sleep as Sleep() does, because the battery is empty and
  // the device is about to switch off. A screen that shows words while the
  // device sleeps says so, and what the reader can do about it.
  virtual void SleepOnEmptyBattery() noexcept { Sleep(); }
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
  // How long after the last press or touch the application should put the
  // device to sleep by itself, as it does when Power is held, in
  // microseconds; 0 for never. The application asks at every turn, and
  // begins to count again once this has returned 0.
  virtual std::uint64_t SleepAfterUs() const noexcept { return 0; }
  // Whether the panel has shown something for a touch to act on, or has
  // failed, after which a touch starts it again. The application asks at each
  // turn until this returns true, and only then has the input report touches
  // (core::Input::TakeTouches()), so that a hand on the glass as the device
  // wakes turns no page that nobody has seen.
  virtual bool ReadyForTouch() const noexcept { return true; }
  // Consume a request from the screen's Sleep action. The application
  // checks the power source before it asks the screen to rest.
  virtual bool TakeSleepRequest() noexcept { return false; }

 protected:
  Screen() = default;
  Screen(const Screen&) = default;
  Screen& operator=(const Screen&) = default;
  Screen(Screen&&) = default;
  Screen& operator=(Screen&&) = default;
};

}  // namespace bn::ui
