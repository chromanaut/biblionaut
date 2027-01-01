#pragma once

#include <esp_err.h>

#include <atomic>
#include <cstdint>

#include "core/power.h"

// Counts the light sleeps of an idle application, for the power ports of every
// board except the X3, which does not sleep lightly (docs/power.md, Light sleep
// while reading).

namespace bn::hw {

class LightSleepCount {
 public:
  LightSleepCount() = default;
  LightSleepCount(const LightSleepCount&) = delete;
  LightSleepCount& operator=(const LightSleepCount&) = delete;
  ~LightSleepCount() = default;

  // Starts to count every light sleep, and to set the mark that survives a
  // reset (MarkLightSleep(), esp32/loop.h). ESP-IDF keeps a pointer to the
  // object, so the object must never be destroyed. A second call does nothing.
  // Call it from one task.
  void Start() noexcept;

  // Returns the count and the total length of the sleeps so far. Any task may
  // call it.
  core::SleepStats Stats() const noexcept {
    return {.asleepUs = asleepUs_.load(std::memory_order_relaxed), .sleeps = sleeps_.load(std::memory_order_relaxed)};
  }

 private:
  // ESP-IDF calls these in the idle task, before and after each light sleep.
  // They must not wait.
  static esp_err_t OnSleep(std::int64_t expectedUs, void* self) noexcept;
  static esp_err_t OnWake(std::int64_t sleptUs, void* self) noexcept;

  std::atomic<std::uint64_t> asleepUs_{0};
  std::atomic<std::uint32_t> sleeps_{0};
  bool started_ = false;
};

// Sets the power mode of a board whose processor always runs at `mhz`. In
// kLightSleep, `sleeps` counts the sleeps. Returns false for kLowClock, and
// changes nothing. Before the first light sleep, call KeepPinThroughSleep() for
// each pin that something outside the chip depends on.
[[nodiscard]] bool SetModeAtFullSpeed(core::PowerMode mode, int mhz, LightSleepCount& sleeps) noexcept;

}  // namespace bn::hw
