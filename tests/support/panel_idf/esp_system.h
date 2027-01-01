#pragma once

// A stand-in for ESP-IDF's header (idf_model.h).

enum esp_reset_reason_t { ESP_RST_POWERON = 1, ESP_RST_SW = 3 };
// Returns the reason that a test sets (StartFromPowerOff(), StartByRestart()).
esp_reset_reason_t esp_reset_reason();

// Ends the program.
[[noreturn]] void esp_restart();
