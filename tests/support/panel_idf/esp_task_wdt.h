#pragma once

#include <esp_err.h>
#include <freertos/task.h>

// A stand-in for ESP-IDF's header (idf_model.h).

esp_err_t esp_task_wdt_delete(TaskHandle_t task);
