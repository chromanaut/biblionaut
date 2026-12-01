#pragma once

#include <driver/i2c_master.h>

#include <cstdint>

// LilyGo's T5 S3 Pro Lite (board H752-01): what of it the rest of the T5's
// code shares. Its pins and parts are those of LilyGo's schematic for the
// board, "T5 E-paper S3 Pro V1.0 24-12-24", and its pin map; LilyGo's wiki
// page for the Lite gives an older board's.
//
// Its parts on I2C (GPIO 39 and 40): a PCA9535 expander (0x20), which holds
// the panel's power chip's controls, the panel's OE and MODE, and the user
// key; the TPS65185 that makes the panel's voltages (0x68), which does not
// answer while asleep; a BQ27220 battery gauge (0x55); a BQ25896 charger
// (0x6B); a clock (0x51); and a GT911 touch controller (0x5D or 0x14).

namespace bn::hw {

// Whether this processor is in a T5. Found the first time it is asked, and
// the same every time after: it looks twice, 2 ms apart, for the expander,
// the gauge and the charger, each of which has to give a value that makes
// sense, and it is a T5 if the expander and one of the others do both
// times. Nothing else is driven until it has looked: on another board the
// two pins may be anything (on a PaperS3, its card's clock and data-in).
//
// On finding a T5, it puts the expander's outputs as they are to be kept
// while the panel is not in use: the panel's power chip asleep (WAKEUP,
// PWRUP and VCOM_CTRL low), the panel's OE and MODE low, and the rail for a
// radio the Lite does not have off. The levels are set before the pins are
// made outputs, since an expander starts with every output latched high.
// Call it from one task first, before more can ask.
bool IsT5() noexcept;

// The I2C bus, once IsT5() has found a T5; null if it has not.
i2c_master_bus_handle_t T5Bus() noexcept;

// The expander's input port 1, as read now: the user key is bit 2, low
// while it is down. False if it could not be read.
bool ReadT5Keys(std::uint8_t& port1) noexcept;

// The expander's port 1 outputs, which are the panel's: its OE and MODE,
// and the TPS65185's PWRUP, VCOM_CTRL and WAKEUP.
inline constexpr unsigned kT5OutputEnable = 0x01U;  // IO1_0, OE.
inline constexpr unsigned kT5Mode = 0x02U;          // IO1_1, MODE.
inline constexpr unsigned kT5PowerUp = 0x08U;       // IO1_3, PWRUP.
inline constexpr unsigned kT5VcomControl = 0x10U;   // IO1_4, VCOM_CTRL.
inline constexpr unsigned kT5Wakeup = 0x20U;        // IO1_5, WAKEUP.
inline constexpr unsigned kT5PanelOutputs = kT5OutputEnable | kT5Mode | kT5PowerUp | kT5VcomControl | kT5Wakeup;

// Sets the panel's outputs on the expander: the bits of kT5PanelOutputs in
// `outputs` high, the rest low. False if this is not a T5, or the expander
// did not take it.
bool SetT5PanelOutputs(unsigned outputs) noexcept;

// Says on the console what the board has, read and changing nothing: which
// addresses answer on I2C, the expander's ports, the gauge's charge,
// voltage and temperature, the charger's part and state, the clock's
// registers, the touch controller's product, and how much PSRAM there is
// and that it can be written and read back.
void SayT5Board() noexcept;

}  // namespace bn::hw
