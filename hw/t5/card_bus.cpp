#include "esp32/card_bus.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>

#include "t5/board.h"

namespace bn::hw {

namespace {

// A T5 with a radio has the radio on this bus too. The Lite has no radio.
constinit OwnCardBus cardBus{
    SPI2_HOST, {.dataOut = GPIO_NUM_13, .dataIn = GPIO_NUM_21, .clock = GPIO_NUM_14, .select = GPIO_NUM_12}};

}  // namespace

bool StartCardBus(CardBus& bus) noexcept {
  // On another board, these pins have other uses.
  return kT5Board.Found() && cardBus.Start(bus);
}

}  // namespace bn::hw
