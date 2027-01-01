#pragma once

#include <cstdint>

// An I2C master that sets and reads the two lines of the bus itself, for code
// that runs while the firmware crashes. ESP-IDF's I2C driver takes locks and
// waits for interrupts, which do not work during a crash, and the crash may
// have interrupted one of its transfers. This code takes no lock, waits for no
// interrupt, allocates nothing, and ends within a stated time even if a part
// holds a line low.
//
// It has two uses. During a crash, it lowers lines of an I2C expander
// (LowerLines()), which keeps its lines while the processor restarts. As a
// board starts, it frees a bus whose data line a part holds low (Free(), which
// FreeI2cPins() calls). A board provides the two pins (BareI2cPins). Both names
// are in esp32/bare_i2c_pins.h. The desktop tests run BareI2c on a model of a
// part (tests/unit/hw/bare_i2c_test.cpp).

namespace bn::hw {

class BareI2c {
 public:
  // The two open-drain lines of the bus. Set...(false) pulls a line low, and
  // Set...(true) releases it.
  class Pins {
   public:
    virtual void SetData(bool high) noexcept = 0;
    virtual void SetClock(bool high) noexcept = 0;
    virtual bool Data() noexcept = 0;
    virtual bool Clock() noexcept = 0;
    // Waits for half the time of a bit.
    virtual void HalfBit() noexcept = 0;

   protected:
    ~Pins() = default;  // Never destroyed through the interface.
  };

  explicit BareI2c(Pins& pins) noexcept : pins_(pins) {}

  // If a part holds the data line low because the processor stopped in the
  // middle of a read, clocks the part until it releases the line, which takes
  // at most a byte.
  //
  // Free() sends no clock if the data line is high, and none is needed: the
  // start of the next transfer ends the interrupted one. Clocks could also do
  // harm. An expander that was receiving a byte would read the high data line
  // as the remaining bits, and could raise its lines.
  void Free() noexcept;

  // Write or read one register of the part at `address`. Each returns false if
  // the part did not acknowledge a byte, or held the clock low for more than
  // kMostStretch half-bits.
  [[nodiscard]] bool Write(std::uint8_t address, std::uint8_t reg, std::uint8_t value) noexcept;
  [[nodiscard]] bool Read(std::uint8_t address, std::uint8_t reg, std::uint8_t& value) noexcept;

  // Lowers the lines in `lines` of an expander's port: clears their bits in the
  // port's output register, `outputs`, and leaves the port's other lines as
  // they are. If it cannot read the register, it lowers every line of the port.
  // Frees the bus first, and tries up to kTries times. Returns whether the
  // expander acknowledged the write. Waits for at most kMostHalfBits half-bits,
  // even if a part holds a line low.
  bool LowerLines(std::uint8_t address, std::uint8_t outputs, std::uint8_t lines) noexcept;

  static constexpr int kTries = 3;
  // The most half-bits for which a part may hold the clock low.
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
