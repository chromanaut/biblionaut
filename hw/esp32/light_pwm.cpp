#include "esp32/light_pwm.h"

#include <esp_err.h>
#include <esp_rom_sys.h>
#include <esp_sleep.h>

#include <algorithm>
#include <cstddef>

namespace bn::hw {

namespace {

constexpr ledc_mode_t kMode = LEDC_LOW_SPEED_MODE;
constexpr ledc_timer_t kTimer = LEDC_TIMER_0;

}  // namespace

bool LightPwm::Start() noexcept {
  bool ready = StartTimer();
  for (const Output& output : outputs_) {
    ledc_channel_config_t channel = {};
    channel.gpio_num = output.pin;
    channel.speed_mode = kMode;
    channel.channel = output.channel;
    channel.timer_sel = kTimer;
    channel.duty = 0;
    channel.hpoint = 0;
    // This setting also keeps the pin driven in light sleep, whether the light
    // is on or off. A floating pin could switch the LED driver on.
    channel.sleep_mode = LEDC_SLEEP_MODE_KEEP_ALIVE;
    ready = ready && ledc_channel_config(&channel) == ESP_OK;
  }
  if (!ready) {
    StopTimer();
    return false;
  }
  return Off();
}

bool LightPwm::Drive(std::span<const std::uint32_t> duties) noexcept {
  if (std::ranges::all_of(duties, [](std::uint32_t duty) { return duty == 0; })) {
    return Off();
  }
  if (!running_ && !StartTimer()) {
    return false;
  }
  bool driven = duties.size() == outputs_.size();
  // Sets every output, even if an earlier output fails.
  for (std::size_t i = 0; i < std::min(duties.size(), outputs_.size()); ++i) {
    const ledc_channel_t channel = outputs_[i].channel;
    const bool taken = ledc_set_duty(kMode, channel, duties[i]) == ESP_OK && ledc_update_duty(kMode, channel) == ESP_OK;
    driven = driven && taken;
  }
  return driven;
}

bool LightPwm::Off() noexcept {
  if (!running_) {
    return true;
  }
  bool off = true;
  for (const Output& output : outputs_) {
    const bool stopped = ledc_stop(kMode, output.channel, 0) == ESP_OK;
    off = off && stopped;
  }
  if (!off) {
    return false;
  }
  // Each output goes low at the start of the timer's next period. If the timer
  // stopped before that, the light could stay on at its full current.
  esp_rom_delay_us(2'000'000 / hz_);
  StopTimer();
  return true;
}

ledc_timer_config_t LightPwm::Timer(bool deconfigure) const noexcept {
  return {.speed_mode = kMode,
          .duty_resolution = resolution_,
          .timer_num = kTimer,
          .freq_hz = hz_,
          .clk_cfg = LEDC_USE_XTAL_CLK,
          .deconfigure = deconfigure};
}

bool LightPwm::StartTimer() noexcept {
  const ledc_timer_config_t timer = Timer(/*deconfigure=*/false);
  if (ledc_timer_config(&timer) != ESP_OK) {
    return false;
  }
  running_ = true;
  if (lowPowerPins_) {
    (void)esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
  }
  return true;
}

void LightPwm::StopTimer() noexcept {
  if (!running_ || ledc_timer_pause(kMode, kTimer) != ESP_OK) {
    return;
  }
  // Deleting the timer lets ESP-IDF switch the crystal off in light sleep. It
  // fails only for a timer that still runs or was never set up.
  const ledc_timer_config_t timer = Timer(/*deconfigure=*/true);
  (void)ledc_timer_config(&timer);
  running_ = false;
  if (lowPowerPins_) {
    // This also cancels the driver's own request for the domain. The driver
    // makes that request when it sets up an output, and never cancels it.
    (void)esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_AUTO);
  }
}

}  // namespace bn::hw
