#pragma once

#include <driver/i2c_master.h>
#include <freertos/FreeRTOS.h>  // IWYU pragma: keep (FreeRTOS requires it before its other headers.)
#include <freertos/semphr.h>

#include <array>
#include <cstddef>
#include <cstdint>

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
// A change to a port's lines reads the port and writes it back with those
// lines changed. The expander has a lock (Held), which each change holds from
// its read to its write, so that no task's change undoes another's. A read
// of the inputs or of all the registers takes no lock: ESP-IDF's driver takes
// the bus for each transfer. No interrupt may take the lock, and a task holds
// it only for a few transfers on the bus.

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

  // Adds the expander at `address` to `bus` and makes its lock. It changes
  // nothing on the expander. Call it once, from one task, before any other
  // task can use the expander. Until it has returned true, every other
  // function but Address() returns false.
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

  // Holds the expander's lock for as long as it lives. Only for an expander
  // that has started.
  class Held {
   public:
    explicit Held(Tca9555& expander) noexcept;
    ~Held();
    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;

   private:
    Tca9555& expander_;
  };

  // Each of these takes the hold that its caller has on this expander's
  // lock, so that a caller can make several changes, or decide on a change
  // from something else that the lock guards, under one hold.

  // Reads the outputs and the configuration of port `port` (0 or 1).
  [[nodiscard]] bool ReadPort(const Held& held, unsigned port, PortLines& lines) noexcept;

  // Makes the lines in `mask` of port `port` outputs at the levels that
  // `levels` gives them, and leaves the port's other lines as they are. It
  // writes the outputs before the configuration, so that a line that was an
  // input never drives a level it should not.
  [[nodiscard]] bool SetPort(const Held& held, unsigned port, unsigned mask, unsigned levels) noexcept;

  // Writes back a port's configuration and then its outputs, as ReadPort()
  // returned them before SetPort() changed them, and reads both back. The
  // configuration goes first, so that a line that was an input stops driving
  // before the outputs change, and never drives an output's old level. A
  // write was lost once on an E-Ink 4 Plus, as the chip woke, so it tries up
  // to three times.
  [[nodiscard]] bool RestorePort(const Held& held, unsigned port, PortLines lines) noexcept;

  // SetPort() under a hold of its own, for a single change.
  bool Set(unsigned port, unsigned mask, unsigned levels) noexcept;

  // Sends `count` pulses on the lines in `mask` of port `port`: high for
  // `halfMs` and low for `halfMs`, each change under a hold of its own. It
  // makes the lines outputs, and leaves them low. The calling task waits
  // between the changes, so call it from no timer.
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
  StaticSemaphore_t lockBuffer_{};
  SemaphoreHandle_t lock_ = nullptr;
};

}  // namespace bn::hw
