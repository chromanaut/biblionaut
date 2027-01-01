#pragma once

#include <driver/gpio.h>

#include <cstdint>

#include "esp32/i2c_board.h"
#include "hw/plane_controller.h"

// The board of Metalio's E-Ink 4: its detection, and the functions and pins
// that several of its drivers use. docs/metalio4.md lists all pins and parts.
//
// WARNING: Never drive the expander's P00 low. It connects the USB socket to
// the chip, and with the line low, no computer can reach the chip to flash it.
//
// The functions that change the expander's lines hold its lock from the read of
// a port to the write (parts/tca9555.h), so that no change undoes another.
// ReadMetalio4Inputs() takes no lock, because ESP-IDF's driver acquires the bus
// for each transfer.

namespace bn::hw {

// The keys with pins of their own, each low while it is down. BOOT also
// selects the chip's download mode if it is down as the chip restarts.
inline constexpr gpio_num_t kMetalio4Boot = GPIO_NUM_0;
inline constexpr gpio_num_t kMetalio4Power = GPIO_NUM_3;

// Detects a Metalio E-Ink 4 on the first call to Found() or Bus(), and returns
// the same result on every later call. Detection drives only the I2C pins until
// it has found the board. A PaperS3 has its I2C bus on the same two pins, and
// there GPIO46 switches on the panel's high voltages.
//
// When it finds the board, it stops the vibration motor, switches the amplifier
// and the main rail off, and switches the power of the panel and the card on.
// Make the first call from one task, before other tasks can call it.
extern const I2cBoard kMetalio4Board;

// Makes BOOT and the power key inputs with the chip's pull-ups. Does nothing on
// another board, or if it is called again.
void ReadyMetalio4Keys() noexcept;

// Switches the vibration motor on or off, and with it the main rail, which
// powers the motor. Returns false if the board was not detected, if the
// expander did not accept the change, or if `on` is true after
// PulseMetalio4Off() has begun, which keeps the motor off and the rail on.
[[nodiscard]] bool SetMetalio4Motor(bool on) noexcept;

// The touch controller's address on the I2C bus: a CST816S.
inline constexpr std::uint8_t kMetalio4TouchAddress = 0x15;

// Resets the touch controller, which also wakes it from sleep. The controller
// answers about a tenth of a second later. The calling task waits for 10 ms, so
// do not call this from a timer. Does nothing on another board.
void ResetMetalio4Touch() noexcept;

// The bits of the volume keys in the inputs that ReadMetalio4Inputs() returns:
// bit n is P0n, and bit 8 + n is P1n. Each is 0 while its key is down.
inline constexpr unsigned kMetalio4VolumeDown = 0x0080U;  // P07.
inline constexpr unsigned kMetalio4VolumeUp = 0x0100U;    // P10.

// Reads the expander's sixteen inputs. Returns false if the board was not
// detected or the expander did not answer.
[[nodiscard]] bool ReadMetalio4Inputs(std::uint16_t& inputs) noexcept;

// Switches the board off with pulses on the expander's P13, as the maker's
// firmware does. This function returns only if the board is still on after 5 s,
// for example because USB power keeps it on. P13 is then an output at high, and
// the main rail is on.
void PulseMetalio4Off() noexcept;

// Returns the board's panel (docs/metalio4.md, The panel). On another board,
// its Start() fails without touching a pin.
PlaneController& Metalio4Panel() noexcept;

// Logs the startup report to the console (docs/metalio4.md, The startup
// report).
void SayMetalio4Board() noexcept;

}  // namespace bn::hw
