#include "esp32/start_press.h"

#include <driver/gpio.h>
#include <esp_private/esp_clk.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <soc/rtc.h>

#include <cstdint>

#include "core/power.h"
#include "hw/power_on_hold.h"

namespace bn::hw {

namespace {

// The interval between Confirm()'s readings of the key.
constexpr TickType_t kKeyLookTicks = pdMS_TO_TICKS(10);

std::uint64_t NowUs() noexcept { return static_cast<std::uint64_t>(esp_timer_get_time()); }

}  // namespace

void StartPress::Watch() noexcept {
  if (esp_reset_reason() != ESP_RST_POWERON) {
    return;
  }
  // ESP-IDF's timer starts only after the bootloader has loaded the firmware,
  // but the RTC's counter starts with the chip. Do not use
  // esp_rtc_get_time_us() here, because it leaves out the time before ESP-IDF
  // measured the counter's rate.
  const std::uint64_t chipRanUs = rtc_time_slowclk_to_us(rtc_time_get(), esp_clk_slowclk_cal_get());
  hold_.Begin(NowUs(), chipRanUs);
}

void StartPress::Confirm(core::Power& power) noexcept {
  using Press = PowerOnHold::Press;
  if (confirmed_) {
    return;
  }
  confirmed_ = true;
  // The timer that reads the keys also calls Look(), through See(). The
  // readings here are enough if that timer could not start.
  const auto look = [this] { return hold_.Look(gpio_get_level(key_) == downLevel_, NowUs()); };
  Press press = look();
  while (press == Press::kWaiting || (press == Press::kReleased && NowUs() < hold_.UntilUs())) {
    vTaskDelay(kKeyLookTicks);
    press = look();
  }
  if (press == Press::kReleased && power.ConfirmOnBattery()) {
    power.SwitchOff();
  }
}

}  // namespace bn::hw
