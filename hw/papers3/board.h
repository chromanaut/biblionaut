#pragma once

#include <driver/gpio.h>

#include <array>
#include <cstdint>

#include "esp32/i2c_board.h"

// The functions of M5Stack's PaperS3 that the rest of the PaperS3's code
// shares. docs/papers3.md lists the board's parts and pins, which follow
// M5Stack's schematic, "sch_papers3_V1.0".

namespace bn::hw {

// Found() returns whether this processor is in a PaperS3. The first call
// detects the board (docs/papers3.md, Detecting the board), and later calls
// return the same result. Make the first call from one task, before any other
// task can call it. Use no pin of the PaperS3 until Found() has returned true,
// because another board's pins have other uses.
//
// When the first call finds a PaperS3, it holds the panel's power pins low,
// also in light sleep. From then on, a crash lowers both before the firmware
// restarts.
extern const I2cBoard kPaperS3Board;

// The panel's power pins, both low while the panel is off. A restart of the
// processor does not change their levels.
inline constexpr gpio_num_t kPaperS3PanelLogic = GPIO_NUM_45;         // EPD_PWR: logic, XOE, and MODE1.
inline constexpr gpio_num_t kPaperS3PanelHighVoltages = GPIO_NUM_46;  // BST_EN.
// The time between switching off the high voltages and switching off the logic,
// from M5GFX's code for this board.
inline constexpr std::uint32_t kPaperS3HighVoltagesDownUs = 10;

// The addresses at which the touch controller may answer, in the order in which
// to try them (parts/gt911.h).
inline constexpr std::array<std::uint8_t, 2> kPaperS3TouchAddresses = {0x14, 0x5D};

// Logs the startup report to the console (docs/papers3.md, The startup report),
// and starts the clock (esp32/board_clock.h) and the power port. Call it once,
// at start.
void SayPaperS3Board() noexcept;

}  // namespace bn::hw
