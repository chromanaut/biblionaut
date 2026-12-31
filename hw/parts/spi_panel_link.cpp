#include "parts/spi_panel_link.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_err.h>
#include <esp_memory_utils.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

#include "core/trace.h"
#include "esp32/loop.h"
#include "hw/busy_watch.h"

namespace bn::hw {

namespace {

constexpr std::uint32_t kTickUs = portTICK_PERIOD_MS * 1000;

// A pin's bit in a mask of pins. The pins are not constants here, so the
// conversion cannot be checked as the code is compiled; a board states only
// pins that exist.
constexpr std::uint64_t PinBit(gpio_num_t pin) noexcept {
  return 1ULL << static_cast<unsigned>(std::to_underlying(pin));
}

// Sleeps for at least `milliseconds`, letting other tasks run meanwhile. A
// delay of n ticks ends at the n-th tick from now, which may be only
// slightly more than n - 1 tick periods away; hence the extra tick.
void SleepAtLeastMs(std::uint32_t milliseconds) noexcept { vTaskDelay((milliseconds / portTICK_PERIOD_MS) + 1); }

}  // namespace

bool SpiPanelLink::Attach() noexcept {
  if (attached_) {
    return true;
  }
  if (device_ == nullptr && !AddDevice(wiring_.clockHz, 0, device_)) {
    return false;
  }
  active_ = device_;

  gpio_set_level(wiring_.select, 1);
  gpio_set_level(wiring_.dataNotCommand, 1);
  gpio_set_level(wiring_.reset, 1);
  gpio_config_t outputs = {};
  outputs.pin_bit_mask = PinBit(wiring_.select) | PinBit(wiring_.dataNotCommand) | PinBit(wiring_.reset);
  outputs.mode = GPIO_MODE_OUTPUT;
  gpio_config(&outputs);
  // These keep the controller as it is, including while the chip sleeps: if its
  // reset line were released, the controller could reset.
  KeepPinThroughSleep(wiring_.select);
  KeepPinThroughSleep(wiring_.dataNotCommand);
  KeepPinThroughSleep(wiring_.reset);

  // The interrupt fires when BUSY leaves its working level: the controller has
  // finished.
  gpio_config_t busy = {};
  busy.pin_bit_mask = PinBit(wiring_.busy);
  busy.mode = GPIO_MODE_INPUT;
  busy.intr_type = working_ == Busy::kHigh ? GPIO_INTR_NEGEDGE : GPIO_INTR_POSEDGE;
  gpio_config(&busy);
  idle_ = xSemaphoreCreateBinaryStatic(&idleStorage_);
  const esp_err_t service = gpio_install_isr_service(0);
  if (idle_ == nullptr || (service != ESP_OK && service != ESP_ERR_INVALID_STATE) ||
      gpio_isr_handler_add(wiring_.busy, &OnBusyEnd, this) != ESP_OK) {
    return false;
  }
  attached_ = true;
  return true;
}

bool SpiPanelLink::AddDevice(int clockHz, std::uint32_t flags, spi_device_handle_t& device) const noexcept {
  spi_device_interface_config_t config = {};
  config.clock_speed_hz = clockHz;
  config.mode = 0;
  // The link sets the select line by hand: it must stay low across the several
  // transfers that make up one run of pixel data.
  config.spics_io_num = -1;
  config.queue_size = 1;
  config.flags = flags;
  return spi_bus_add_device(wiring_.host, &config, &device) == ESP_OK;
}

void SpiPanelLink::Reset(std::uint32_t lowUs, std::uint32_t restMs) const noexcept {
  gpio_set_level(wiring_.reset, 1);
  SleepAtLeastMs(20);
  PulseReset(lowUs);
  SleepAtLeastMs(restMs);
}

void SpiPanelLink::PulseReset(std::uint32_t lowUs) const noexcept {
  gpio_set_level(wiring_.reset, 0);
  // A task cannot sleep for less than a tick.
  if (lowUs < kTickUs) {
    esp_rom_delay_us(lowUs);
  } else {
    SleepAtLeastMs(lowUs / 1000);
  }
  gpio_set_level(wiring_.reset, 1);
}

bool SpiPanelLink::Hold() noexcept { return spi_device_acquire_bus(device_, portMAX_DELAY) == ESP_OK; }

bool SpiPanelLink::HoldToRead(int clockHz) noexcept {
  // Added on the first read, so it does not affect a firmware that never reads.
  if (reader_ == nullptr && !AddDevice(clockHz, SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_3WIRE, reader_)) {
    return false;
  }
  if (spi_device_acquire_bus(reader_, portMAX_DELAY) != ESP_OK) {
    return false;
  }
  active_ = reader_;
  return true;
}

void SpiPanelLink::Release() noexcept {
  spi_device_release_bus(active_);
  active_ = device_;
}

bool SpiPanelLink::SendCommand(std::uint8_t command) noexcept {
  spi_transaction_t transaction = {};
  transaction.flags = SPI_TRANS_USE_TXDATA;
  transaction.length = 8;
  transaction.tx_data[0] = command;
  gpio_set_level(wiring_.dataNotCommand, 0);
  gpio_set_level(wiring_.select, 0);
  const esp_err_t result = spi_device_polling_transmit(active_, &transaction);
  gpio_set_level(wiring_.select, 1);
  return result == ESP_OK;
}

bool SpiPanelLink::SendData(std::span<const std::uint8_t> data) noexcept {
  BeginData();
  const bool sent = Transmit(data);
  EndData();
  return sent;
}

void SpiPanelLink::BeginData() const noexcept {
  gpio_set_level(wiring_.dataNotCommand, 1);
  gpio_set_level(wiring_.select, 0);
}

void SpiPanelLink::EndData() const noexcept { gpio_set_level(wiring_.select, 1); }

// Sends `data`, which may be in the buffer, in as many transactions as it
// needs.
bool SpiPanelLink::Transmit(std::span<const std::uint8_t> data) noexcept {
  while (!data.empty()) {
    spi_transaction_t transaction = {};
    std::size_t count = data.size();
    if (count <= sizeof(transaction.tx_data)) {
      // A few bytes travel inside the transaction itself.
      transaction.flags = SPI_TRANS_USE_TXDATA;
      std::memcpy(transaction.tx_data, data.data(), count);
    } else {
      const bool direct = esp_ptr_dma_capable(data.data()) && (reinterpret_cast<std::uintptr_t>(data.data()) % 4) == 0;
      count = std::min(count, direct ? wiring_.mostTransferBytes : buffer_.size());
      count -= count % 4;  // The leftover bytes go in the next round, inside the transaction.
      if (direct) {
        transaction.tx_buffer = data.data();
      } else {
        std::memcpy(buffer_.data(), data.data(), count);
        transaction.tx_buffer = buffer_.data();
      }
      transaction.flags = SPI_TRANS_DMA_BUFFER_ALIGN_MANUAL;
    }
    transaction.length = count * 8;
    if (spi_device_polling_transmit(active_, &transaction) != ESP_OK) {
      return false;
    }
    data = data.subspan(count);
  }
  return true;
}

bool SpiPanelLink::Receive(std::uint8_t command, std::size_t skip, std::span<std::uint8_t> out) noexcept {
  spi_transaction_t send = {};
  send.flags = SPI_TRANS_USE_TXDATA;
  send.length = 8;
  send.tx_data[0] = command;
  gpio_set_level(wiring_.dataNotCommand, 0);
  gpio_set_level(wiring_.select, 0);
  bool received = spi_device_polling_transmit(active_, &send) == ESP_OK;
  gpio_set_level(wiring_.dataNotCommand, 1);
  for (; received && skip > 0; --skip) {
    spi_transaction_t discard = {};
    discard.flags = SPI_TRANS_USE_RXDATA;
    discard.rxlength = 8;
    received = spi_device_polling_transmit(active_, &discard) == ESP_OK;
  }
  while (received && !out.empty()) {
    spi_transaction_t transaction = {};
    std::size_t count = 0;
    if (out.size() <= sizeof(transaction.rx_data)) {
      // A few bytes arrive inside the transaction itself.
      count = out.size();
      transaction.flags = SPI_TRANS_USE_RXDATA;
      transaction.rxlength = count * 8;
      received = spi_device_polling_transmit(active_, &transaction) == ESP_OK;
      std::memcpy(out.data(), transaction.rx_data, count);
    } else {
      // More bytes come by DMA, through the buffer.
      count = std::min(out.size(), buffer_.size());
      count -= count % 4;
      transaction.rx_buffer = buffer_.data();
      transaction.rxlength = count * 8;
      received = spi_device_polling_transmit(active_, &transaction) == ESP_OK;
      std::memcpy(out.data(), buffer_.data(), count);
    }
    out = out.subspan(count);
  }
  gpio_set_level(wiring_.select, 1);
  return received;
}

BusySpell SpiPanelLink::NewSpell(core::SpanId span, std::uint32_t argument, std::int64_t maxUs) noexcept {
  // A handler that is still reporting the last spell has the semaphore to give.
  // Once the handler has finished, this code discards its signal, so that the
  // signal does not count as this spell's.
  watch_.Clear();
  xSemaphoreTake(idle_, 0);
  return {.span = span,
          .argument = argument,
          .sinceTrace = BN_TRACE_NOW(),
          .sinceUs = esp_timer_get_time(),
          .maxUs = maxUs};
}

bool SpiPanelLink::AwaitSignal(std::int64_t mostUs) noexcept {
  return xSemaphoreTake(idle_, pdMS_TO_TICKS(static_cast<std::uint32_t>(mostUs / 1000)) + 1) == pdTRUE;
}

// Runs in the interrupt handler when the controller has finished.
//
// It takes the end of the spell from the watch in one step, so that only one of
// the two, the handler or the driver, acts on it. If the handler took it, it
// records the spell's span, signals a driver that is waiting for the end, and
// wakes the loop. The loop learns that the controller has finished when its
// wait ends, and only then sends the controller the next step of a refresh or
// any other command. Waking the loop makes it send them at once, not after the
// rest of its pause.
void SpiPanelLink::OnBusyEnd(void* context) noexcept {
  auto* self = static_cast<SpiPanelLink*>(context);
  BusySpell spell;
  if (!self->watch_.TakeEnd(spell)) {
    return;
  }
  BN_TRACE_TOP_SPAN_SINCE(spell.span, spell.sinceTrace, spell.argument);
  BaseType_t higherPriorityTaskWoken = pdFALSE;
  xSemaphoreGiveFromISR(self->idle_, &higherPriorityTaskWoken);
  self->watch_.Reported();
  if (higherPriorityTaskWoken == pdTRUE) {
    portYIELD_FROM_ISR();
  }
  WakeLoopFromIsr();
}

}  // namespace bn::hw
