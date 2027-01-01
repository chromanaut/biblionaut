#pragma once

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <freertos/FreeRTOS.h>  // IWYU pragma: keep (FreeRTOS requires it before its other headers.)
#include <freertos/semphr.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/trace.h"
#include "hw/busy_watch.h"

// The link to the controller of an e-ink panel. It owns an SPI device, which
// carries commands and data to the controller. It also owns the controller's
// select, data-or-command, reset, and BUSY lines. The interrupt of BUSY reports
// when the controller finishes a piece of work. Each controller's driver
// (parts/ssd1677.h, parts/uc82xx.h) has a link, and adds the commands and the
// waveforms.
//
// A transfer allocates no heap memory. DMA needs memory that it can reach, an
// aligned address, and a length of whole words. For other data, the SPI driver
// would allocate a buffer, so the link first copies such data into the buffer
// that the controller's driver provides. If the last bytes do not fill a word,
// the link sends them inside a transaction.

namespace bn::hw {

// The wiring of a panel's controller on a board.
struct SpiPanelWiring {
  // The SPI bus. The board sets up the bus, and keeps the bus's lines at their
  // levels during light sleep. The link adds its device to the bus.
  spi_host_device_t host = SPI2_HOST;
  gpio_num_t select = GPIO_NUM_NC;
  gpio_num_t dataNotCommand = GPIO_NUM_NC;
  gpio_num_t reset = GPIO_NUM_NC;
  gpio_num_t busy = GPIO_NUM_NC;
  // The clock rate at which the link sends.
  int clockHz = 0;
  // The most bytes that one transfer on the bus carries (the bus's
  // max_transfer_sz).
  std::size_t mostTransferBytes = 0;
};

// Not for use from two tasks at once. The interrupt handler of BUSY shares only
// the watch and the semaphore with the task (hw/busy_watch.h).
class SpiPanelLink {
 public:
  // The level of BUSY while the controller works, which depends on the kind of
  // controller.
  enum class Busy : std::uint8_t { kLow = 0, kHigh = 1 };

  // `wiring` and `buffer` must outlive the link. DMA must be able to reach the
  // buffer, and the buffer's address and length must be multiples of four.
  constexpr SpiPanelLink(const SpiPanelWiring& wiring, Busy working, std::span<std::uint8_t> buffer) noexcept
      : wiring_(wiring), working_(working), buffer_(buffer) {}

  SpiPanelLink(const SpiPanelLink&) = delete;
  SpiPanelLink& operator=(const SpiPanelLink&) = delete;
  ~SpiPanelLink() = default;

  // Adds the link's device to the bus, which the board must have set up, and
  // sets up the controller's pins and the interrupt. After a success, later
  // calls only return true. After a failure, the next call tries again.
  [[nodiscard]] bool Attach() noexcept;

  // ---- The reset line ----

  // Resets the controller: releases the line for at least 20 ms, holds it low
  // for `lowUs`, and then waits for at least `restMs`. Other tasks run during
  // the waits that last a tick or longer.
  void Reset(std::uint32_t lowUs, std::uint32_t restMs) const noexcept;
  // Sends only the pulse of `lowUs`. Other tasks cannot run during a pulse that
  // is shorter than a tick.
  void PulseReset(std::uint32_t lowUs) const noexcept;

  // ---- Sending and reading ----

  // Acquires the bus for the panel until Release(). The functions below that
  // send and receive need it. If the card shares the bus, this keeps the card's
  // transfers out of a sequence of commands. Otherwise, it saves the SPI driver
  // from acquiring the bus for each transfer.
  [[nodiscard]] bool Hold() noexcept;
  // Acquires the bus for reading, at `clockHz`. The controller answers on the
  // wire that carries data to it, in one direction at a time, and sends more
  // slowly than it receives. Until Release(), the link also sends commands at
  // this rate.
  [[nodiscard]] bool HoldToRead(int clockHz) noexcept;
  void Release() noexcept;

