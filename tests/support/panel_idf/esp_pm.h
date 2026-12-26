#pragma once

// A stand-in for ESP-IDF's header (idf_model.h).

struct esp_pm_lock;
using esp_pm_lock_handle_t = esp_pm_lock*;
