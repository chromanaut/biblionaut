#pragma once

#include "freertos/FreeRTOS.h"

// The model has one thread, so a lock is always free.
struct StaticSemaphore_t {};
using SemaphoreHandle_t = StaticSemaphore_t*;

SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* memory);
BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t semaphore);
