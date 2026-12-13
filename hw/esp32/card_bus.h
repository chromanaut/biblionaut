#pragma once

#include <driver/gpio.h>
#include <driver/spi_master.h>

// The SPI bus that the SD card is on, which each board wires differently:
// the X4 and the X3 share the bus with the panel (xteink/spi_bus.h), the T5
// has a bus for the card alone (t5/card_bus.cpp), and the Metalio E-Ink 4
// Plus drives its card's SDMMC wires as an SPI bus (metalio4plus/card_bus.cpp).

namespace bn::hw {

struct CardBus {
  spi_host_device_t host = SPI2_HOST;
  gpio_num_t select = GPIO_NUM_NC;  // The card's select line.
};

// Sets up the card's bus the first time it is called, and reports in `bus`
// where the card is on it. Returns false if the bus could not be set up.
// Each board's code defines this function.
[[nodiscard]] bool StartCardBus(CardBus& bus) noexcept;

}  // namespace bn::hw
