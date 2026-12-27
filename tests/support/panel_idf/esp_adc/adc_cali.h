#pragma once

#include <esp_err.h>

// A stand-in for ESP-IDF's header (idf_model.h).

struct adc_cali_scheme_t;
using adc_cali_handle_t = adc_cali_scheme_t*;

esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t scheme, int reading, int* millivolts);
