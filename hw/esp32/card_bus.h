#pragma once

#include <driver/gpio.h>
#include <driver/spi_master.h>

#include <atomic>

// The SPI bus that the SD card is on, which each board wires differently:
// the X4 and the X3 share the bus with the panel (xteink/spi_bus.h), the T5,
// the PaperS3 and the Eegoread A4 each have a bus for the card alone
// (OwnCardBus), and the two Metalio boards drive their cards' SDMMC wires as
// such a bus (metalio4plus/card_bus.cpp, metalio4/card_bus.cpp).

namespace bn::hw {

struct CardBus {
  spi_host_device_t host = SPI2_HOST;
  gpio_num_t select = GPIO_NUM_NC;       // The card's select line.
  gpio_num_t panelSelect = GPIO_NUM_NC;  // Only when the panel shares this bus.
};

// Sets up the card's bus the first time it is called, and reports in `bus`
// where the card is on it. Returns false if the bus could not be set up.
// Each board's code defines this function.
[[nodiscard]] bool StartCardBus(CardBus& bus) noexcept;

// The pins of a card that has an SPI bus to itself.
struct CardPins {
  gpio_num_t dataOut = GPIO_NUM_NC;  // MOSI.
  gpio_num_t dataIn = GPIO_NUM_NC;   // MISO.
  gpio_num_t clock = GPIO_NUM_NC;
  gpio_num_t select = GPIO_NUM_NC;
};

// An SPI bus that a card has to itself. A board with such a bus keeps one of
// these, and its StartCardBus() calls Start() once it knows that the pins are
// the card's. The lines that the processor drives stay driven through light
// sleep (KeepPinThroughSleep(), esp32/loop.h). A board whose card needs a
// pull-up of the chip's keeps that on itself.
//
// One task calls Start(); any task may call Ready().
class OwnCardBus {
 public:
  constexpr OwnCardBus(spi_host_device_t host, const CardPins& pins) noexcept : host_(host), pins_(pins) {}

  // Whether Start() has set the bus up.
  bool Ready() const noexcept { return ready_.load(std::memory_order_acquire); }

  // Sets the bus up, unless an earlier call has, and reports in `bus` where
  // the card is on it. Returns false if the bus could not be set up; the next
  // call then tries again.
  [[nodiscard]] bool Start(CardBus& bus) noexcept;

 private:
  spi_host_device_t host_;
  CardPins pins_;
  std::atomic<bool> ready_{false};
};

}  // namespace bn::hw
