#include "esp32/card_bus.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>

#include "esp32/loop.h"
#include "t5/board.h"

// The T5's card has its own SPI bus (MOSI 13, SCK 14, MISO 21, select 12).
// A radio, which the Lite does not have, would share it.

namespace bn::hw {

namespace {

constexpr CardPins kPins{.dataOut = GPIO_NUM_13, .dataIn = GPIO_NUM_21, .clock = GPIO_NUM_14, .select = GPIO_NUM_12};

constinit OwnCardBus cardBus{SPI2_HOST, kPins};

}  // namespace

bool StartCardBus(CardBus& bus) noexcept {
  // On another board these pins serve other purposes.
  if (!kT5Board.Found() || !cardBus.Start(bus)) {
    return false;
  }
  // The lines that the processor drives stay driven through light sleep: the
  // card has power and is still listening.
  KeepPinThroughSleep(kPins.clock);
  KeepPinThroughSleep(kPins.dataOut);
  KeepPinThroughSleep(kPins.select);
  return true;
}

}  // namespace bn::hw
