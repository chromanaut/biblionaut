#include "esp32/card_bus.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>

#include <array>

#include "esp32/loop.h"
#include "metalio4plus/board.h"

// The E-Ink 4 Plus's card is wired for the S31's SDMMC host, with four data
// lines. These pins are ordinary GPIOs unless ESP-IDF's SDMMC driver assigns
// them to that host. This firmware does not use the host, and drives the card
// in SPI mode, as on every board (esp32/sd_storage.cpp). SPI mode does not use
// D1 and D2.
//
// The maker's firmware enables the chip's pull-ups on all six lines, so the
// board may have none. This code enables them on the lines that nothing drives:
// D0, which the card drives only while it is selected, and D1 and D2, which
// should not float at the card. D3 needs none, because the storage code always
// drives it.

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
  // On another board, these pins serve other purposes.
  if (!kMetalio4PlusBoard.Found()) {
    return false;
  }
  const bool first = !cardBus.Ready();
  if (first) {
    // This firmware and the maker's hold the card's lines low while the board
    // sleeps, and on the S31 a hold outlasts a restart of the processor.
    for (const gpio_num_t pin : kCardPins) {
      gpio_hold_dis(pin);
    }
    // gpio_reset_pin() enables the pull-up, and leaves the pin neither driven
    // nor read.
    gpio_reset_pin(kPinData1);
    gpio_reset_pin(kPinData2);
  }
  if (!cardBus.Start(bus)) {
    return false;
  }
  if (first) {
    gpio_pullup_en(kPinDataIn);
    // The lines that the processor does not drive must not float in light
    // sleep.
    for (const gpio_num_t pin : {kPinDataIn, kPinData1, kPinData2}) {
      KeepPullUpThroughSleep(pin);
    }
  }
  return true;
}

}  // namespace bn::hw
