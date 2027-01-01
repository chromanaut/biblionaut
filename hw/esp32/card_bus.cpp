#include "esp32/card_bus.h"

#include <driver/spi_master.h>
#include <esp_err.h>

#include <atomic>

#include "esp32/loop.h"

namespace bn::hw {

namespace {

// The most bytes in one transfer, which is a few of the card's blocks.
constexpr int kMaxTransferBytes = 4096;

}  // namespace

bool OwnCardBus::Start(CardBus& bus) noexcept {
  if (!ready_.load(std::memory_order_acquire)) {
    spi_bus_config_t config = {};
    config.mosi_io_num = pins_.dataOut;
    config.miso_io_num = pins_.dataIn;
    config.sclk_io_num = pins_.clock;
    config.quadwp_io_num = -1;
    config.quadhd_io_num = -1;
    config.max_transfer_sz = kMaxTransferBytes;
    if (spi_bus_initialize(host_, &config, SPI_DMA_CH_AUTO) != ESP_OK) {
      return false;
    }
    // The card keeps its power during light sleep, and would react to floating
    // lines.
    KeepPinThroughSleep(pins_.clock);
    KeepPinThroughSleep(pins_.dataOut);
    KeepPinThroughSleep(pins_.select);
    ready_.store(true, std::memory_order_release);
  }
  bus = CardBus{.host = host_, .select = pins_.select};
  return true;
}

}  // namespace bn::hw
