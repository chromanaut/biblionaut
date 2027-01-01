#pragma once

#include <cstdint>

// An I2C bus driven by hand, one level of its two lines at a time, for code
// that runs while the firmware crashes. ESP-IDF's I2C driver takes locks and
// waits for interrupts, which a crash has stopped, and it may have been in
// the middle of a transfer. This code needs neither, allocates nothing, and
// ends within a stated time whatever the lines do.
//
// It has two uses. In a crash it lowers lines of an I2C expander
// (LowerLines()), which keeps them while the processor restarts. As a board
// starts, it frees a bus whose data line a part holds low (Free(),
// FreeI2cPins() in esp32/bare_i2c_pins.h). A board gives it the two pins
// (esp32/bare_i2c_pins.h). The desktop tests run it on a model of a part
// (tests/unit/hw/bare_i2c_test.cpp).

namespace bn::hw {

class BareI2c {
 public:
  // The bus's two lines, each open-drain: Set...(false) pulls it low, and
  // Set...(true) lets it go.
  class Pins {
   public:
    virtual void SetData(bool high) noexcept = 0;
    virtual void SetClock(bool high) noexcept = 0;
    virtual bool Data() noexcept = 0;
    virtual bool Clock() noexcept = 0;
    // Waits half of a bit's time.
    virtual void HalfBit() noexcept = 0;

   protected:
    ~Pins() = default;  // Never destroyed through the interface.
  };

  explicit BareI2c(Pins& pins) noexcept : pins_(pins) {}

  // Clocks a part that was sending until it lets the data line go, which
  // takes a byte at most. A bus whose data line is high needs nothing: the
  // start of the next transfer ends the one that was interrupted. It must not
  // be clocked then, because an expander that was being written to would take
  // the high data line for the rest of its byte, and raise lines.
  void Free() noexcept;

  // Writes or reads one register of the part at `address`. Each returns
  // false if the part did not acknowledge, or held the clock low for too
  // long.
  [[nodiscard]] bool Write(std::uint8_t address, std::uint8_t reg, std::uint8_t value) noexcept;
  [[nodiscard]] bool Read(std::uint8_t address, std::uint8_t reg, std::uint8_t& value) noexcept;

  // Lowers the lines in `lines` of an expander's port: clears their bits in
  // the port's output register, `outputs`, and leaves the port's other lines
  // as they are. If the register cannot be read, or `lines` is every line,
  // lowers them all. Frees the bus first, and tries up to kTries times.
  // Returns whether the expander acknowledged the write. Waits for at most
  // kMostHalfBits half-bits, even if a part holds a line low.
  bool LowerLines(std::uint8_t address, std::uint8_t outputs, std::uint8_t lines) noexcept;

  static constexpr int kTries = 3;
  // How many half-bits a part may hold the clock low.
  static constexpr int kMostStretch = 20;
  static constexpr int kMostHalfBits = 4'000;

 private:
  bool RaiseClock() noexcept;
  bool Start() noexcept;
  void Stop() noexcept;
  bool SendByte(std::uint8_t byte) noexcept;
  bool ReadByte(std::uint8_t& byte) noexcept;

  Pins& pins_;
};

}  // namespace bn::hw
