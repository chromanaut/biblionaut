#pragma once

#include <freertos/FreeRTOS.h>

#include <cstdint>

// A stand-in for ESP-IDF's header (idf_model.h). The model's queue never makes
// a task wait: it is given no time to.

struct StaticQueue_t {
  std::uint8_t* storage = nullptr;
  UBaseType_t length = 0;
  UBaseType_t itemBytes = 0;
  UBaseType_t first = 0;
  UBaseType_t count = 0;
};
using QueueHandle_t = StaticQueue_t*;

QueueHandle_t xQueueCreateStatic(UBaseType_t length, UBaseType_t itemBytes, std::uint8_t* storage,
                                 StaticQueue_t* memory);
BaseType_t xQueueSend(QueueHandle_t queue, const void* item, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t queue, void* item, TickType_t wait);
UBaseType_t uxQueueSpacesAvailable(QueueHandle_t queue);
