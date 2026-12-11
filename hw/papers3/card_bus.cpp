#include "esp32/card_bus.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_err.h>

#include <atomic>

#include "papers3/board.h"

// The PaperS3's card has its own SPI bus (MOSI 38, SCK 39, MISO 40, select
// 47), as M5Stack's schematic for the board shows it. The card's DAT1 and
// DAT2 are not connected, so four-line SDMMC is not possible.

namespace bn::hw {

namespace {

constexpr spi_host_device_t kHost = SPI2_HOST;
constexpr gpio_num_t kPinDataOut = GPIO_NUM_38;
constexpr gpio_num_t kPinClock = GPIO_NUM_39;
constexpr gpio_num_t kPinDataIn = GPIO_NUM_40;
constexpr gpio_num_t kPinSelect = GPIO_NUM_47;

// The most one transfer carries: a few of the card's blocks.
constexpr int kMaxTransferBytes = 4096;

std::atomic<bool> busReady{false};

}  // namespace

bool StartCardBus(CardBus& bus) noexcept {
  // On another board these pins serve other purposes.
  if (!IsPaperS3()) {
    return false;
  }
  if (!busReady.load(std::memory_order_acquire)) {
    spi_bus_config_t config = {};
    config.mosi_io_num = kPinDataOut;
    config.miso_io_num = kPinDataIn;
    config.sclk_io_num = kPinClock;
    config.quadwp_io_num = -1;
    config.quadhd_io_num = -1;
    config.max_transfer_sz = kMaxTransferBytes;
    if (spi_bus_initialize(kHost, &config, SPI_DMA_CH_AUTO) != ESP_OK) {
      return false;
    }
    busReady.store(true, std::memory_order_release);
  }
  bus = CardBus{.host = kHost, .select = kPinSelect};
  return true;
}

}  // namespace bn::hw
