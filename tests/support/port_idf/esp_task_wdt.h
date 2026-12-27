#pragma once

#include "esp_err.h"
#include "freertos/task.h"

inline esp_err_t esp_task_wdt_delete(TaskHandle_t /*task*/) { return ESP_OK; }
