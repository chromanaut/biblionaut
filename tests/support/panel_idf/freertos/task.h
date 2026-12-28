#pragma once

#include <freertos/FreeRTOS.h>

#include <cstdint>

// A stand-in for ESP-IDF's header (idf_model.h).

struct tskTaskControlBlock;
using TaskHandle_t = tskTaskControlBlock*;
using TaskFunction_t = void (*)(void* argument);

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t code, const char* name, std::uint32_t stackBytes, void* argument,
                                   UBaseType_t priority, TaskHandle_t* task, BaseType_t core);
BaseType_t xTaskCreate(TaskFunction_t code, const char* name, std::uint32_t stackBytes, void* argument,
                       UBaseType_t priority, TaskHandle_t* task);
void vTaskDelete(TaskHandle_t task);
void vTaskDelay(TickType_t ticks);
UBaseType_t uxTaskPriorityGet(TaskHandle_t task);
TaskHandle_t xTaskGetCurrentTaskHandle();
BaseType_t xTaskNotifyGive(TaskHandle_t task);
std::uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait);
