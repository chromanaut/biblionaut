#pragma once

#include <esp_err.h>
#include <esp_lcd_panel_io.h>

#include <cstddef>
#include <cstdint>

// A stand-in for ESP-IDF's header (idf_model.h).

struct esp_lcd_i80_bus;
using esp_lcd_i80_bus_handle_t = esp_lcd_i80_bus*;

inline constexpr int LCD_CLK_SRC_DEFAULT = 0;

struct esp_lcd_i80_bus_config_t {
  int dc_gpio_num;
  int wr_gpio_num;
  int clk_src;
  int data_gpio_nums[16];
  std::size_t bus_width;
  std::size_t max_transfer_bytes;
  std::size_t dma_burst_size;
};

struct esp_lcd_panel_io_i80_config_t {
  int cs_gpio_num;
  std::uint32_t pclk_hz;
  std::size_t trans_queue_depth;
  esp_lcd_panel_io_color_trans_done_cb_t on_color_trans_done;
  void* user_ctx;
  int lcd_cmd_bits;
  int lcd_param_bits;
  struct {
    unsigned dc_idle_level;
    unsigned dc_cmd_level;
    unsigned dc_dummy_level;
    unsigned dc_data_level;
  } dc_levels;
  struct {
    unsigned pclk_idle_low;
  } flags;
};

esp_err_t esp_lcd_new_i80_bus(const esp_lcd_i80_bus_config_t* config, esp_lcd_i80_bus_handle_t* bus);
esp_err_t esp_lcd_del_i80_bus(esp_lcd_i80_bus_handle_t bus);
esp_err_t esp_lcd_new_panel_io_i80(esp_lcd_i80_bus_handle_t bus, const esp_lcd_panel_io_i80_config_t* config,
                                   esp_lcd_panel_io_handle_t* io);
