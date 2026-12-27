#pragma once

#include <esp_err.h>

#include <cstdint>

// A stand-in for ESP-IDF's header (idf_model.h).

enum ledc_mode_t { LEDC_LOW_SPEED_MODE };
enum ledc_channel_t { LEDC_CHANNEL_0, LEDC_CHANNEL_1 };
enum ledc_timer_t { LEDC_TIMER_0 };
enum ledc_timer_bit_t { LEDC_TIMER_10_BIT = 10, LEDC_TIMER_11_BIT = 11 };
enum ledc_clk_cfg_t { LEDC_AUTO_CLK, LEDC_USE_PLL_DIV_CLK, LEDC_USE_XTAL_CLK };
enum ledc_sleep_mode_t { LEDC_SLEEP_MODE_NO_ALIVE_NO_PD, LEDC_SLEEP_MODE_KEEP_ALIVE };

struct ledc_timer_config_t {
  ledc_mode_t speed_mode;
  ledc_timer_bit_t duty_resolution;
  ledc_timer_t timer_num;
  std::uint32_t freq_hz;
  ledc_clk_cfg_t clk_cfg;
  bool deconfigure;
};

struct ledc_channel_config_t {
  int gpio_num;
  ledc_mode_t speed_mode;
  ledc_channel_t channel;
  ledc_timer_t timer_sel;
  std::uint32_t duty;
  int hpoint;
  ledc_sleep_mode_t sleep_mode;
};

esp_err_t ledc_timer_config(const ledc_timer_config_t* config);
esp_err_t ledc_timer_pause(ledc_mode_t mode, ledc_timer_t timer);
esp_err_t ledc_channel_config(const ledc_channel_config_t* config);
esp_err_t ledc_set_duty(ledc_mode_t mode, ledc_channel_t channel, std::uint32_t duty);
esp_err_t ledc_update_duty(ledc_mode_t mode, ledc_channel_t channel);
esp_err_t ledc_stop(ledc_mode_t mode, ledc_channel_t channel, std::uint32_t idleLevel);
