#pragma once

#include <driver/i2c_master.h>

#include <array>
#include <cstddef>
#include <cstdint>

#include "esp32/mutex.h"

// TI's TCA9555, an expander of sixteen lines on I2C, which both Metalio
// boards have.
//
// Its registers come in pairs, port 0 then port 1: the inputs, the outputs,
// the inputs' polarity, and the configuration (a bit set makes the line an
// input). A read continues into the next register only within a pair. The
// expander pulls a line that is an input up, and it keeps its registers while
// the processor restarts, so a firmware finds its lines as the firmware that
// ran before left them.
//
// A change to some of a port's lines reads the port and writes it back. Hold
// a Lock from the read to the write, so that two tasks cannot overwrite each
// other's changes. Reading the inputs or all the registers needs no Lock,
// because ESP-IDF's driver locks the bus for each transfer. Hold a Lock for
// only a few transfers, and never in an interrupt handler.

namespace bn::hw {

class Tca9555 {
 public:
  // The eight registers, in pairs: inputs, outputs, polarity, configuration.
  using Registers = std::array<std::uint8_t, 8>;

  // A port's outputs and configuration, as bits of the port.
  struct PortLines {
    std::uint8_t outputs = 0;
    std::uint8_t configuration = 0;
  };

  // Whether a part at `address` on `bus` returns a configuration. It adds
  // the part to the bus for this one read, so a board can look for its
  // expander before it starts one.
  [[nodiscard]] static bool Answers(i2c_master_bus_handle_t bus, std::uint8_t address) noexcept;

  // Adds the expander at `address` to `bus`, and leaves its registers as they
  // are. Call this once, before any other task uses the expander. Until it
  // returns true, every read and write fails.
  [[nodiscard]] bool Start(i2c_master_bus_handle_t bus, std::uint8_t address) noexcept;

  // The address given to Start(); 0 before that.
  [[nodiscard]] std::uint8_t Address() const noexcept { return address_; }

  // Reads all eight registers.
  [[nodiscard]] bool Read(Registers& registers) noexcept;

  // Reads the sixteen inputs: bit n for P0n, and bit 8 + n for P1n. Reading
  // a port's inputs also releases the expander's interrupt line.
  [[nodiscard]] bool Inputs(std::uint16_t& inputs) noexcept;
  // Reads the inputs of port `port` (0 or 1) alone.
  [[nodiscard]] bool Inputs(unsigned port, std::uint8_t& inputs) noexcept;

  // Locks the expander on construction, and unlocks it on destruction.
  class Lock {
   public:
    explicit Lock(Tca9555& expander) noexcept : lock_(expander.mutex_) {}

   private:
    MutexLock lock_;
  };

  // ReadPort(), SetPort(), and RestorePort() require the caller's Lock on this
  // expander. One Lock can cover several changes, or a check of other state
  // and the change that depends on it.

  // Reads the outputs and the configuration of port `port` (0 or 1).
  [[nodiscard]] bool ReadPort(const Lock& lock, unsigned port, PortLines& lines) noexcept;

  // Makes the lines in `mask` of port `port` outputs at the levels that
  // `levels` gives them, and leaves the port's other lines as they are. It
  // writes the outputs before the configuration, so that a line that was an
  // input never drives a level it should not.
  [[nodiscard]] bool SetPort(const Lock& lock, unsigned port, unsigned mask, unsigned levels) noexcept;

  // Writes back a port's configuration and then its outputs, as ReadPort()
  // returned them before SetPort() changed them, and reads both back. The
  // configuration goes first, so that a line that was an input stops driving
  // before the outputs change, and never drives an output's old level. A
  // write was lost once on an E-Ink 4 Plus, as the chip woke, so it tries up
  // to three times.
  [[nodiscard]] bool RestorePort(const Lock& lock, unsigned port, PortLines lines) noexcept;

  // Locks the expander, and calls SetPort().
  bool Set(unsigned port, unsigned mask, unsigned levels) noexcept;

  // Sends `count` pulses on the lines in `mask` of port `port`: high for
  // `halfMs`, then low for `halfMs`. It makes the lines outputs, and leaves
  // them low. It locks the expander for each change, and sleeps between
  // changes, so do not call it from a timer callback.
  void Pulse(unsigned port, unsigned mask, int count, std::uint32_t halfMs) noexcept;

  // Logs one line of a startup report with the registers that Read()
  // returned: the board's name, the expander's address, `when` ("as found",
  // "now") and the four pairs.
  void Say(const char* board, const char* when, const Registers& registers) const noexcept;

 private:
  [[nodiscard]] bool ReadRegisters(std::uint8_t reg, std::uint8_t* out, std::size_t count) noexcept;
  [[nodiscard]] bool WriteRegister(std::uint8_t reg, std::uint8_t value) noexcept;

  i2c_master_dev_handle_t device_ = nullptr;
  std::uint8_t address_ = 0;
  Mutex mutex_;
};

}  // namespace bn::hw
