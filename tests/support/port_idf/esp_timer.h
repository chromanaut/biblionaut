#pragma once

#include <cstdint>

#include "esp_err.h"

using esp_timer_handle_t = struct esp_timer*;
using esp_timer_cb_t = void (*)(void* arg);

enum esp_timer_dispatch_t { ESP_TIMER_TASK };

struct esp_timer_create_args_t {
  esp_timer_cb_t callback;
  void* arg;
  esp_timer_dispatch_t dispatch_method;
  const char* name;
  bool skip_unhandled_events;
};

std::int64_t esp_timer_get_time();
esp_err_t esp_timer_create(const esp_timer_create_args_t* args, esp_timer_handle_t* timer);
esp_err_t esp_timer_start_periodic(esp_timer_handle_t timer, std::uint64_t periodUs);
esp_err_t esp_timer_stop_blocking(esp_timer_handle_t timer, std::uint32_t timeoutTicks);
