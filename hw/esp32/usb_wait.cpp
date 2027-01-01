#include "esp32/usb_wait.h"

#include <driver/gpio.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstdint>

#include "core/input.h"
#include "core/power.h"

namespace bn::hw {

namespace {

// The interval between readings of the Power key and of USB power.
constexpr TickType_t kKeyLookTicks = pdMS_TO_TICKS(20);

}  // namespace

void StayAwakeOnUsbPower(core::Power& power, gpio_num_t key, int downLevel) noexcept {
  (void)power.SetMode(core::PowerMode::kAwake);
  // Removes this task from the watchdog, because the wait has no bound.
  (void)esp_task_wdt_delete(nullptr);
  // Waits for the end of the press that put the device to sleep.
  while (gpio_get_level(key) == downLevel) {
    vTaskDelay(kKeyLookTicks);
  }
  std::int64_t downSince = -1;
  while (power.ExternalPower()) {
    const std::int64_t now = esp_timer_get_time();
    if (gpio_get_level(key) != downLevel) {
      downSince = -1;
    } else if (downSince < 0) {
      downSince = now;
    } else if (static_cast<std::uint64_t>(now - downSince) >= core::kHoldUs) {
      esp_restart();
    }
    vTaskDelay(kKeyLookTicks);
  }
}

}  // namespace bn::hw
