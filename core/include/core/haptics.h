#pragma once

// The device's vibration motor, which buzzes briefly under a finger that
// presses something drawn on the glass or on the page: unlike a key, the
// glass gives the finger nothing to feel.
//
// The port decides when to buzz, because it sees a touch before the
// application does, and a buzz that comes as the finger lands feels like a
// key giving way. The application only turns the buzz on or off, as the
// reader chooses in the menu. A port that drives a motor buzzes from the
// start, until the application turns it off.
//
// Two tasks use it at once: the task that reads the touch panel asks whether
// to buzz, while the application's task turns the buzz on or off. The port
// makes that safe.

namespace bn::core {

class Haptics {
 public:
  // Whether a touch buzzes the motor.
  [[nodiscard]] virtual bool On() noexcept = 0;

  // Turns the buzz on or off. A buzz under way still ends at its usual time.
  virtual void SetOn(bool on) noexcept = 0;

 protected:
  ~Haptics() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core
