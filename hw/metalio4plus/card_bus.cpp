#include "esp32/card_bus.h"

// The E-Ink 4 Plus's card is on the S31's SDMMC host, with four data lines
// (CLK 24, CMD 25, D0 to D3 on 20 to 23, as the maker's firmware has them),
// not on an SPI bus. The firmware's storage (esp32/sd_storage.cpp) reaches a
// card only through SPI, so on this board it finds no card.

namespace bn::hw {

bool StartCardBus(CardBus& /*bus*/) noexcept { return false; }

}  // namespace bn::hw
