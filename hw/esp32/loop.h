#pragma once

#include <driver/gpio.h>
#include <esp_pm.h>

#include <cstdint>

// Lets the hardware layer wake the application's loop and control light sleep
// (docs/power.md, Light sleep while reading). The loop is the task that waits
// in hw::WaitForTurn() (hw/platform.h). Other parts of the layer wake the loop
// when they have work for it.
//
// AwakeHold keeps the chip awake during an operation. A mark that survives a
// reset records whether the chip was in light sleep.

namespace bn::hw {

// The state of the chip when the previous run ended. The firmware records it in
// memory that keeps its contents through a restart. Every board except the X3
// records it (LightSleepCount, esp32/light_sleep.h).
enum class SleepMark : std::uint8_t {
  // There is no mark: the power came on, the previous run never slept, or the
  // reset erased the mark.
  kNotKnown,
  kAsleep,  // The previous run ended inside a light sleep.
  kAwake,   // It ended with the chip awake, after at least one light sleep.
};

// Sets the mark. LightSleepCount calls it in the idle task, with `asleep` true
// before each light sleep and false after it. It does not wait.
void MarkLightSleep(bool asleep) noexcept;

// Returns the mark that the previous run left. The first call reads the mark
// and then clears it, so make that call at start, from one task, before the
// chip can first sleep.
SleepMark SleepMarkAtStart() noexcept;

// Keeps a pin's state while the chip is in light sleep. Without this call,
// ESP-IDF switches the pin off during each sleep. It always does so on the
// ESP32-C3, where an input that stays on can restart the chip as it wakes, and
// by default on the ESP32-S3 and the ESP32-S31.
//
// Call this function for every pin that drives something outside the chip. If a
// select line floats, for example, the part that it selects can respond to
// signals for other parts on the bus.
void KeepPinThroughSleep(gpio_num_t pin) noexcept;

// Keeps an input's pull-up on while the chip is in light sleep, so that the
// line stays high. The input itself is off and cannot restart the chip. Use it
// for a line that nothing else pulls up.
void KeepPullUpThroughSleep(gpio_num_t pin) noexcept;
// Keeps an input's pull-down on in the same way, so that the line stays low.
void KeepPullDownThroughSleep(gpio_num_t pin) noexcept;

// Ends the loop's wait, if it is waiting. Call it from a task.
void WakeLoop() noexcept;
// Ends the loop's wait. Call it from an interrupt handler.
void WakeLoopFromIsr() noexcept;

// Keeps the chip awake and at full speed, in any power mode, between Hold() and
// Release(). Only one task may use an instance.
class AwakeHold {
 public:
  // `name` must outlive the hold, so use a string literal.
  explicit AwakeHold(const char* name) noexcept;

  AwakeHold(const AwakeHold&) = delete;
  AwakeHold& operator=(const AwakeHold&) = delete;
  ~AwakeHold() = default;

  // The calls do not nest: a second Hold(), or a second Release(), does
  // nothing.
  void Hold() noexcept;
  void Release() noexcept;

 private:
  esp_pm_lock_handle_t speed_ = nullptr;
  esp_pm_lock_handle_t awake_ = nullptr;
  bool held_ = false;
};

}  // namespace bn::hw
