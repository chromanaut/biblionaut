#pragma once

#include <esp_err.h>

#include <cstdint>

// A stand-in for ESP-IDF's header (idf_model.h). Each look at the clock takes
// a microsecond, so that code that waits by looking at it gets on.

std::int64_t esp_timer_get_time();

// The model fires no timer by itself: a driver can make one and start it, and
// a test runs its function (RunTimer()).
struct esp_timer;
using esp_timer_handle_t = esp_timer*;
enum esp_timer_dispatch_t { ESP_TIMER_TASK };
struct esp_timer_create_args_t {
  void (*callback)(void* arg);
  void* arg;
  esp_timer_dispatch_t dispatch_method;
  const char* name;
  bool skip_unhandled_events;
};
esp_err_t esp_timer_create(const esp_timer_create_args_t* config, esp_timer_handle_t* timer);
esp_err_t esp_timer_start_periodic(esp_timer_handle_t timer, std::uint64_t periodUs);
esp_err_t esp_timer_stop_blocking(esp_timer_handle_t timer, std::uint32_t timeoutTicks);
