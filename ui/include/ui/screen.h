#pragma once

#include <cstdint>

#include "core/input.h"

namespace bn::ui {

// The interface through which the application runs a screen in place of the
// test pattern. A screen draws on the panel and handles the input. An entry
// point passes a screen to App::Show(). The application uses only this
// interface, so a firmware without screens contains none of their code.
// docs/screens.md describes the screens for reading books.
class Screen {
 public:
  virtual ~Screen() = default;

  // Starts the panel and begins to show the first page. The application starts
  // storage before it calls this, but there may be no card.
  virtual void Start() noexcept = 0;
  // Handles an event of a button or a finger.
  virtual void OnInput(const core::InputEvent& event) noexcept = 0;
  // Called after the application's light shortcut. `level` is the new level in
  // thousandths.
  virtual void LightSwitched(std::uint16_t /*level*/) noexcept {}
  // Does the next slice of work, and never waits for the panel. Called in every
  // turn of the loop.
  virtual void Tick() noexcept = 0;
  // Requests that the screen put the panel to sleep. The screen does this over
  // the next turns, and Resting() then returns true.
  virtual void Sleep() noexcept = 0;
  // Does the same as Sleep() before the device switches off because its battery
  // is empty. A screen that shows a message during sleep tells the reader to
  // charge the device.
  virtual void SleepOnEmptyBattery() noexcept { Sleep(); }
  // Returns whether the device can sleep now: the panel is asleep, or the
  // screen can do nothing more with it.
  virtual bool Resting() const noexcept = 0;
  // Returns whether the screen has work that does not have to wait for the
  // panel, the clock, or an event. The loop then continues without a pause
  // (App::PauseUs()).
  virtual bool WorkWaiting() const noexcept { return false; }
  // Returns whether the screen waits only for a press or a touch: the panel is
  // at rest, and no work is due or unfinished. The chip can then sleep lightly
  // between turns (App::Idle()). The default keeps it awake.
  virtual bool Idle() const noexcept { return false; }
  // Returns whether the chip should sleep lightly while the screen is idle
  // (core::PowerMode::kLightSleep). The application calls this once, before
  // Start(), because a port may have to allocate memory for light sleep before
  // the screen allocates its own.
  virtual bool WantsLightSleep() const noexcept { return false; }
  // Returns the time in microseconds after the last press or touch at which the
  // application puts the device to sleep, or 0 for never. The application calls
  // this in every turn, and restarts the count when it returns 0.
  virtual std::uint64_t SleepAfterUs() const noexcept { return 0; }
  // Returns whether a touch can act: the panel has shown a page, or has failed,
  // and a touch restarts it. Until then the input reports no touches
  // (core::Input::TakeTouches()), so that a hand on the glass as the device
  // wakes does not turn a page that the reader has not seen.
  virtual bool ReadyForTouch() const noexcept { return true; }
  // Returns whether the reader chose Sleep in the screen's menu since the last
  // call. The application checks the power source, and then calls Sleep().
  virtual bool TakeSleepRequest() noexcept { return false; }

 protected:
  Screen() = default;
  Screen(const Screen&) = default;
  Screen& operator=(const Screen&) = default;
  Screen(Screen&&) = default;
  Screen& operator=(Screen&&) = default;
};

}  // namespace bn::ui
