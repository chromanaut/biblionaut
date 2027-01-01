#pragma once

#include <cstdint>

#include "soc/gpio_struct.h"

// A stand-in for ESP-IDF's header (port_model.h), for the code that drives the
// two pins of the I2C bus by hand.

void gpio_ll_set_level(gpio_dev_t* hw, std::uint32_t pin, std::uint32_t level);
int gpio_ll_get_level(gpio_dev_t* hw, std::uint32_t pin);
void gpio_ll_od_enable(gpio_dev_t* hw, std::uint32_t pin);
void gpio_ll_input_enable(gpio_dev_t* hw, std::uint32_t pin);
void gpio_ll_output_enable(gpio_dev_t* hw, std::uint32_t pin);
void gpio_ll_set_output_signal_matrix_source(gpio_dev_t* hw, std::uint32_t pin, std::uint32_t signal, bool inverted);
void gpio_ll_set_output_enable_ctrl(gpio_dev_t* hw, std::uint8_t pin, bool byPeripheral, bool inverted);
