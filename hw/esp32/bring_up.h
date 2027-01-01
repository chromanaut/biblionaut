#pragma once

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>

#include <cstddef>
#include <cstdint>

#include "core/power.h"
#include "core/wall_clock.h"

// Functions that several boards use while they start (hw::BringUpBoard(),
// hw/platform.h): they open the board's I2C bus, read its parts, and log the
// common lines of the startup report.
//
// Most boards keep the bus open after they detect themselves, because their
// drivers use it. The Xteink firmware closes the bus after each probe, because
// the X4 uses both pins for other purposes, and opens it again only on an X3.
//
// The functions that log use the ROM's printf, so call them before the
// diagnostic stream starts. `board` is the board's name, which begins each
// line.

namespace bn::hw {

// The clock rate of a board's bus, and the limit for one transfer. Keep the
// limit longer than FreeRTOS's tick: a shorter limit becomes zero.
inline constexpr std::uint32_t kBoardI2cHz = 400000;
inline constexpr int kBoardI2cTimeoutMs = 20;

// Makes I2C port 0 a master on these pins, with the chip's pull-ups on both.
// Returns null if the driver rejects the bus.
i2c_master_bus_handle_t NewBoardI2cBus(gpio_num_t data, gpio_num_t clock) noexcept;

// Adds the part at `address` to `bus`. Returns false, and leaves `device`
// unchanged, if the driver rejects it. It does not check that the part answers.
bool AddI2cPart(i2c_master_bus_handle_t bus, std::uint8_t address, i2c_master_dev_handle_t& device) noexcept;

// Reads `count` bytes from register `reg` of the part at `address`. Adds the
// part to the bus only for this read. Returns false if the part does not
// answer.
bool ReadI2cPart(i2c_master_bus_handle_t bus, std::uint8_t address, std::uint8_t reg, std::uint8_t* out,
                 std::size_t count) noexcept;

// Reads as ReadI2cPart() does, but returns the driver's error, for a board that
// logs why a probe failed.
esp_err_t ReadI2cPartStatus(i2c_master_bus_handle_t bus, std::uint8_t address, std::uint8_t reg, std::uint8_t* out,
                            std::size_t count) noexcept;

// Returns whether a PCF8563 clock, or a BM8563, which has the same registers,
// answers at `address`. It checks that register 0x02 holds seconds from 00 to
// 59 in BCD below its top bit. Boards use it to detect themselves.
bool I2cClockAnswers(i2c_master_bus_handle_t bus, std::uint8_t address) noexcept;

// Configures pins as gpio_config() does, without a warning for pins that the
// firmware has configured before. ESP-IDF records every pin that gpio_config()
// makes an output, and logs a warning for a recorded pin at every later
// gpio_config(). A panel's bus configures its pins at every refresh, and the
// warnings would land inside the frames of the diagnostic stream.
//
// This function first clears ESP-IDF's record of the pins, so use it only for
// pins that no other driver uses.
esp_err_t ConfigurePinsAgain(const gpio_config_t& config) noexcept;

// Logs which addresses answer on `bus`.
void SayI2cAnswering(const char* board, i2c_master_bus_handle_t bus) noexcept;

// Logs the first sixteen registers of the clock at `address`.
void SayI2cClock(const char* board, i2c_master_bus_handle_t bus, std::uint8_t address) noexcept;

// Logs the time that `clock` keeps, or that it is not set or does not answer.
void SayWallClock(const char* board, core::WallClock& clock) noexcept;

// Logs the WHO_AM_I register of the SC7A20H motion sensor of both Metalio
// boards, which answers at 0x19 or 0x18.
void SayI2cMotion(const char* board, i2c_master_bus_handle_t bus) noexcept;

// Starts `power`, and logs the battery's voltage, and its current and charge if
// the port measures them.
void SayBattery(const char* board, core::Power& power) noexcept;

// Logs the heap's total and free PSRAM, and whether a test that writes a
// quarter of a megabyte and reads it back succeeds.
void SayPsram(const char* board) noexcept;

}  // namespace bn::hw
