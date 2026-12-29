#include "parts/uc82xx.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

#include "core/trace.h"
#include "esp32/busy_end.h"
#include "esp32/loop.h"
#include "hw/busy_watch.h"
#include "hw/plane_controller.h"
#include "hw/trace_ids.h"

namespace bn::hw {

namespace {

// The controller's commands that only this file sends.
constexpr std::uint8_t kDeepSleep = 0x07;
constexpr std::uint8_t kWriteOldPlane = 0x10;
constexpr std::uint8_t kRefresh = 0x12;
constexpr std::uint8_t kWriteNewPlane = 0x13;
constexpr std::uint8_t kFirstTable = 0x20;  // The common electrode's; the four for the pixels follow it.
constexpr std::uint8_t kVcomDataInterval = 0x50;
constexpr std::uint8_t kPartialWindow = 0x90;
constexpr std::uint8_t kPartialIn = 0x91;
constexpr std::uint8_t kPartialOut = 0x92;

// The check byte that must accompany deep sleep, so that the controller does
// not enter it by accident.
constexpr std::uint8_t kDeepSleepCheck = 0xA5;

// Eight white pixels.
constexpr std::uint8_t kAllWhite = 0xFF;

// If the panel has not reported the end of a refresh after this long, it
// never will.
constexpr std::int64_t kMaxRefreshUs = std::int64_t{kLongestBusyUs};

constexpr std::uint32_t kTickUs = portTICK_PERIOD_MS * 1000;

constexpr std::uint64_t Bit(gpio_num_t pin) noexcept { return 1ULL << static_cast<unsigned>(std::to_underlying(pin)); }

// Sleeps for at least `milliseconds`, letting other tasks run meanwhile. A
// delay of n ticks ends at the n-th tick from now, which may be only slightly
// more than n - 1 tick periods away; hence the extra tick.
void SleepAtLeastMs(std::uint32_t milliseconds) noexcept { vTaskDelay((milliseconds / portTICK_PERIOD_MS) + 1); }

}  // namespace

bool Uc82xx::StartPanel() noexcept {
  const std::uint32_t began = BN_TRACE_NOW();
  std::uint32_t busyCycles = 0;
  failed_ = false;
  started_ = SetUp(busyCycles);
  // The count is 1 if the controller became ready after its reset: its set-up
  // has no other step that keeps it busy.
  BN_TRACE_TOP_SPAN_SINCE(kSpanPanelStart, began, busyCycles);
  return started_;
}

bool Uc82xx::WriteRows(DisplayPlane plane, std::uint16_t firstRow, std::span<const std::uint8_t> rows) noexcept {
  const std::size_t rowBytes = panel_.size.RowBytes();
  // The controller accepts nothing while it is busy: anything sent then is
  // lost silently.
  if (!started_ || Busy() || rows.empty() || rows.size() % rowBytes != 0 ||
      firstRow + (rows.size() / rowBytes) > panel_.size.height) {
    return false;
  }
  BN_TRACE_SCOPE_ARG(kSpanPanelWrite, static_cast<std::uint32_t>(rows.size()));
  return Write(plane,
               {.firstRow = firstRow,
                .rows = static_cast<std::uint16_t>(rows.size() / rowBytes),
                .firstByte = 0,
                .bytes = static_cast<std::uint16_t>(rowBytes)},
               rows);
}

bool Uc82xx::WriteWindow(DisplayPlane plane, DisplayWindow window, std::span<const std::uint8_t> data) noexcept {
  if (!started_ || Busy() || !window.Fits(panel_.size, data.size())) {
    return false;
  }
  BN_TRACE_SCOPE_ARG(kSpanPanelWindow, static_cast<std::uint32_t>(data.size()));
  return Write(plane, window, data);
}

bool Uc82xx::Busy() noexcept {
  // The handler is reporting an end, or an end is still expected and not
  // overdue.
  if (watch_.Pending(esp_timer_get_time())) {
    return true;
  }
  if (BusyLow()) {
    return true;
  }
  // The last spell is over: send the chain's next step, if there is one.
  NoteSpellOver();
  if (next_ >= length_) {
    return false;
  }
  failed_ = !SendNextStep();
  return !failed_;
}

bool Uc82xx::PowerOff() noexcept {
  if (!started_ || Busy()) {
    return false;
  }
  if (!voltagesOn_) {
    return true;
  }
  ClearChain();
  Add({.command = kPowerOff, .bank = nullptr, .span = kSpanPanelPowerOff, .argument = 0});
  return SendNextStep();
}

bool Uc82xx::Sleep() noexcept {
  if (Busy()) {
    return false;
  }
  if (!started_) {
    return true;
  }
  if (!HoldBus()) {
    return false;
  }
  // Deep sleep leaves the picture on the panel. Only a reset wakes the
  // controller. A controller that did not get the command is awake and still
  // set up, so Stop() can reset it.
  const bool asleep = (!voltagesOn_ || SwitchOffForSleep()) && Command(kDeepSleep, kDeepSleepCheck);
  ReleaseBus();
  if (asleep) {
    Forget();
  }
  return asleep;
}

void Uc82xx::Stop() noexcept {
  // Only a controller that Start() has set up: on another board these pins
  // may reach something else, and a pulse would wake a controller that is
  // asleep.
  if (!started_) {
    return;
  }
  StopExpecting();
  BeforeReset();
  PulseReset();
  Forget();
}

bool Uc82xx::StartChain(std::span<const Refresh> refreshes, AfterRefresh after) noexcept {
  if (!started_ || Busy()) {
    return false;
  }
  if (panel_.beforeRefresh != nullptr) {
    panel_.beforeRefresh();
  }
  const bool powerOff = after == AfterRefresh::kPowerOff;
  ClearChain();
  if (!voltagesOn_) {
    Add({.command = kPowerOn, .bank = nullptr, .span = kSpanPanelPowerOn, .argument = 0});
  }
  for (std::size_t i = 0; i < refreshes.size(); ++i) {
    const bool last = i + 1 == refreshes.size();
    Add({.command = kRefresh,
         .bank = refreshes[i].bank,
         .span = refreshes[i].span,
         .argument = last && powerOff ? 1U : 0U});
  }
  if (powerOff) {
    Add({.command = kPowerOff, .bank = nullptr, .span = kSpanPanelPowerOff, .argument = 0});
  }
  return SendNextStep();
}

bool Uc82xx::BeginSpell(std::uint8_t command, core::SpanId span, std::uint32_t argument, std::int64_t maxUs) noexcept {
  // A handler that is still reporting the last spell has the semaphore to
  // give. Once the handler has finished, this code discards its signal, so
  // that the signal does not count as this spell's.
  watch_.Clear();
  xSemaphoreTake(idle_, 0);
  return SendAndWatch(command, {.span = span,
                                .argument = argument,
                                .sinceTrace = BN_TRACE_NOW(),
                                .sinceUs = esp_timer_get_time(),
                                .maxUs = maxUs});
}

bool Uc82xx::AwaitSignal(std::int64_t mostUs) noexcept {
  return xSemaphoreTake(idle_, pdMS_TO_TICKS(mostUs / 1000) + 1) == pdTRUE;
}

bool Uc82xx::AwaitBusyHigh(std::int64_t maxUs) const noexcept {
  const std::int64_t from = esp_timer_get_time();
  while (BusyLow()) {
    const std::int64_t waited = esp_timer_get_time() - from;
    if (waited > maxUs) {
      return false;
    }
    if (waited < 1000) {
      esp_rom_delay_us(10);
    } else {
      vTaskDelay(1);
    }
  }
  return true;
}

void Uc82xx::NoteSpellOver() noexcept {
  if (switchingOff_) {
    switchingOff_ = false;
    voltagesOn_ = false;
  }
}

bool Uc82xx::FillWhite(DisplayPlane plane, std::uint16_t rows) noexcept {
  return SendCommand(plane == DisplayPlane::kOld ? kWriteOldPlane : kWriteNewPlane) &&
         SendRun(panel_.size.RowBytes() * rows, kBufferBytes,
                 [](std::size_t /*at*/, std::span<std::uint8_t> piece) noexcept {
                   std::fill(piece.begin(), piece.end(), kAllWhite);
                 });
}

// Adds the driver to the bus and sets up the panel's pins, once.
bool Uc82xx::Attach() noexcept {
  if (attached_) {
    return true;
  }
  if (!StartBus()) {
    return false;
  }
  if (device_ == nullptr) {
    spi_device_interface_config_t config = {};
    config.clock_speed_hz = panel_.clockHz;
    config.mode = 0;
    // The driver sets the select line by hand: it must stay low across the
    // several transfers that make up one run of pixel data.
    config.spics_io_num = -1;
    config.queue_size = 1;
    if (spi_bus_add_device(panel_.host, &config, &device_) != ESP_OK) {
      return false;
    }
  }

  gpio_set_level(panel_.select, 1);
  gpio_set_level(panel_.dataNotCommand, 1);
  gpio_set_level(panel_.reset, 1);
  gpio_config_t outputs = {};
  outputs.pin_bit_mask = Bit(panel_.select) | Bit(panel_.dataNotCommand) | Bit(panel_.reset);
  outputs.mode = GPIO_MODE_OUTPUT;
  gpio_config(&outputs);
  for (const gpio_num_t pin : panel_.keptThroughSleep) {
    KeepPinThroughSleep(pin);
  }

  // The interrupt fires when BUSY rises: the controller has finished.
  gpio_config_t busy = {};
  busy.pin_bit_mask = Bit(panel_.busy);
  busy.mode = GPIO_MODE_INPUT;
  busy.intr_type = GPIO_INTR_POSEDGE;
  gpio_config(&busy);
  idle_ = xSemaphoreCreateBinaryStatic(&idleStorage_);
  const esp_err_t service = gpio_install_isr_service(0);
  if (idle_ == nullptr || (service != ESP_OK && service != ESP_ERR_INVALID_STATE) ||
      gpio_isr_handler_add(panel_.busy, &OnBusyRose, this) != ESP_OK) {
    return false;
  }
  attached_ = true;
  return true;
}

// Resets the controller and configures it for this panel, leaving both planes
// white. `busyCycles` counts the steps that the panel was observed to
// perform.
bool Uc82xx::SetUp(std::uint32_t& busyCycles) noexcept {
  if (!Attach()) {
    return false;
  }
  // Pulse the reset line. The pulse wakes the controller from deep sleep and
  // stops whatever it was doing: the panel may be in the middle of a refresh
  // that began before this processor last restarted.
  StopExpecting();
  BeforeReset();
  Forget();
  gpio_set_level(panel_.reset, 1);
  SleepAtLeastMs(20);
  PulseReset();
  SleepAtLeastMs(panel_.afterResetMs);
  if (!AwaitBusyHigh(kMaxSettleUs)) {
    return false;
  }
  busyCycles += 1;

  if (!HoldBus()) {
    return false;
  }
  const bool sent = SendSetUp();
  ReleaseBus();
  return sent;
}

void Uc82xx::PulseReset() const noexcept {
  gpio_set_level(panel_.reset, 0);
  // A task cannot sleep for less than a tick.
  if (panel_.resetUs < kTickUs) {
    esp_rom_delay_us(panel_.resetUs);
  } else {
    SleepAtLeastMs(panel_.resetUs / 1000);
  }
  gpio_set_level(panel_.reset, 1);
}

// Records that the controller is asleep or has been reset.
void Uc82xx::Forget() noexcept {
  ClearChain();
  started_ = false;
  voltagesOn_ = false;
  switchingOff_ = false;
}

void Uc82xx::ClearChain() noexcept {
  length_ = 0;
  next_ = 0;
}

void Uc82xx::Add(const Step& step) noexcept {
  if (length_ < chain_.size()) {
    chain_[length_++] = step;
  }
}

// Sends the chain's next step, while the controller is at rest. If the step
// could not be sent, abandons the rest of the chain.
bool Uc82xx::SendNextStep() noexcept {
  if (next_ >= length_) {
    return false;
  }
  const Step step = chain_[next_++];
  if (!HoldBus()) {
    ClearChain();
    return false;
  }
  const bool sent =
      (step.bank == nullptr || SendBank(*step.bank)) &&
      BeginSpell(step.command, step.span, step.argument, step.command == kRefresh ? kMaxRefreshUs : kMaxPowerUs);
  ReleaseBus();
  if (!sent) {
    ClearChain();
    return false;
  }
  voltagesOn_ = voltagesOn_ || step.command == kPowerOn;
  switchingOff_ = step.command == kPowerOff;
  return true;
}

// Sends a refresh's waveform. The bus must be held.
bool Uc82xx::SendBank(const Uc82xxBank& bank) noexcept {
  if (!SendCommand(kVcomDataInterval) || !SendData(bank.interval)) {
    return false;
  }
  std::uint8_t command = kFirstTable;
  for (const std::span<const std::uint8_t> table :
       {bank.common, bank.whiteToWhite, bank.blackToWhite, bank.whiteToBlack, bank.blackToBlack}) {
    if (!SendCommand(command++) || !SendData(table)) {
      return false;
    }
  }
  return true;
}

// Keeps the bus for the panel until ReleaseBus(). On an X3 the card shares
// it. On a bus of the panel's own, this saves the SPI driver from taking it
// for each transfer.
bool Uc82xx::HoldBus() noexcept { return spi_device_acquire_bus(device_, portMAX_DELAY) == ESP_OK; }
void Uc82xx::ReleaseBus() noexcept { spi_device_release_bus(device_); }

bool Uc82xx::Write(DisplayPlane plane, DisplayWindow window, std::span<const std::uint8_t> data) noexcept {
  if (!HoldBus()) {
    return false;
  }
  const bool sent = SendWindow(plane, window, data);
  ReleaseBus();
  // No work that a write began may cause the controller to reject the next
  // write (see uc82xx.h).
  return sent && AwaitBusyHigh(kMaxSettleUs);
}

// Writes `data`, the window's rows in order, into a plane, through the
// controller's partial window. The bus must be held.
bool Uc82xx::SendWindow(DisplayPlane plane, DisplayWindow window, std::span<const std::uint8_t> data) noexcept {
  // The rows are reversed (see uc82xx.h): the window's last row is the
  // controller's first, and is sent first.
  const auto lastRow = static_cast<std::uint16_t>(window.firstRow + window.rows - 1);
  const auto firstGate = static_cast<std::uint16_t>(panel_.size.height - 1 - lastRow);
  const auto lastGate = static_cast<std::uint16_t>(panel_.size.height - 1 - window.firstRow);
  const auto firstColumn = static_cast<std::uint16_t>(window.firstByte * 8);
  const auto lastColumn = static_cast<std::uint16_t>(((window.firstByte + window.bytes) * 8) - 1);
  // The window's last byte, as the OpenX4 community SDK and FreeInk send it.
  // It affects a refresh made inside the window, which this driver never
  // makes: the driver leaves the window before any refresh.
  constexpr std::uint8_t kWindowScan = 0x01;
  // No "data stop" after the data (see uc82xx.h).
  const bool sent =
      Command(kPartialIn) &&
      Command(kPartialWindow, HighByte(firstColumn), LowByte(firstColumn), HighByte(lastColumn), LowByte(lastColumn),
              HighByte(firstGate), LowByte(firstGate), HighByte(lastGate), LowByte(lastGate), kWindowScan) &&
      SendCommand(plane == DisplayPlane::kOld ? kWriteOldPlane : kWriteNewPlane) &&
      SendRowsReversed(data, window.bytes);
  // Leave the window whatever happened, so that the next refresh covers the
  // whole panel.
  const bool out = Command(kPartialOut);
  return sent && out;
}

bool Uc82xx::SendCommand(std::uint8_t command) noexcept {
  spi_transaction_t transaction = {};
  transaction.flags = SPI_TRANS_USE_TXDATA;
  transaction.length = 8;
  transaction.tx_data[0] = command;
  gpio_set_level(panel_.dataNotCommand, 0);
  gpio_set_level(panel_.select, 0);
  const esp_err_t result = spi_device_polling_transmit(device_, &transaction);
  gpio_set_level(panel_.select, 1);
  return result == ESP_OK;
}

// Sends a command's parameters or a table, as data.
bool Uc82xx::SendData(std::span<const std::uint8_t> data) noexcept {
  return SendRun(data.size(), kBufferBytes, [data](std::size_t at, std::span<std::uint8_t> piece) noexcept {
    std::memcpy(piece.data(), data.data() + at, piece.size());
  });
}

// Sends `data`, rows of `rowBytes` bytes each, as data, the last row first.
bool Uc82xx::SendRowsReversed(std::span<const std::uint8_t> data, std::size_t rowBytes) noexcept {
  const std::size_t wholeRows = kBufferBytes - (kBufferBytes % rowBytes);
  return SendRun(data.size(), wholeRows, [data, rowBytes](std::size_t at, std::span<std::uint8_t> piece) noexcept {
    for (std::size_t done = 0; done < piece.size(); done += rowBytes) {
      std::memcpy(piece.data() + done, data.data() + (data.size() - at - done - rowBytes), rowBytes);
    }
  });
}

// Sends `count` bytes as one run of data, with the select line low
// throughout. The run goes through the buffer, which DMA can reach: a
// picture's rows in PSRAM cannot be sent without one, and the SPI driver
// would copy a table in flash into memory allocated from the heap. `fill`
// makes each piece of the run there, at most `most` bytes from the byte at
// `at` of the run.
template <typename Fill>
bool Uc82xx::SendRun(std::size_t count, std::size_t most, Fill fill) noexcept {
  gpio_set_level(panel_.dataNotCommand, 1);
  gpio_set_level(panel_.select, 0);
  bool sent = true;
  for (std::size_t at = 0; sent && at < count;) {
    const std::size_t piece = std::min(count - at, most);
    fill(at, std::span(buffer_).first(piece));
    sent = Transmit(piece);
    at += piece;
  }
  gpio_set_level(panel_.select, 1);
  return sent;
}

// Sends the buffer's first `count` bytes: the whole words by DMA, and any
// remaining bytes in a separate transaction. For a length that is not whole
// words, the SPI driver would allocate a buffer of its own from the heap.
bool Uc82xx::Transmit(std::size_t count) noexcept {
  const std::size_t whole = count - (count % 4);
  if (whole > 0) {
    spi_transaction_t transaction = {};
    transaction.flags = SPI_TRANS_DMA_BUFFER_ALIGN_MANUAL;
    transaction.tx_buffer = buffer_.data();
    transaction.length = whole * 8;
    if (spi_device_polling_transmit(device_, &transaction) != ESP_OK) {
      return false;
    }
  }
  if (whole < count) {
    spi_transaction_t transaction = {};
    transaction.flags = SPI_TRANS_USE_TXDATA;
    std::memcpy(transaction.tx_data, buffer_.data() + whole, count - whole);
    transaction.length = (count - whole) * 8;
    if (spi_device_polling_transmit(device_, &transaction) != ESP_OK) {
      return false;
    }
  }
  return true;
}

// Runs in the interrupt handler when the controller has finished
// (esp32/busy_end.h).
void Uc82xx::OnBusyRose(void* context) noexcept {
  auto* self = static_cast<Uc82xx*>(context);
  ReportBusyEndFromIsr(self->watch_, self->idle_);
}

}  // namespace bn::hw
