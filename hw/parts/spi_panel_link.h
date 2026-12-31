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

// The link to the controller of an e-ink panel: the SPI bus that carries
// commands and data to it, its select, data-or-command and reset lines, and
// its BUSY line, whose interrupt reports the end of each spell of work. The
// drivers of the controllers (parts/ssd1677.h, parts/uc82xx.h) each have one,
// and add the commands and the waveforms.
//
// The link allocates nothing from the heap, and neither does the SPI driver
// for the transfers that it makes. DMA needs memory that it can reach, at an
// aligned address and a length of whole words. For any other data the SPI
// driver would allocate a buffer of its own, so the link copies such data
// through the buffer that its driver gives it, and sends the last bytes that
// make no whole word inside a transaction.

namespace bn::hw {

// How a board wires its panel's controller.
struct SpiPanelWiring {
  // The SPI bus. The board sets it up, and keeps the bus's own lines through
  // light sleep; the link adds itself to it.
  spi_host_device_t host = SPI2_HOST;
  gpio_num_t select = GPIO_NUM_NC;
  gpio_num_t dataNotCommand = GPIO_NUM_NC;
  gpio_num_t reset = GPIO_NUM_NC;
  gpio_num_t busy = GPIO_NUM_NC;
  // The rate at which the link sends.
  int clockHz = 0;
  // The most that one transfer on the bus carries (the bus's
  // max_transfer_sz).
  std::size_t mostTransferBytes = 0;
};

// Not for use from two tasks at once; the interrupt handler of BUSY shares only
// the watch and the semaphore with the task (hw/busy_watch.h).
class SpiPanelLink {
 public:
  // The level of BUSY while the controller works, which differs between kinds
  // of controller.
  enum class Busy : std::uint8_t { kLow = 0, kHigh = 1 };

  // `wiring` and `buffer` must outlive the link. The buffer is in memory that
  // DMA can reach, at an address and with a length that are multiples of four.
  constexpr SpiPanelLink(const SpiPanelWiring& wiring, Busy working, std::span<std::uint8_t> buffer) noexcept
      : wiring_(wiring), working_(working), buffer_(buffer) {}

  SpiPanelLink(const SpiPanelLink&) = delete;
  SpiPanelLink& operator=(const SpiPanelLink&) = delete;
  ~SpiPanelLink() = default;

  // Adds the link to the bus, which must be set up, and sets up the
  // controller's pins and the interrupt. Does so once: after it has succeeded,
  // it returns true at once. After a failure, the next call tries again.
  [[nodiscard]] bool Attach() noexcept;

  // ---- The reset line ----

  // Resets the controller: releases the line for at least 20 ms, holds it low
  // for `lowUs`, and then leaves the controller alone for at least `restMs`.
  // Other tasks run meanwhile.
  void Reset(std::uint32_t lowUs, std::uint32_t restMs) const noexcept;
  // The pulse of `lowUs` alone. One shorter than a tick keeps other tasks from
  // running.
  void PulseReset(std::uint32_t lowUs) const noexcept;

  // ---- Sending and reading ----

  // Keeps the bus for the panel until Release(). A sequence of commands that
  // belongs together needs it where the card shares the bus; elsewhere it saves
  // the SPI driver from taking the bus for each transfer. Everything below
  // needs the bus held.
  [[nodiscard]] bool Hold() noexcept;
  // The same for reading back, at `clockHz`: the controller answers on the wire
  // that carries data to it, one direction at a time, and more slowly than it
  // receives. Commands go at that rate too until Release().
  [[nodiscard]] bool HoldToRead(int clockHz) noexcept;
  void Release() noexcept;

  // A command and its parameter bytes.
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

  // Sends `data` as one run, with the select line low throughout: in place
  // where DMA can read it, and through the buffer elsewhere.
  [[nodiscard]] bool SendData(std::span<const std::uint8_t> data) noexcept;
  // Sends `count` bytes as one run that the caller makes in the buffer, piece
  // by piece: `fill(at, piece)` makes the bytes from `at` on. A piece is
  // `most` bytes, or fewer at the end; `most` is at most the buffer's size.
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

  // Sends `command` and reads the controller's answer: `skip` meaningless
  // bytes, then enough bytes to fill `out`. The select line stays low from the
  // command to the last byte, which signals the controller to send the answer.
  // HoldToRead() must hold the bus.
  [[nodiscard]] bool Receive(std::uint8_t command, std::size_t skip, std::span<std::uint8_t> out) noexcept;

  // ---- BUSY ----

  // Whether BUSY shows the controller at work now.
  bool Working() const noexcept { return gpio_get_level(wiring_.busy) == static_cast<int>(working_); }

  // A spell that begins now, for Watch().Expect(). The interrupt records
  // `span`, with `argument`, from now until BUSY shows the spell's end, and the
  // watch gives up on it after `maxUs`. Call this just before the command that
  // begins the spell: it discards the signal of the last spell, so that
  // AwaitSignal() does not take it for this one's.
  BusySpell NewSpell(core::SpanId span, std::uint32_t argument, std::int64_t maxUs) noexcept;
  BusyWatch& Watch() noexcept { return watch_; }
  const BusyWatch& Watch() const noexcept { return watch_; }
  // Waits for the interrupt to signal the end of a spell, for at most
  // `mostUs`. Returns false if it did not.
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
  spi_device_handle_t reader_ = nullptr;  // The same wires, for reading back (HoldToRead()).
  spi_device_handle_t active_ = nullptr;  // The one of the two that holds the bus.

  // Shared with the interrupt handler, which may run on a different core from
  // the task: which side owns a spell of BUSY, and what the spell is
  // (hw/busy_watch.h).
  BusyWatch watch_;
  SemaphoreHandle_t idle_ = nullptr;  // Given by the interrupt at the end of a spell.
  StaticSemaphore_t idleStorage_ = {};
};

}  // namespace bn::hw
