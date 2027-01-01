#pragma once

#include <cstdint>

#include "esp32/i2c_board.h"

// The parts of Metalio's E-Ink 4 Plus that the rest of its code shares: the
// expander, the keys on it, the USB socket, and the board's sleep.
// docs/metalio4plus.md lists the board's parts, pins, and expander lines, and
// explains how the board sleeps.
//
// Three tasks change lines of the expander's port 0: the refresh task (the
// TPS65185's), the input's timer (the motor's), and the power port's task (the
// lines that it parks). Each change reads the port and writes it back, so each
// holds the expander's lock from the read to the write (parts/tca9555.h).

namespace bn::hw {

// The board. The first call to Found() or Bus() detects an E-Ink 4 Plus if the
// expander and the clock answer on its I2C pins, and keeps the result for later
// calls. Make the first call from one task, before other tasks can make one.
//
// On an E-Ink 4 Plus, the first call also switches the motor off, connects the
// USB socket, and puts the TPS65185 to sleep, so that the panel has no
// voltages. It changes no other line of the expander. From then on, a crash
// while one of the TPS65185's lines may be high lowers those lines, XOE, and
// MODE before the firmware restarts.
extern const I2cBoard kMetalio4PlusBoard;

// Sets the TPS65185's three lines to `lines`, a combination of their bits
// (metalio4plus/panel_lines.h), and leaves the port's other lines as they are.
// Returns false if the board was not detected or the expander rejected the
// change. Only the panel's power (metalio4plus/panel.cpp) calls it, from one
// task.
[[nodiscard]] bool SetMetalio4PlusPanelLines(unsigned lines) noexcept;

// Switches the vibration motor on or off. Returns false if the board was not
// detected, if the expander rejected the change, or if `on` is true while the
// board is parked (ParkMetalio4PlusForSleep()). Only the input calls it
// (metalio4plus/input.cpp): before its timer starts, from the timer, and after
// the timer has stopped for the device's sleep.
[[nodiscard]] bool SetMetalio4PlusMotor(bool on) noexcept;

// The keys, as bits of the expander's port 1. Each reads low while it is
// pressed.
inline constexpr unsigned kKeyVolumeUp = 0x01U;    // P10.
inline constexpr unsigned kKeyVolumeDown = 0x02U;  // P11.
inline constexpr unsigned kKeyPower = 0x80U;       // P17.

// Reads the expander's port 1 into `inputs`. Returns false if the board was not
// detected or the expander did not answer. Any task may call it, even while
// another task changes the expander's lines.
[[nodiscard]] bool ReadMetalio4PlusKeys(std::uint8_t& inputs) noexcept;

// Connects the USB socket to the USB-Serial-JTAG unit, which carries the
// console and flashing, or disconnects it. Disconnect the socket while no USB
// power is present, because a computer otherwise does not attach the board
// after a replug (docs/metalio4plus.md, The USB socket). Does nothing if the
// board was not detected. kMetalio4PlusBoard.Found() connects the socket, and
// after that only the power port calls this (metalio4plus/power.cpp): from its
// timer, and from Sleep() once the timer has stopped.
void ConnectMetalio4PlusUsb(bool connect) noexcept;

// Switches the board off with pulses on the expander's P13, as the maker's
// firmware does. The power key then starts the board. Call it only while the
// panel's voltages are down. Returns only if the board is still on after all
// the pulses, about 3 s, with P13 an output at low. Check USB power first:
// according to FreeInk's code for the board, the pulses switch the board off on
// USB power too.
void PulseMetalio4PlusOff() noexcept;

// The result of ParkMetalio4PlusForSleep() for the touch controller.
enum class TouchPark : std::uint8_t {
  kNotTried,
  kNoAnswer,      // It returned no chip ID, even after a reset, or the reset failed.
  kRefused,       // It rejected the command to hibernate.
  kStillAnswers,  // It still answered after the command.
  kAsleep,        // It stopped answering after the command.
};
struct ParkedBoard {
  bool linesLow = false;  // The expander accepted every change, also to the TPS65185's lines.
  TouchPark touch = TouchPark::kNotTried;
  // The time from the reset until the controller returned its chip ID. 0 if the
  // controller needed no reset.
  std::uint16_t touchUpMs = 0;
  std::uint16_t touchDownMs = 0;  // The time from the command until it stopped answering.
};
// Parks the board, so that its parts draw as little as possible while the chip
// sleeps (docs/metalio4plus.md, Sleep): lowers the TPS65185's lines and other
// lines of the expander, puts the touch controller into hibernation, and holds
// the panel's and the card's pins low. Only the first call parks the board. A
// later call lowers the TPS65185's lines if no call has yet, and returns what
// the park has done.
//
// Call this and UnparkMetalio4PlusAfterSleep() only from the power port's
// Sleep(), which first stops the timers that use the I2C bus.
[[nodiscard]] ParkedBoard ParkMetalio4PlusForSleep() noexcept;
// Restores the expander's lines as the park found them, except the motor's and
// the TPS65185's, which stay low. Then resets the touch controller, and returns
// without waiting for it to start (metalio4plus/touch_sleep.h). Returns false
// if the expander rejected a change. The panel's and the card's pins stay held.
[[nodiscard]] bool UnparkMetalio4PlusAfterSleep() noexcept;
// Holds the card's lines low, through any sleep and restart, until the card bus
// starts (metalio4plus/card_bus.cpp).
void HoldMetalio4PlusCardLow() noexcept;
// Holds the panel's pins low, through any sleep and restart, until the panel's
// power next comes up (metalio4plus/panel.cpp).
void HoldMetalio4PlusPanelLow() noexcept;

// Puts the chip into light sleep until an input of the expander changes, which
// lowers the interrupt line (GPIO2). First reads the inputs, which releases the
// line, and waits up to kWakeLineWaitMs until it reads high. After the sleep,
// reads the keys immediately, while the key that woke the chip is still down.
// Does not sleep if the line stays low or ESP-IDF rejects the wake source.
inline constexpr int kWakeLineWaitMs = 600;
struct LightSleepTry {
  bool lineHigh = false;     // The interrupt line read high before the chip slept.
  bool slept = false;        // esp_light_sleep_start() returned ESP_OK.
  int error = -1;            // The esp_err_t of the sleep or its wake source. -1 if the line stayed low.
  std::uint32_t causes = 0;  // esp_sleep_get_wakeup_causes() afterward: a bit for each cause.
  bool keysRead = false;
  std::uint8_t keys = 0xFF;  // As ReadMetalio4PlusKeys() returns them.
  // The expander's inputs that differ between just before the sleep and the
  // wake: bit n for P0n, and bit 8 + n for P1n.
  std::uint16_t changed = 0;
};
[[nodiscard]] LightSleepTry LightSleepUntilExpanderChanges() noexcept;

// Logs to the console what the firmware found on the board
// (docs/metalio4plus.md, The startup report). Call it once at each start: it
// also starts the board's clock (esp32/board_clock.h), and counts the starts
// since the last sleep (Metalio4PlusLastSleep(), metalio4plus/power.h).
void SayMetalio4PlusBoard() noexcept;

}  // namespace bn::hw
