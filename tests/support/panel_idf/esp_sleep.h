#pragma once

#include <esp_err.h>

// A stand-in for ESP-IDF's header (idf_model.h).

enum esp_sleep_pd_domain_t { ESP_PD_DOMAIN_RTC_PERIPH };
enum esp_sleep_pd_option_t { ESP_PD_OPTION_OFF, ESP_PD_OPTION_ON, ESP_PD_OPTION_AUTO };

esp_err_t esp_sleep_pd_config(esp_sleep_pd_domain_t domain, esp_sleep_pd_option_t option);
