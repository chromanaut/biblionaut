#pragma once

#include "freertos/FreeRTOS.h"

using TaskHandle_t = struct tskTaskControlBlock*;

void vTaskDelay(TickType_t ticks);
