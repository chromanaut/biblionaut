#pragma once

#include <driver/i2c_master.h>

#include <array>
#include <cstdint>

// M5Stack's PaperS3: the parts of the board that the rest of the PaperS3's
// code shares. Its pins and parts follow M5Stack's schematic for the board,
// "sch_papers3_V1.0".
//
// Its parts on I2C (GPIO 41 and 42): a GT911 touch controller (0x14 or
// 0x5D, whichever comes up), a BM8563 clock (0x51) and a BMI270 motion
// sensor (0x68).
//
// The panel's power comes from two pins, each held low by a pull-down on the
// board: GPIO45 (EPD_PWR) powers the panel's logic and drives its output
// enable and mode lines, and GPIO46 (BST_EN) switches on the boost converter
// and charge pumps that make its high voltages. VCOM is fixed by resistors.
//
// A Padauk PMS150G owns the board's power and its one button, which the
// processor cannot read.

namespace bn::hw {

// Whether this processor is in a PaperS3. It detects the board on the first
// call and returns the same result on every later call. It looks twice, 2 ms
// apart, for the clock and the motion sensor on the PaperS3's I2C pins, and
// the board is a PaperS3 if both answer plausibly both times. It drives
// nothing else until it has looked: on another board those pins may be
// anything (on a T5, its panel's STH and LE).
//
// When it detects a PaperS3, it makes GPIO45 and GPIO46 outputs held low,
// so that the panel stays without power, as the board's pull-downs already
// keep it. Call it first from one task, before other tasks can call it.
bool IsPaperS3() noexcept;

// The I2C bus, once IsPaperS3() has detected a PaperS3; null if it has not.
i2c_master_bus_handle_t PaperS3Bus() noexcept;

// The addresses at which the touch controller may answer, in the order in
// which the input and the startup report try them (parts/gt911.h).
inline constexpr std::array<std::uint8_t, 2> kPaperS3TouchAddresses = {0x14, 0x5D};

// Logs to the console what the board has, by reading only and changing
// nothing: which addresses answer on I2C, the clock's registers, the motion
// sensor's chip ID, the touch controller's product, the battery's voltage,
// whether USB power is present and the battery charging, the panel's two
// power pins, and how much PSRAM there is and whether it can be written and
// read back.
void SayPaperS3Board() noexcept;

}  // namespace bn::hw
