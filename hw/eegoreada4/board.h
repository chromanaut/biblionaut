#pragma once

#include <driver/gpio.h>

#include <cstdint>

#include "esp32/i2c_board.h"

// The board of Eegoread's A4 and A4 Lite: its detection, and the pins that
// several of its drivers use. docs/eegoreada4.md lists all pins and parts.

namespace bn::hw {

inline constexpr std::uint8_t kEegoreadTouchAddress = 0x40;

// High keeps the board's power on. On its battery, the device switches off when
// the pin goes low.
inline constexpr gpio_num_t kEegoreadA4PowerHold = GPIO_NUM_4;
// High while the battery charges.
inline constexpr gpio_num_t kEegoreadA4Charging = GPIO_NUM_11;
// The keys: Up and Down read low while they are down, and Power reads high.
inline constexpr gpio_num_t kEegoreadA4Up = GPIO_NUM_5;
inline constexpr gpio_num_t kEegoreadA4Down = GPIO_NUM_7;
inline constexpr gpio_num_t kEegoreadA4Power = GPIO_NUM_8;

// Detects an A4 or an A4 Lite on the first call to Found() or Bus(), and
// returns the same result on every later call. Detection drives only the I2C
// pins until it has found the board, because the other pins may be connected to
// anything on another board.
//
// When it finds the board, it keeps the board's power on (GPIO4) and the
// card's power on (GPIO6). It does not touch the panel's pins. Make the first
// call from one task, before other tasks can call it.
extern const I2cBoard kEegoreadA4Board;

// Makes the keys' pins and the charger's pin inputs, with the chip's pull-ups
// or pull-downs toward their idle level. Call it only on an A4. Calling it
// again changes nothing.
void ReadyEegoreadA4Keys() noexcept;

// Returns whether the board may have the battery gauge. It returns false only
// if both probes found the gauge absent, and true after a bus error, which
// leaves the gauge's presence uncertain.
bool EegoreadA4MayHaveGauge() noexcept;

// Logs the startup report to the console (docs/eegoreada4.md, The startup
// report). It reports the result of StartEegoreadLight(), so call that first.
void SayEegoreadA4Board() noexcept;

}  // namespace bn::hw
