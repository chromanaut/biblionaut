#pragma once

#include <driver/gpio.h>
#include <esp_pm.h>

// The application's loop, as the hardware layer sees it: the task that
// waits in hw::WaitForTurn() (hw/platform.h), which other parts of the
// layer wake when they have made work for it; and a way of keeping the
// chip from sleeping, or from lowering its clock, while something is
// going on.

namespace bn::hw {

// Has a pin stay as it is while the chip is in light sleep. A firmware
// built so that the chip can sleep otherwise has every pin switched off
// for the length of each sleep: ESP-IDF insists on that for this chip,
// where an input left on can restart it as it wakes. A pin that drives
// something outside the chip cannot be let go like that: a select line
// would float, and what it selects would take whatever is on the wires as
// meant for it. In a firmware that cannot sleep this changes nothing.
void KeepPinThroughSleep(gpio_num_t pin) noexcept;

// Wakes the loop from its wait, if it is in one. From a task.
void WakeLoop() noexcept;
// The same, from an interrupt handler.
void WakeLoopFromIsr() noexcept;

// While it is held, the chip stays awake and at full speed whatever the
// power mode. In a firmware built without power management there is
// nothing to hold, and it does nothing. Each is for one task to use.
class AwakeHold {
 public:
  // `name` must outlive the hold; a string literal.
  explicit AwakeHold(const char* name) noexcept;

  AwakeHold(const AwakeHold&) = delete;
  AwakeHold& operator=(const AwakeHold&) = delete;
  ~AwakeHold() = default;

  // Holding what is held, or letting go what is not, changes nothing.
  void Hold() noexcept;
  void Release() noexcept;

 private:
  esp_pm_lock_handle_t speed_ = nullptr;
  esp_pm_lock_handle_t awake_ = nullptr;
  bool held_ = false;
};

}  // namespace bn::hw
