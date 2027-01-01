#include "xteink/spi_bus.h"

#include <driver/gpio.h>
#include <esp_err.h>
#include <freertos/FreeRTOS.h>

#include <array>
#include <cstdint>
#include <utility>

#include "core/trace.h"
#include "esp32/loop.h"
#include "hw/trace_ids.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinClock = GPIO_NUM_8;
constexpr gpio_num_t kPinDataOut = GPIO_NUM_10;
constexpr gpio_num_t kPinDataIn = GPIO_NUM_7;

// A card's reply to the reset command: "idle, no errors".
constexpr std::uint8_t kSdCardIdle = 0x01;
// The byte read when nothing answers.
constexpr std::uint8_t kNoReply = 0xFF;

// Switches an SD card to SPI mode, in which it ignores the bus unless it is
// selected. Returns the card's reply.
//
// A card starts in its native mode, in which it ignores its select line. It
// would treat pixel data for the panel as commands, and could answer by driving
// the data-out line itself. The reset command, sent with the select line low,
// switches the card to SPI mode until it loses power. The storage code later
// sends the same command when it starts the card.
std::uint8_t ParkSdCard() noexcept {
  // The select line: an output, high (not selected) from the start.
  gpio_set_level(kPinSdCardSelect, 1);
  gpio_config_t select = {};
  select.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinSdCardSelect)};
  select.mode = GPIO_MODE_OUTPUT;
  gpio_config(&select);
  gpio_set_level(kPinSdCardSelect, 1);
  // Without a card, the data-in line would float. The pull-up makes it read as
  // kNoReply.
  gpio_pullup_en(kPinDataIn);

  // A card accepts only a slow clock until it is set up.
  spi_device_interface_config_t config = {};
  config.clock_speed_hz = 400'000;
  config.mode = 0;
  config.spics_io_num = -1;  // This function drives the select line itself.
  config.queue_size = 1;
  spi_device_handle_t card = nullptr;
  if (spi_bus_add_device(kSharedSpiHost, &config, &card) != ESP_OK) {
    return kNoReply;
  }
  spi_device_acquire_bus(card, portMAX_DELAY);

  const auto exchange = [card](std::uint8_t out) noexcept -> std::uint8_t {
    spi_transaction_t transaction = {};
    transaction.flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA;
    transaction.length = 8;
    transaction.tx_data[0] = out;
    if (spi_device_polling_transmit(card, &transaction) != ESP_OK) {
      return kNoReply;
    }
    return transaction.rx_data[0];
  };

  std::uint8_t reply = kNoReply;
  for (int attempt = 0; attempt < 3 && reply != kSdCardIdle; ++attempt) {
    // A card needs clock pulses before its first command, while it is not
    // selected.
    for (int i = 0; i < 10; ++i) {
      exchange(0xFF);
    }
    gpio_set_level(kPinSdCardSelect, 0);
    // The reset command (number 0), no argument, and its fixed checksum.
    constexpr std::array<std::uint8_t, 6> kResetCommand = {0x40, 0x00, 0x00, 0x00, 0x00, 0x95};
    for (const std::uint8_t byte : kResetCommand) {
      exchange(byte);
    }
    // The reply comes within a few bytes. Its top bit is clear.
    reply = kNoReply;
    for (int i = 0; i < 8 && (reply & 0x80U) != 0; ++i) {
      reply = exchange(0xFF);
    }
    gpio_set_level(kPinSdCardSelect, 1);
    exchange(0xFF);  // More clock pulses, so that the card releases the data-in line.
  }

  spi_device_release_bus(card);
  spi_bus_remove_device(card);
  return reply;
}

}  // namespace

bool StartSharedSpiBus() noexcept {
  // Called from one task, at start-up.
  static bool attempted = false;
  static bool ready = false;
  if (attempted) {
    return ready;
  }
  attempted = true;

  spi_bus_config_t bus = {};
  bus.mosi_io_num = kPinDataOut;
  bus.miso_io_num = kPinDataIn;
  bus.sclk_io_num = kPinClock;
  bus.quadwp_io_num = -1;
  bus.quadhd_io_num = -1;
  bus.max_transfer_sz = static_cast<int>(kSpiMaxTransferBytes);
  if (spi_bus_initialize(kSharedSpiHost, &bus, SPI_DMA_CH_AUTO) != ESP_OK) {
    return false;
  }

  const std::uint8_t reply = ParkSdCard();
  BN_TRACE_INSTANT(kInstantSdCardParked, reply);
  // The card and the panel still read these lines while the chip sleeps
  // lightly, so none of them may float.
  KeepPinThroughSleep(kPinClock);
  KeepPinThroughSleep(kPinDataOut);
  KeepPinThroughSleep(kPinSdCardSelect);
  ready = true;
  return true;
}

}  // namespace bn::hw
