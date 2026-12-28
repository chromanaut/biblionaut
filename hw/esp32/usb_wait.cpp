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

// How often the wait looks at the Power key and at USB power.
constexpr TickType_t kKeyLookTicks = pdMS_TO_TICKS(20);

}  // namespace

void StayAwakeOnUsbPower(core::Power& power, gpio_num_t key, int downLevel) noexcept {
  (void)power.SetMode(core::PowerMode::kAwake);
  // The wait has no bound, so the loop's task leaves the watchdog.
  (void)esp_task_wdt_delete(nullptr);
  // The press that asked for sleep ends first.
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
