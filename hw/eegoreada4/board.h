#pragma once

#include <driver/gpio.h>
#include <driver/i2c_master.h>

#include <cstdint>

// Eegoread's A4 and A4 Lite: the parts of the board that the rest of their
// code shares. The two are one board, which the A4 has with a front light. The
// maker publishes no schematic: the pins and parts follow FreeInk's notes on
// the A4 and what the maker's own firmware logs as it starts
// (docs/eegoreada4.md, THIRD_PARTY.md).
//
// Its parts on I2C (GPIO 2 for data, 1 for the clock): a PCF8563 clock (0x51),
// a GSLX680 touch controller (0x40), a CW2015 battery gauge (0x62) on newer
// units, and an LM3630A that drives the A4's front light (0x36).
//
// GPIO4 keeps the board's power on while it is high: on its battery, the
// device switches off when the pin goes low.
//
// GPIO6 depends on the unit. Where the board has the gauge, the pin switches
// the card's power, which is on while the pin is low. On older units, which
// have no gauge, it must be high for the battery's voltage to reach an analog
// pin, and the card has power whatever the pin's level.

namespace bn::hw {

inline constexpr std::uint8_t kEegoreadTouchAddress = 0x40;

// High keeps the board's power on.
inline constexpr gpio_num_t kEegoreadA4PowerHold = GPIO_NUM_4;
// High while the battery charges.
inline constexpr gpio_num_t kEegoreadA4Charging = GPIO_NUM_11;
// The keys: Up and Down read low while they are down, and Power reads high.
inline constexpr gpio_num_t kEegoreadA4Up = GPIO_NUM_5;
inline constexpr gpio_num_t kEegoreadA4Down = GPIO_NUM_7;
inline constexpr gpio_num_t kEegoreadA4Power = GPIO_NUM_8;

// Whether this processor is in an A4 or an A4 Lite. It detects the board on
// the first call and returns the same result on every later call. It looks
// twice, 2 ms apart, for the clock on the board's I2C pins, and beside it the
// gauge or the touch controller, and the board is an A4 if it finds them both
// times. It drives nothing else until it has looked: on another board those
// pins may be anything.
//
// When it detects an A4, it keeps the board's power on (GPIO4) and switches
// the card's power on (GPIO6), and releases any hold that the maker's firmware
// left on the two pins as it slept, since a hold outlasts a restart. It leaves
// the panel's pins alone. Call it first from one task, before other tasks can
// call it.
bool IsEegoreadA4() noexcept;

// The I2C bus, once IsEegoreadA4() has detected an A4; null if it has not.
i2c_master_bus_handle_t EegoreadA4Bus() noexcept;

// Makes the keys' pins and the charger's pin inputs, the keys' with the chip's
// pulls toward the level of a key that is up. Only on an A4; calling it again
// changes nothing.
void ReadyEegoreadA4Keys() noexcept;

// Try the gauge unless both probes found it absent. An I2C error leaves
// its presence uncertain until the power port reads it.
bool EegoreadA4MayHaveGauge() noexcept;

// Logs to the console what the board has: which addresses answer on I2C, the
// clock's registers, the gauge's version with the battery's voltage and
// charge, whether the battery is charging, whether the front light's
// driver answers, the levels of the keys and of the two power pins, and how
// much PSRAM there is and whether it can be written and read back. It changes
// nothing but the light driver's enable pin, which it raises while it looks
// for the driver, whose light stays off.
void SayEegoreadA4Board() noexcept;

}  // namespace bn::hw
