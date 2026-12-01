#pragma once

#include <driver/gpio.h>
#include <driver/spi_master.h>

// The SPI bus the SD card is on, which each board wires its own way: the
// X4 and the X3 share theirs with the panel (xteink/spi_bus.h), and the T5
// has one for the card alone (t5/card_bus.cpp).

namespace bn::hw {

struct CardBus {
  spi_host_device_t host = SPI2_HOST;
  gpio_num_t select = GPIO_NUM_NC;  // The card's select line.
};

// Sets the card's bus up, the first time it is called, and says where the
// card is on it. False if the bus could not be set up. The board's own code
// defines it.
[[nodiscard]] bool StartCardBus(CardBus& bus) noexcept;

}  // namespace bn::hw
