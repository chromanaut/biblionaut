#pragma once

// The device's vibration motor. It buzzes briefly when a finger presses a
// control on the page or a key drawn on the glass, because glass gives the
// finger nothing to feel.
//
// The port decides when to buzz, because it sees a touch before the application
// does, and the buzz must come as the finger lands. The application only turns
// the buzz on or off, as the reader chooses in the menu. The buzz is on until
// the application turns it off.
//
// Two tasks may use this at the same time: the task that reads the touch panel
// calls On(), and the application's task calls SetOn(). The port makes that
// safe.

namespace bn::core {

class Haptics {
 public:
  // Returns whether a touch buzzes the motor.
  [[nodiscard]] virtual bool On() noexcept = 0;

  // Turns the buzz on or off. A buzz that has begun still ends at its usual
  // time.
  virtual void SetOn(bool on) noexcept = 0;

 protected:
  ~Haptics() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core
