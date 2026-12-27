#include "esp32/card_bus.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>

#include "eegoreada4/board.h"

// The card of the Eegoread A4 and A4 Lite has its own SPI bus (MOSI 38, SCK
// 39, MISO 40, select 47). kEegoreadA4Board.Found() has switched the card's power on.

namespace bn::hw {

namespace {

constinit OwnCardBus cardBus{
    SPI2_HOST, {.dataOut = GPIO_NUM_38, .dataIn = GPIO_NUM_40, .clock = GPIO_NUM_39, .select = GPIO_NUM_47}};

}  // namespace

bool StartCardBus(CardBus& bus) noexcept {
  // On another board these pins serve other purposes.
  return kEegoreadA4Board.Found() && cardBus.Start(bus);
}

}  // namespace bn::hw
