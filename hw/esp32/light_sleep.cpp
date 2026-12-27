#include "esp32/light_sleep.h"

#include <esp_err.h>
#include <esp_pm.h>
#include <sdkconfig.h>

#include <atomic>
#include <cstdint>

#include "core/power.h"
#include "esp32/loop.h"

namespace bn::hw {

void LightSleepCount::Start() noexcept {
  if (started_) {
    return;
  }
  started_ = true;
#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
  esp_pm_sleep_cbs_register_config_t callbacks = {};
  callbacks.enter_cb = &OnSleep;
  callbacks.exit_cb = &OnWake;
  callbacks.exit_cb_user_arg = this;
  (void)esp_pm_light_sleep_register_cbs(&callbacks);
#endif
}

// The mark records the chip as asleep until OnWake() clears it, so a reset
// that comes in between is known to have come during a sleep.
esp_err_t LightSleepCount::OnSleep(std::int64_t /*expectedUs*/, void* /*self*/) noexcept {
  MarkLightSleep(true);
  return ESP_OK;
}

esp_err_t LightSleepCount::OnWake(std::int64_t sleptUs, void* self) noexcept {
  MarkLightSleep(false);
  auto* count = static_cast<LightSleepCount*>(self);
  if (sleptUs > 0) {
    count->asleepUs_.fetch_add(static_cast<std::uint64_t>(sleptUs), std::memory_order_relaxed);
    count->sleeps_.fetch_add(1, std::memory_order_relaxed);
  }
  return ESP_OK;
}

bool SetModeAtFullSpeed(core::PowerMode mode, [[maybe_unused]] int mhz,
                        [[maybe_unused]] LightSleepCount& sleeps) noexcept {
#if CONFIG_PM_ENABLE
  if (mode != core::PowerMode::kLowClock) {
    esp_pm_config_t config = {};
    config.max_freq_mhz = mhz;
    config.min_freq_mhz = mhz;
    config.light_sleep_enable = mode == core::PowerMode::kLightSleep;
    if (config.light_sleep_enable) {
      sleeps.Start();
    }
    return esp_pm_configure(&config) == ESP_OK;
  }
#endif
  return mode == core::PowerMode::kAwake;
}

}  // namespace bn::hw
