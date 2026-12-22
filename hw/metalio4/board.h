#pragma once

#include <driver/gpio.h>
#include <driver/i2c_master.h>

#include <cstdint>

#include "hw/plane_controller.h"

// Metalio's E-Ink 4: the parts of the board that the rest of its code
// shares. Its pins and parts are those of the maker's firmware for the board
// (CloudZao/Metalio-E-INK4, main/boards/metalio-e-ink-4/config.h) and of
// FreeInk's notes on it (docs/metalio4.md, THIRD_PARTY.md).
//
// Its parts on I2C (data on GPIO41, clock on GPIO42): a TCA9555 expander
// (0x20), a PCF8563 clock (0x51), a BQ27220 battery gauge (0x55), a
// CST816S touch controller (0x15), an SC7A20H motion sensor (0x19 or 0x18)
// and, on newer boards, a CX25601N charger (0x6B).
//
// The expander's lines, as the maker's firmware names them:
// - P00 selects what the USB socket reaches: the chip while it is high, a
//   camera while it is low. This firmware never changes it: with the line
//   low, no computer can reach the chip to flash it.
// - P01 routes the amplifier, and P04 switches it on.
// - P05 switches the power of the panel and the card.
// - P06 switches the main rail, which powers the modem, the Bluetooth audio
//   module and the vibration motor. The maker's firmware switches it off
//   while the board stands by. This firmware uses only the motor, and
//   switches the rail on only while the motor runs (SetMetalio4Motor()):
//   with it off, every part on the I2C bus still answers and the card still
//   reads.
// - P07 and P10 read the two volume keys, low while a key is down.
// - P11 resets the touch controller while it is low.
// - P13 carries the pulses that switch the board off.
// - P14 carries the motion sensor's interrupt.
//
// The expander keeps its registers while the processor restarts, so its
// lines are as the firmware that ran before left them.
//
// Each change to the expander's lines reads a port and writes it back with
// its own lines changed, and holds the expander's lock from the read to the
// write (parts/tca9555.h), so that no change undoes another. The timer that reads the keys takes no
// lock: ESP-IDF's driver takes the bus for each transfer.

namespace bn::hw {

// The keys with pins of their own, each low while it is down. BOOT also
// selects the chip's download mode if it is down as the chip restarts.
inline constexpr gpio_num_t kMetalio4Boot = GPIO_NUM_0;
inline constexpr gpio_num_t kMetalio4Power = GPIO_NUM_3;

// Whether this processor is in a Metalio E-Ink 4. It detects the board on
// the first call and returns the same result on every later call. It looks
// for the expander and the clock on the board's I2C pins, and the board is
// an E-Ink 4 if both answer plausibly, twice, 2 ms apart. It drives nothing
// else until it has looked: on another board those pins may be anything,
// and on a PaperS3, whose I2C bus is on the same two pins, GPIO46 switches
// on the panel's high voltages.
//
// When it detects the board, it stops the vibration motor (GPIO44),
// switches the amplifier (P04) and the main rail (P06) off, and switches the
// power of the panel and the card on (P05). It changes no other line of the
// expander. Call it first
// from one task, before other tasks can call it.
bool IsMetalio4() noexcept;

// The I2C bus, once IsMetalio4() has detected the board; null if it has not.
i2c_master_bus_handle_t Metalio4Bus() noexcept;

// Makes BOOT and the power key inputs with the chip's pull-ups. Only on an
// E-Ink 4; calling it again changes nothing.
void ReadyMetalio4Keys() noexcept;

// Switches the vibration motor (GPIO44) on or off. The main rail powers the
// motor, so it switches the rail on before the motor and off after it; on a
// device the motor runs at once, with no wait after the rail. Returns false
// if the board was not detected, if the expander did not take the change, or
// if `on` asks to switch the motor on once PulseMetalio4Off() has begun,
// which keeps the rail on and the motor off. The input calls it before
// starting its timer and then only from the timer (metalio4/input.cpp).
[[nodiscard]] bool SetMetalio4Motor(bool on) noexcept;

// The touch controller's address on the I2C bus: a CST816S.
inline constexpr std::uint8_t kMetalio4TouchAddress = 0x15;

// Resets the touch controller, which wakes it if it sleeps: holds its reset
// line (P11) low for 10 ms and leaves it high. The controller answers about
// a tenth of a second later. The calling task waits those 10 ms, so call it
// from no timer. Only on an E-Ink 4.
void ResetMetalio4Touch() noexcept;

// The volume keys among the expander's inputs, as ReadMetalio4Inputs()
// returns them: bit n for P0n, and bit 8 + n for P1n. Each reads low while
// its key is down.
inline constexpr unsigned kMetalio4VolumeDown = 0x0080U;  // P07.
inline constexpr unsigned kMetalio4VolumeUp = 0x0100U;    // P10.

// Reads the expander's sixteen inputs. Returns false if the board was not
// detected or the expander did not answer. The input's timer
// (metalio4/input.cpp) calls it.
[[nodiscard]] bool ReadMetalio4Inputs(std::uint16_t& inputs) noexcept;

// Switches the board off, as the maker's firmware does: with both rails on,
// pulses on the expander's P13, high for 100 ms and low for 100 ms, until the board's
// switch cuts the power. Nothing runs again until the power key is pressed.
// If it returns, after 5 s, the board is still on, as it is while USB power
// keeps it on, and P13 is an output at high.
void PulseMetalio4Off() noexcept;

// The board's panel, on an SSD1677 (metalio4/display.cpp).
PlaneController& Metalio4Panel() noexcept;

// Logs to the console what the board has, by reading only: which addresses
// answer on I2C, the expander's registers as the firmware found them and as
// they are now, the clock's registers, the motion sensor's ID, the touch
// controller's ID if it answers, the battery as the gauge measures it, the
// charger's registers, the keys, the levels of the card's lines, and how
// much PSRAM there is and whether it can be written and read back.
void SayMetalio4Board() noexcept;

}  // namespace bn::hw
