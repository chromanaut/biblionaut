#pragma once

#include <cstdint>

#include "esp_err.h"

// A stand-in for ESP-IDF's header (esp_err.h, in the folder above).

enum gpio_num_t : int {
  GPIO_NUM_NC = -1,
  GPIO_NUM_1 = 1,
  GPIO_NUM_2 = 2,
  GPIO_NUM_3 = 3,
  GPIO_NUM_4 = 4,
};
enum gpio_mode_t : int { GPIO_MODE_DISABLE = 0, GPIO_MODE_INPUT = 1, GPIO_MODE_OUTPUT = 2 };
enum gpio_int_type_t : int { GPIO_INTR_DISABLE = 0, GPIO_INTR_POSEDGE = 1, GPIO_INTR_NEGEDGE = 2 };

struct gpio_config_t {
  std::uint64_t pin_bit_mask;
  gpio_mode_t mode;
  gpio_int_type_t intr_type;
};
using gpio_isr_t = void (*)(void*);

esp_err_t gpio_config(const gpio_config_t* config);
esp_err_t gpio_set_level(gpio_num_t pin, std::uint32_t level);
int gpio_get_level(gpio_num_t pin);
esp_err_t gpio_install_isr_service(int flags);
esp_err_t gpio_isr_handler_add(gpio_num_t pin, gpio_isr_t handler, void* context);
