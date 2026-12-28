#include "esp32/card_bus.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>

#include "esp32/loop.h"
#include "metalio4/board.h"

// The E-Ink 4's card is wired for the S3's SDMMC host, with one data line:
// CLK on GPIO38, CMD on 40, D0 on 39 and DAT3 on 46, as the maker's firmware
// has them. The firmware drives the card in SPI mode on the same wires, as
// the storage code drives every board's card (esp32/sd_storage.cpp): CLK is
// the clock, CMD carries data to the card, D0 carries data from it, and DAT3
// selects it. The board connects neither D1 nor D2 to the chip.
//
// The maker's firmware takes GPIO46 for a pin that can only be an input, as
// it is on the ESP32-S2. On the S3 it is an output too.
//
// The chip pulls D0 up, which the card drives only while it is selected.
// kMetalio4Board.Found() has switched the card's power on.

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