  // Sends a command and its parameter bytes.
  template <typename... Parameters>
  [[nodiscard]] bool Command(std::uint8_t command, Parameters... parameters) noexcept {
    if (!SendCommand(command)) {
      return false;
    }
    if constexpr (sizeof...(Parameters) > 0) {
      const std::array<std::uint8_t, sizeof...(Parameters)> bytes{parameters...};
      return SendData(bytes);
    }
    return true;
  }
  [[nodiscard]] bool SendCommand(std::uint8_t command) noexcept;

  // Sends `data` as one run, with the select line low throughout. DMA reads the
  // data in place if it can, and otherwise through the buffer.
  [[nodiscard]] bool SendData(std::span<const std::uint8_t> data) noexcept;
  // Sends `count` bytes as one run that the caller generates in the buffer, in
  // pieces: `fill(at, piece)` writes the bytes from `at` on. A piece is `most`
  // bytes, or fewer at the end. `most` must not exceed the buffer's size.
  template <typename Fill>
  [[nodiscard]] bool SendRun(std::size_t count, std::size_t most, Fill fill) noexcept {
    BeginData();
    bool sent = true;
    for (std::size_t at = 0; sent && at < count;) {
      const std::span<std::uint8_t> piece = buffer_.first(std::min(count - at, most));
      fill(at, piece);
      sent = Transmit(piece);
      at += piece.size();
    }
    EndData();
    return sent;
  }

  // Sends `command` and reads the controller's answer: skips `skip` meaningless
  // bytes, and then fills `out`. The select line stays low from the command to
  // the last byte, as the controller requires to send the answer. The caller
  // must hold the bus with HoldToRead().
  [[nodiscard]] bool Receive(std::uint8_t command, std::size_t skip, std::span<std::uint8_t> out) noexcept;

  // ---- BUSY ----

  // Returns whether BUSY shows that the controller is working now.
  bool Working() const noexcept { return gpio_get_level(wiring_.busy) == static_cast<int>(working_); }

  // Returns a BUSY period that begins now, for Watch().Expect(). The interrupt
  // handler records `span`, with `argument`, from now until BUSY shows the end.
  // After `maxUs`, the watch stops waiting for the end. Call this just before
  // the command that begins the period. It discards the signal of the previous
  // period, so that AwaitSignal() cannot mistake it for this period's.
  BusySpell NewSpell(core::SpanId span, std::uint32_t argument, std::int64_t maxUs) noexcept;
  BusyWatch& Watch() noexcept { return watch_; }
  const BusyWatch& Watch() const noexcept { return watch_; }
  // Waits for `mostUs`, to within a tick, until the interrupt signals the end of
  // a BUSY period. Returns false if it did not.
  bool AwaitSignal(std::int64_t mostUs) noexcept;

 private:
  bool AddDevice(int clockHz, std::uint32_t flags, spi_device_handle_t& device) const noexcept;
  void BeginData() const noexcept;
  void EndData() const noexcept;
  bool Transmit(std::span<const std::uint8_t> data) noexcept;
  static void OnBusyEnd(void* context) noexcept;

  const SpiPanelWiring& wiring_;
  Busy working_;
  bool attached_ = false;
  std::span<std::uint8_t> buffer_;

  spi_device_handle_t device_ = nullptr;
  spi_device_handle_t reader_ = nullptr;  // The same wires, for reading (HoldToRead()).
  spi_device_handle_t active_ = nullptr;  // device_, or reader_ while it holds the bus.

  // Shared with the interrupt handler, which may run on a different core from
  // the task. The watch records whether the task or the handler owns the end of
  // a BUSY period (hw/busy_watch.h).
  BusyWatch watch_;
  SemaphoreHandle_t idle_ = nullptr;  // The handler gives it at the end of a BUSY period.
  StaticSemaphore_t idleStorage_ = {};
};

}  // namespace bn::hw
