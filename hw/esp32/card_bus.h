#pragma once

#include <driver/gpio.h>
#include <driver/spi_master.h>

#include <atomic>

// The SPI bus of the SD card, which each board wires differently. On the X4 and
// the X3, the card shares the bus with the panel (xteink/spi_bus.h). On the
// other boards, the card has a bus to itself (OwnCardBus). The two Metalio
// boards use their card's SDMMC wires as an SPI bus (metalio4plus/card_bus.cpp,
// metalio4/card_bus.cpp). docs/storage.md describes the card.

namespace bn::hw {

struct CardBus {
  spi_host_device_t host = SPI2_HOST;
  gpio_num_t select = GPIO_NUM_NC;       // The card's select line.
  gpio_num_t panelSelect = GPIO_NUM_NC;  // Set only if the panel shares this bus.
};

// Sets up the card's bus on the first call, and writes the bus and its select
// lines to `bus`. Returns false if it could not set up the bus. Each board's
// code defines this function.
[[nodiscard]] bool StartCardBus(CardBus& bus) noexcept;

// The pins of a card that has an SPI bus to itself.
struct CardPins {
  gpio_num_t dataOut = GPIO_NUM_NC;  // MOSI.
  gpio_num_t dataIn = GPIO_NUM_NC;   // MISO.
  gpio_num_t clock = GPIO_NUM_NC;
  gpio_num_t select = GPIO_NUM_NC;
};

// An SPI bus that a card has to itself. The board's StartCardBus() calls
// Start(), after the firmware has detected the board and so knows that the card
// uses these pins.
//
// The bus keeps its output pins driven during light sleep
// (KeepPinThroughSleep(), esp32/loop.h). If the card needs one of the chip's
// pull-ups, the board must keep that pull-up on.
//
// Only one task may call Start(). Any task may call Ready().
class OwnCardBus {
 public:
  constexpr OwnCardBus(spi_host_device_t host, const CardPins& pins) noexcept : host_(host), pins_(pins) {}

  // Returns whether Start() has set up the bus.
  bool Ready() const noexcept { return ready_.load(std::memory_order_acquire); }

  // Sets up the bus if no earlier call has, and writes the bus and the card's
  // select line to `bus`. Returns false if it could not set up the bus. The
  // next call then tries again.
  [[nodiscard]] bool Start(CardBus& bus) noexcept;

 private:
  spi_host_device_t host_;
  CardPins pins_;
  std::atomic<bool> ready_{false};
};

}  // namespace bn::hw
