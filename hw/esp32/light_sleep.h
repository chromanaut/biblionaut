#pragma once

#include <esp_err.h>

#include <atomic>
#include <cstdint>

#include "core/power.h"

// The light sleeps that ESP-IDF puts the chip into while the application is
// idle, counted for the power port of a board that allows them: the X4, the
// T5, the PaperS3 and the Metalio E-Ink 4 Plus.

namespace bn::hw {

class LightSleepCount {
 public:
  LightSleepCount() = default;
  LightSleepCount(const LightSleepCount&) = delete;
  LightSleepCount& operator=(const LightSleepCount&) = delete;
  ~LightSleepCount() = default;

  // Counts every light sleep from now on, and has each one leave the mark
  // that a reset keeps (esp32/loop.h). ESP-IDF keeps a pointer to the object,
  // which must live as long as the firmware runs. A second call does nothing,
  // and neither does any call in a firmware built without power management.
  // One task calls it.
  void Start() noexcept;

  // What it has counted so far. Any task may call it.
  core::SleepStats Stats() const noexcept {
    return {.asleepUs = asleepUs_.load(std::memory_order_relaxed), .sleeps = sleeps_.load(std::memory_order_relaxed)};
  }

 private:
  // Both run in the idle task, on the way into each light sleep and once the
  // chip has completed its sleep sequence, with how long it slept. Nothing in
  // them may wait.
  static esp_err_t OnSleep(std::int64_t expectedUs, void* self) noexcept;
  static esp_err_t OnWake(std::int64_t sleptUs, void* self) noexcept;

  std::atomic<std::uint64_t> asleepUs_{0};
  std::atomic<std::uint32_t> sleeps_{0};
  bool started_ = false;
};

// Sets a power mode for a board whose clock always runs at `mhz`: light sleep
// between turns, which `sleeps` then counts, or awake. Refuses kLowClock, and
// refuses kLightSleep in a firmware built without power management. A refusal
// changes nothing. Before the first light sleep, the caller exempts the pins
// that something outside the chip depends on (KeepPinThroughSleep()).
[[nodiscard]] bool SetModeAtFullSpeed(core::PowerMode mode, int mhz, LightSleepCount& sleeps) noexcept;

}  // namespace bn::hw
