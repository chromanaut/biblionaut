// Replaces most of ESP-IDF's headers in a host build of the card's driver and
// of ESP-IDF's SD commands. card_storage.cpp defines the functions. The build
// uses a few of ESP-IDF's own headers. In place of each other header that those
// sources include, tools/check-fatfs.py makes one that only includes this file.
#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// The log. It discards its arguments, whose printf formats are for a 32-bit
// processor.
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGD(...) ((void)0)
#define ESP_LOGV(...) ((void)0)
int esp_rom_printf(const char* format, ...);

// FreeRTOS, with a tick of a millisecond.
typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef struct {
  bool taken;
} StaticSemaphore_t;
typedef StaticSemaphore_t* SemaphoreHandle_t;
#define pdTRUE 1
#define pdFALSE 0
#define portMAX_DELAY UINT32_MAX
#define portTICK_PERIOD_MS 1
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* memory);
BaseType_t xSemaphoreTake(SemaphoreHandle_t mutex, TickType_t ticks);
BaseType_t xSemaphoreGive(SemaphoreHandle_t mutex);
void vTaskDelay(TickType_t ticks);
int64_t esp_timer_get_time(void);

// The heap.
#define MALLOC_CAP_DMA 1
#define MALLOC_CAP_INTERNAL 2
void* heap_caps_malloc(size_t bytes, uint32_t caps);
void heap_caps_free(void* block);
size_t heap_caps_get_allocated_size(void* block);

// The pins and the SPI bus.
typedef enum { GPIO_NUM_NC = -1, GPIO_NUM_0 = 0, GPIO_NUM_13 = 13 } gpio_num_t;
typedef enum { GPIO_MODE_INPUT, GPIO_MODE_OUTPUT } gpio_mode_t;
esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level);
esp_err_t gpio_set_direction(gpio_num_t pin, gpio_mode_t mode);

typedef enum { SPI1_HOST, SPI2_HOST } spi_host_device_t;
#define SDSPI_DEFAULT_HOST SPI2_HOST
typedef struct {
  uint8_t mode;
  int clock_speed_hz;
  int spics_io_num;
  int queue_size;
} spi_device_interface_config_t;
typedef struct {
  size_t length;
  const void* tx_buffer;
} spi_transaction_t;
typedef int* spi_device_handle_t;
esp_err_t spi_bus_add_device(spi_host_device_t host, const spi_device_interface_config_t* config,
                             spi_device_handle_t* device);
esp_err_t spi_bus_remove_device(spi_device_handle_t device);
esp_err_t spi_device_acquire_bus(spi_device_handle_t device, TickType_t ticks);
void spi_device_release_bus(spi_device_handle_t device);
esp_err_t spi_device_polling_transmit(spi_device_handle_t device, spi_transaction_t* transfer);

#ifdef __cplusplus
}
#endif
