#pragma once

#include <esp_err.h>

#include <cstddef>

// A stand-in for ESP-IDF's header (idf_model.h).

struct esp_lcd_panel_io;
using esp_lcd_panel_io_handle_t = esp_lcd_panel_io*;
struct esp_lcd_panel_io_event_data_t {};
using esp_lcd_panel_io_color_trans_done_cb_t = bool (*)(esp_lcd_panel_io_handle_t io,
                                                        esp_lcd_panel_io_event_data_t* data, void* context);

esp_err_t esp_lcd_panel_io_tx_color(esp_lcd_panel_io_handle_t io, int command, const void* color, std::size_t bytes);
esp_err_t esp_lcd_panel_io_del(esp_lcd_panel_io_handle_t io);
