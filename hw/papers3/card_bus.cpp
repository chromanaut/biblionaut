#include "esp32/card_bus.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>

#include "papers3/board.h"

// The PaperS3's card has its own SPI bus (MOSI 38, SCK 39, MISO 40, select
// 47), as M5Stack's schematic for the board shows it. The card's DAT1 and
// DAT2 are not connected, so four-line SDMMC is not possible.

namespace bn::hw {

namespace {

constinit OwnCardBus cardBus{
    SPI2_HOST, {.dataOut = GPIO_NUM_38, .dataIn = GPIO_NUM_40, .clock = GPIO_NUM_39, .select = GPIO_NUM_47}};

}  // namespace

bool StartCardBus(CardBus& bus) noexcept {
  // On another board these pins serve other purposes.
  return kPaperS3Board.Found() && cardBus.Start(bus);
}

}  // namespace bn::hw
