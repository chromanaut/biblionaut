#pragma once

#include <array>
#include <cstdint>

#include "esp32/i2c_board.h"

// The functions of LilyGo's T5 S3 Pro Lite (board H752-01) that the rest of the
// T5's code shares. docs/t5.md lists the board's parts and pins, which follow
// LilyGo's schematic, "T5 E-paper S3 Pro V1.0 24-12-24", and its pin map.

namespace bn::hw {

// Found() returns whether this processor is in a T5. The first call detects
// the board (t5/detection.h), and later calls return the same result. Make the
// first call from one task, before any other task can call it. Use no pin of the
// T5 until Found() has returned true, because another board's pins have other
// uses.
//
// When the first call finds a T5, it switches off the panel's power
// (t5/expander_start.h). From then on, a crash lowers the panel's outputs
// before the firmware restarts.
extern const I2cBoard kT5Board;

// The addresses at which the touch controller may answer, in the order in which
// to try them (parts/gt911.h).
inline constexpr std::array<std::uint8_t, 2> kT5TouchAddresses = {0x5D, 0x14};

// Reads the expander's input port 1. Bit 2 is the user key, and is low while
// the key is down. Returns false if the read fails.
bool ReadT5Keys(std::uint8_t& port1) noexcept;

// The outputs of the expander's port 1: the panel's OE and MODE, and the
// control lines of its power chip, the TPS65185.
inline constexpr unsigned kT5OutputEnable = 0x01U;  // IO1_0, OE.
inline constexpr unsigned kT5Mode = 0x02U;          // IO1_1, MODE.
inline constexpr unsigned kT5PowerUp = 0x08U;       // IO1_3, PWRUP.
inline constexpr unsigned kT5VcomControl = 0x10U;   // IO1_4, VCOM_CTRL.
inline constexpr unsigned kT5Wakeup = 0x20U;        // IO1_5, WAKEUP.
inline constexpr unsigned kT5PanelOutputs = kT5OutputEnable | kT5Mode | kT5PowerUp | kT5VcomControl | kT5Wakeup;

// Drives each panel output that is set in `outputs` high, and the other panel
// outputs low. Returns false on another board, or if the expander does not
// accept the write.
bool SetT5PanelOutputs(unsigned outputs) noexcept;

// Logs the startup report to the console (docs/t5.md, The startup report), and
// starts the clock (esp32/board_clock.h). Call it once, at start.
void SayT5Board() noexcept;

}  // namespace bn::hw
