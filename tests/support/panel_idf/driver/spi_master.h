#pragma once

#include <esp_err.h>
#include <freertos/FreeRTOS.h>

#include <cstddef>
#include <cstdint>

// A stand-in for ESP-IDF's header (idf_model.h).

struct spi_device_t;
using spi_device_handle_t = spi_device_t*;
enum spi_host_device_t { SPI1_HOST, SPI2_HOST, SPI3_HOST };
inline constexpr int SPI_DMA_CH_AUTO = 3;
inline constexpr std::uint32_t SPI_DEVICE_3WIRE = 1U << 2U;
inline constexpr std::uint32_t SPI_DEVICE_HALFDUPLEX = 1U << 4U;
inline constexpr std::uint32_t SPI_TRANS_USE_RXDATA = 1U << 2U;
inline constexpr std::uint32_t SPI_TRANS_USE_TXDATA = 1U << 3U;
inline constexpr std::uint32_t SPI_TRANS_DMA_BUFFER_ALIGN_MANUAL = 1U << 11U;

struct spi_bus_config_t {
  int mosi_io_num;
  int miso_io_num;
  int sclk_io_num;
  int quadwp_io_num;
  int quadhd_io_num;
  int max_transfer_sz;
};
struct spi_device_interface_config_t {
  int clock_speed_hz;
  std::uint8_t mode;
  int spics_io_num;
  std::uint32_t flags;
  int queue_size;
};
struct spi_transaction_t {
  std::uint32_t flags;
  std::size_t length;  // In bits, as rxlength is.
  std::size_t rxlength;
  const void* tx_buffer;
  std::uint8_t tx_data[4];
  void* rx_buffer;
  std::uint8_t rx_data[4];
};

esp_err_t spi_bus_initialize(spi_host_device_t host, const spi_bus_config_t* config, int dma);
esp_err_t spi_bus_add_device(spi_host_device_t host, const spi_device_interface_config_t* config,
                             spi_device_handle_t* device);
esp_err_t spi_device_acquire_bus(spi_device_handle_t device, TickType_t wait);
void spi_device_release_bus(spi_device_handle_t device);
esp_err_t spi_device_polling_transmit(spi_device_handle_t device, spi_transaction_t* transaction);
