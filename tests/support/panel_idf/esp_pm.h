#pragma once

#include <esp_err.h>

#include <cstdint>

// A stand-in for ESP-IDF's header (idf_model.h).

struct esp_pm_lock;
using esp_pm_lock_handle_t = esp_pm_lock*;

struct esp_pm_config_t {
  int max_freq_mhz;
  int min_freq_mhz;
  bool light_sleep_enable;
};
esp_err_t esp_pm_configure(const void* config);

using esp_pm_light_sleep_cb_t = esp_err_t (*)(std::int64_t sleepUs, void* argument);
struct esp_pm_sleep_cbs_register_config_t {
  esp_pm_light_sleep_cb_t enter_cb;
  esp_pm_light_sleep_cb_t exit_cb;
  void* enter_cb_user_arg;
  void* exit_cb_user_arg;
};
esp_err_t esp_pm_light_sleep_register_cbs(esp_pm_sleep_cbs_register_config_t* callbacks);
