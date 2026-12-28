#pragma once

#include <esp_err.h>

// A stand-in for ESP-IDF's header (idf_model.h). A reading of the model's
// converter is the pin's voltage in millivolts.

enum adc_unit_t { ADC_UNIT_1 };
enum adc_channel_t { ADC_CHANNEL_0 = 0, ADC_CHANNEL_2 = 2, ADC_CHANNEL_4 = 4, ADC_CHANNEL_9 = 9 };
enum adc_atten_t { ADC_ATTEN_DB_0 = 0, ADC_ATTEN_DB_12 = 3 };
enum adc_bitwidth_t { ADC_BITWIDTH_DEFAULT = 0 };

struct adc_oneshot_unit_ctx_t;
using adc_oneshot_unit_handle_t = adc_oneshot_unit_ctx_t*;

struct adc_oneshot_unit_init_cfg_t {
  adc_unit_t unit_id;
};
struct adc_oneshot_chan_cfg_t {
  adc_atten_t atten;
  adc_bitwidth_t bitwidth;
};

esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t* config, adc_oneshot_unit_handle_t* unit);
esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t unit, adc_channel_t channel,
                                     const adc_oneshot_chan_cfg_t* config);
esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t unit, adc_channel_t channel, int* reading);
