#pragma once

#include <cstdint>

// A stand-in for ESP-IDF's header (idf_model.h). Each look at the clock takes
// a microsecond, so that code that waits by looking at it gets on.

std::int64_t esp_timer_get_time();
