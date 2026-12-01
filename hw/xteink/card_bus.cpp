#include "esp32/card_bus.h"

#include "xteink/spi_bus.h"

namespace bn::hw {

// The X4 and the X3 have the card on the bus the panel is on, which tells
// the card to keep off it until it is spoken to.
bool StartCardBus(CardBus& bus) noexcept {
  bus = CardBus{.host = kSharedSpiHost, .select = kPinSdCardSelect};
  return StartSharedSpiBus();
}

}  // namespace bn::hw
