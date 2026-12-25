#pragma once

#include <cstddef>
#include <cstdint>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

// A stand-in for ESP-IDF's header (esp_err.h, in the folder above).

enum spi_host_device_t : int { SPI1_HOST = 0, SPI2_HOST = 1, SPI3_HOST = 2 };

inline constexpr std::uint32_t SPI_DEVICE_3WIRE = 1U << 2U;
inline constexpr std::uint32_t SPI_DEVICE_HALFDUPLEX = 1U << 4U;
inline constexpr std::uint32_t SPI_TRANS_USE_RXDATA = 1U << 2U;
inline constexpr std::uint32_t SPI_TRANS_USE_TXDATA = 1U << 3U;
inline constexpr std::uint32_t SPI_TRANS_DMA_BUFFER_ALIGN_MANUAL = 1U << 7U;

struct spi_device_interface_config_t {
  std::uint8_t mode;
  int clock_speed_hz;
  int spics_io_num;
  std::uint32_t flags;
  int queue_size;
};

struct spi_transaction_t {
  std::uint32_t flags;
  std::size_t length;  // In bits, as rxlength is.
  std::size_t rxlength;
  union {
    const void* tx_buffer;
    std::uint8_t tx_data[4];
  };
  union {
    void* rx_buffer;
    std::uint8_t rx_data[4];
  };
};

struct spi_device_t;
using spi_device_handle_t = spi_device_t*;

esp_err_t spi_bus_add_device(spi_host_device_t host, const spi_device_interface_config_t* config,
                             spi_device_handle_t* device);
esp_err_t spi_device_acquire_bus(spi_device_handle_t device, TickType_t wait);
void spi_device_release_bus(spi_device_handle_t device);
esp_err_t spi_device_polling_transmit(spi_device_handle_t device, spi_transaction_t* transaction);
