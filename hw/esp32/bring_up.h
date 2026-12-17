#pragma once

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>

#include <cstddef>
#include <cstdint>

// What the boards whose parts are on one I2C bus share: the bus, adding a
// part to it and reading a part's register, and the lines of a board's
// startup report that do not depend on the board. The T5, the PaperS3,
// the Metalio E-Ink 4 Plus and the Eegoread A4 use these (t5/board.h,
// papers3/board.h, metalio4plus/board.h, eegoreada4/board.h).
//
// A board makes its bus the first time the firmware checks whether it runs
// on that board, and keeps the bus while the firmware runs. The bus serves
// the board long after it is brought up (hw::BringUpBoard(), hw/platform.h).
// The T5 reads its buttons through it, the touch panels are on it, and so
// are the T5's and the E-Ink 4 Plus's chargers and panel power chips. The
// E-Ink 4 Plus also prepares its parts on it before each light sleep.
//
// A startup report logs to the console with the ROM's printf, before the
// diagnostic stream starts. Each line begins with the board's name, which the
// caller passes as `board`.

namespace bn::hw {

// The clock rate of a board's bus, and how long a transfer may take: a
// timeout shorter than FreeRTOS's tick is no time at all.
inline constexpr std::uint32_t kBoardI2cHz = 400000;
inline constexpr int kBoardI2cTimeoutMs = 20;

// Makes I2C port 0 a master on these pins, with the chip's pull-ups on both.
// Returns null if the driver rejects the bus.
i2c_master_bus_handle_t NewBoardI2cBus(gpio_num_t data, gpio_num_t clock) noexcept;

// Adds the part at `address` to `bus`. Returns false, and leaves `device`
// unchanged, if the driver rejects it. Whether the part answers is known
// only when it is read.
bool AddI2cPart(i2c_master_bus_handle_t bus, std::uint8_t address, i2c_master_dev_handle_t& device) noexcept;

// Reads `count` bytes from register `reg` of the part at `address`, which it
// adds to the bus for this one read. Returns false if the part does not
// answer.
bool ReadI2cPart(i2c_master_bus_handle_t bus, std::uint8_t address, std::uint8_t reg, std::uint8_t* out,
                 std::size_t count) noexcept;

// Configures pins as gpio_config() does, for pins that the firmware has
// configured before. ESP-IDF's GPIO driver records every pin that
// gpio_config() makes an output, keeps the record when the pin becomes an
// input again, and logs a warning for each recorded pin at every later
// gpio_config(). A panel's bus configures its pins at every refresh, from
// the refresh task, and the warnings would reach the console in the middle
// of the frames that the loop sends in the diagnostic stream. This function
// clears the driver's record of the pins first, so the driver logs nothing.
// Only for pins that no other driver uses.
esp_err_t ConfigurePinsAgain(const gpio_config_t& config) noexcept;

// Logs which addresses answer on `bus`.
void SayI2cAnswering(const char* board, i2c_master_bus_handle_t bus) noexcept;

// Logs the first sixteen registers of the clock at `address`.
void SayI2cClock(const char* board, i2c_master_bus_handle_t bus, std::uint8_t address) noexcept;

// Logs how much PSRAM the heap has and how much of it is free, and whether a
// quarter of a megabyte of it can be written and read back.
void SayPsram(const char* board) noexcept;

}  // namespace bn::hw
