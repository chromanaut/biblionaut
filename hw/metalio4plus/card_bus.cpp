#include "esp32/card_bus.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>

#include <array>

#include "esp32/loop.h"
#include "metalio4plus/board.h"

// The E-Ink 4 Plus's card is wired for the S31's SDMMC host, with four data
// lines: CLK on GPIO24, CMD on 25, and D0 to D3 on 20 to 23, as the maker's
// firmware has them. These pins are ordinary GPIOs until ESP-IDF's SDMMC
// driver gives them to that host, which this firmware never asks it to do.
// So the firmware drives the card in SPI mode on the same wires, as the
// storage code drives every board's card (esp32/sd_storage.cpp): CLK is the
// clock, CMD carries data to the card, D0 carries data from it, and D3
// selects it. SPI mode does not use D1 and D2.
//
// The maker's firmware turns on the chip's pull-ups on all six lines, so the
// board may have none of its own. This code turns them on for the lines
// that nothing drives: D0, which the card drives only while it is selected,
// and D1 and D2, which a card should not find floating. D3 needs none: the
// storage code's driver drives it while it uses the card, and the storage
// code drives it high whenever the driver lets it go.

namespace bn::hw {

namespace {

constexpr spi_host_device_t kHost = SPI2_HOST;
constexpr gpio_num_t kPinClock = GPIO_NUM_24;    // CLK.
constexpr gpio_num_t kPinDataOut = GPIO_NUM_25;  // CMD.
constexpr gpio_num_t kPinDataIn = GPIO_NUM_20;   // D0.
constexpr gpio_num_t kPinData1 = GPIO_NUM_21;    // D1, unused.
constexpr gpio_num_t kPinData2 = GPIO_NUM_22;    // D2, unused.
constexpr gpio_num_t kPinSelect = GPIO_NUM_23;   // D3.

constexpr std::array kCardPins = {kPinClock, kPinDataOut, kPinDataIn, kPinData1, kPinData2, kPinSelect};

constinit OwnCardBus cardBus{kHost,
                             {.dataOut = kPinDataOut, .dataIn = kPinDataIn, .clock = kPinClock, .select = kPinSelect}};

}  // namespace

void HoldMetalio4PlusCardLow() noexcept {
  for (const gpio_num_t pin : kCardPins) {
    gpio_set_level(pin, 0);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    gpio_set_level(pin, 0);
    gpio_hold_en(pin);
  }
}

bool StartCardBus(CardBus& bus) noexcept {
  // On another board these pins serve other purposes.
  if (!kMetalio4PlusBoard.Found()) {
    return false;
  }
  const bool first = !cardBus.Ready();
  if (first) {
    // The maker's firmware holds the card's lines low while the board
    // sleeps, and on the S31 a hold outlasts a restart of the processor.
    for (const gpio_num_t pin : kCardPins) {
      gpio_hold_dis(pin);
    }
    // Pulled up, and neither driven nor read.
    gpio_reset_pin(kPinData1);
    gpio_reset_pin(kPinData2);
  }
  if (!cardBus.Start(bus)) {
    return false;
  }
  if (first) {
    gpio_pullup_en(kPinDataIn);
    // Light sleep must not let any of the card's lines float.
    for (const gpio_num_t pin : {kPinClock, kPinDataOut, kPinSelect}) {
      KeepPinThroughSleep(pin);
    }
    for (const gpio_num_t pin : {kPinDataIn, kPinData1, kPinData2}) {
      KeepPullUpThroughSleep(pin);
    }
  }
  return true;
}

}  // namespace bn::hw
