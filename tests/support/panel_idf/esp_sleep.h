#pragma once

#include <driver/gpio.h>
#include <esp_err.h>

#include <cstdint>

// A stand-in for ESP-IDF's header (idf_model.h).

enum esp_sleep_pd_domain_t { ESP_PD_DOMAIN_RTC_PERIPH };
enum esp_sleep_pd_option_t { ESP_PD_OPTION_OFF, ESP_PD_OPTION_ON, ESP_PD_OPTION_AUTO };

esp_err_t esp_sleep_pd_config(esp_sleep_pd_domain_t domain, esp_sleep_pd_option_t option);

enum esp_sleep_source_t : unsigned { ESP_SLEEP_WAKEUP_TIMER = 4, ESP_SLEEP_WAKEUP_GPIO = 7 };
// A bit for each source that ended the last light sleep.
std::uint32_t esp_sleep_get_wakeup_causes();
esp_err_t esp_sleep_enable_gpio_wakeup();
esp_err_t esp_sleep_enable_ext0_wakeup(gpio_num_t pin, int level);
// Calls the test's function for it (Hardware::deepSleep), which must end the
// program.
[[noreturn]] void esp_deep_sleep_start();
