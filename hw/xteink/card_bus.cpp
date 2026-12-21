#include "esp32/card_bus.h"

#include "xteink/spi_bus.h"

namespace bn::hw {

// On the X4 and the X3, the card shares the panel's bus. Starting the bus
// commands the card to stay off it until the firmware addresses the card.
bool StartCardBus(CardBus& bus) noexcept {
  bus = CardBus{.host = kSharedSpiHost, .select = kPinSdCardSelect, .panelSelect = kPinPanelSelect};
  return StartSharedSpiBus();
}

}  // namespace bn::hw
