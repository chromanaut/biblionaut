#pragma once

#include <driver/gpio.h>
#include <esp_pm.h>

// The application's loop, as the hardware layer sees it. The loop is the
// task that waits in hw::WaitForTurn() (hw/platform.h), and other parts of
// the layer wake it when they have made work for it. This header also
// provides a way to keep the chip from sleeping, or from lowering its clock,
// while an operation is in progress.

namespace bn::hw {

// Keeps a pin's state while the chip is in light sleep. Without this, a
// firmware built so that the chip can sleep switches every pin off for the
// length of each sleep. ESP-IDF requires that on this chip, where an input
// left on can restart the chip as it wakes. A pin that drives something
// outside the chip cannot be released like that: a select line would float,
// and the device it selects would treat whatever is on the wires as meant for
// it. In a firmware that cannot sleep, this function changes nothing.
void KeepPinThroughSleep(gpio_num_t pin) noexcept;

// Wakes the loop from its wait, if it is in one. Call from a task.
void WakeLoop() noexcept;
// The same, from an interrupt handler.
void WakeLoopFromIsr() noexcept;

// While an AwakeHold is held, the chip stays awake and at full speed in any
// power mode. In a firmware built without power management there is nothing
// to hold, and the class does nothing. Each instance is for one task to use.
class AwakeHold {
 public:
  // `name` must outlive the hold: use a string literal.
  explicit AwakeHold(const char* name) noexcept;

  AwakeHold(const AwakeHold&) = delete;
  AwakeHold& operator=(const AwakeHold&) = delete;
  ~AwakeHold() = default;

  // Calling Hold() while held, or Release() while not held, changes nothing.
  void Hold() noexcept;
  void Release() noexcept;

 private:
  esp_pm_lock_handle_t speed_ = nullptr;
  esp_pm_lock_handle_t awake_ = nullptr;
  bool held_ = false;
};

}  // namespace bn::hw
