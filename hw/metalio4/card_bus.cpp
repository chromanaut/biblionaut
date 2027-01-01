#include "esp32/card_bus.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>

#include "esp32/loop.h"
#include "metalio4/board.h"

// The E-Ink 4's card is wired for the S3's SDMMC host, with one data line. The
// firmware drives it in SPI mode on the same wires (docs/metalio4.md, The
// card). kMetalio4Board.Found() switches the card's power on.
//
// The chip pulls D0 up, because the card drives the line only while it is
// selected.

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinDataIn = GPIO_NUM_39;  // D0.

constinit OwnCardBus cardBus{
    SPI2_HOST, {.dataOut = GPIO_NUM_40, .dataIn = kPinDataIn, .clock = GPIO_NUM_38, .select = GPIO_NUM_46}};

}  // namespace

bool StartCardBus(CardBus& bus) noexcept {
  // On another board these pins serve other purposes.
  if (!kMetalio4Board.Found()) {
    return false;
  }
  const bool first = !cardBus.Ready();
  if (!cardBus.Start(bus)) {
    return false;
  }
  if (first) {
    gpio_pullup_en(kPinDataIn);
    KeepPullUpThroughSleep(kPinDataIn);
  }
  return true;
}

}  // namespace bn::hw
