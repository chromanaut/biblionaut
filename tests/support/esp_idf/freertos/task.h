#pragma once

#include "freertos/FreeRTOS.h"

// A stand-in for ESP-IDF's header (esp_err.h, in the folder above).

void vTaskDelay(TickType_t ticks);
