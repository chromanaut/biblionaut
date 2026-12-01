#include "esp32/card_bus.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_err.h>

#include <atomic>

#include "t5/board.h"

// The T5's card is on an SPI bus of its own (MOSI 13, SCK 14, MISO 21,
// select 12), which a radio the Lite does not have would share.

namespace bn::hw {

namespace {

constexpr spi_host_device_t kHost = SPI2_HOST;
constexpr gpio_num_t kPinDataOut = GPIO_NUM_13;
constexpr gpio_num_t kPinClock = GPIO_NUM_14;
constexpr gpio_num_t kPinDataIn = GPIO_NUM_21;
constexpr gpio_num_t kPinSelect = GPIO_NUM_12;

// The most one transfer carries: a few of the card's blocks.
constexpr int kMaxTransferBytes = 4096;

std::atomic<bool> busReady{false};

}  // namespace

bool StartCardBus(CardBus& bus) noexcept {
  // On another board these pins are something else.
  if (!IsT5()) {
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
