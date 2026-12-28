#pragma once

#include <cstdint>

#include "freertos/FreeRTOS.h"

using QueueHandle_t = struct QueueDefinition*;
struct StaticQueue_t {};

QueueHandle_t xQueueCreateStatic(UBaseType_t length, UBaseType_t itemSize, std::uint8_t* storage,
                                 StaticQueue_t* control);
BaseType_t xQueueSend(QueueHandle_t queue, const void* item, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t queue, void* item, TickType_t wait);
UBaseType_t uxQueueSpacesAvailable(QueueHandle_t queue);
