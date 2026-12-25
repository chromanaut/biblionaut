#pragma once

#include "freertos/FreeRTOS.h"

// A stand-in for ESP-IDF's header (esp_err.h, in the folder above).

struct StaticSemaphore_t {
  bool given;
};
using SemaphoreHandle_t = StaticSemaphore_t*;

SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t* storage);
BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t ticks);
BaseType_t xSemaphoreGiveFromISR(SemaphoreHandle_t semaphore, BaseType_t* higherPriorityTaskWoken);
