#pragma once

#include <driver/gpio.h>
#include <esp_pm.h>

#include <cstdint>

// The application's loop, as the hardware layer sees it. The loop is the
// task that waits in hw::WaitForTurn() (hw/platform.h), and other parts of
// the layer wake it when they have made work for it. This header also
// provides a way to keep the chip from sleeping, or from lowering its clock,
// while an operation is in progress, and a mark of whether the chip is in
// light sleep, which survives a reset.

namespace bn::hw {

// Whether the chip was in light sleep when the previous run ended, as a mark
// in memory that a restart keeps records it. Only a power port that counts
// its light sleeps (esp32/light_sleep.h) sets the mark, as every board's does
// but the X3's.
enum class SleepMark : std::uint8_t {
  // No mark: power came on, the previous run set none, or whatever ended
  // the previous run erased it.
  kNotKnown,
  kAsleep,  // The previous run ended inside a light sleep.
  kAwake,   // It ended with the chip awake, after at least one light sleep.
};

// Records the chip as asleep on the way into a light sleep (`asleep`), and
// as awake on the way out. LightSleepCount calls it, in the idle task. It
// does not wait.
void MarkLightSleep(bool asleep) noexcept;

// Returns what the mark said when this run began. The first call reads the
// mark and then clears it, so make it at start, from one task, before the
// chip can first sleep.
SleepMark SleepMarkAtStart() noexcept;

// Keeps a pin's state while the chip is in light sleep. Without this, a
// firmware built so that the chip can sleep switches every pin off for the
// length of each sleep. ESP-IDF requires that on the ESP32-C3, where an input
// left on can restart the chip as it wakes, and does it by default on the
// ESP32-S3 and the ESP32-S31. A pin that drives something outside the chip
// cannot be released like that: a select line would float, and the device it
// selects would treat whatever is on the wires as meant for it. In a firmware
// that cannot sleep, this function changes nothing.
void KeepPinThroughSleep(gpio_num_t pin) noexcept;

// Keeps the pull-up of an input on while the chip is in light sleep, with the
// input itself off, so that the line stays high and cannot restart the chip.
// For a line that nothing else pulls up. In a firmware that cannot sleep,
// this function changes nothing.
void KeepPullUpThroughSleep(gpio_num_t pin) noexcept;
// The same for a pull-down, which keeps the line low.
void KeepPullDownThroughSleep(gpio_num_t pin) noexcept;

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
