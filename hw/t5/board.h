#pragma once

#include <driver/i2c_master.h>

#include <array>
#include <cstdint>

// LilyGo's T5 S3 Pro Lite (board H752-01): the parts of the board that the
// rest of the T5's code shares. Its pins and parts follow LilyGo's
// schematic for the board, "T5 E-paper S3 Pro V1.0 24-12-24", and its pin
// map; LilyGo's wiki page for the Lite describes an older board.
//
// Its parts on I2C (GPIO 39 and 40): a PCA9535 expander (0x20), which holds
// the controls of the panel's power chip, the panel's OE and MODE, and the
// user key; the TPS65185 that generates the panel's voltages (0x68), which
// does not answer while asleep; a BQ27220 battery gauge (0x55); a BQ25896
// charger (0x6B); a clock (0x51); and a GT911 touch controller (0x5D or
// 0x14).

namespace bn::hw {

// Whether this processor is in a T5. It detects the board on the first call
// and returns the same result on every later call. It looks twice, 2 ms
// apart, for the expander, the gauge and the charger, each of which must
// return a plausible value, and the board is a T5 if the expander and one of
// the others do so both times. It drives nothing else until it has looked:
// on another board the two pins may be anything (on a PaperS3, its card's
// clock and data-in).
//
// When it detects a T5, it sets the expander's outputs to the state they
// keep while the panel is not in use: the panel's power chip asleep (WAKEUP,
// PWRUP and VCOM_CTRL low), the panel's OE and MODE low, and the rail for a
// radio, which the Lite does not have, off. It sets the levels before it
// makes the pins outputs, since an expander starts with every output latched
// high (t5/expander_start.h). From then on, a crash while any of the panel's
// outputs is high lowers them before the firmware restarts. Call it first
// from one task, before other tasks can call it.
bool IsT5() noexcept;

// The I2C bus, once IsT5() has detected a T5; null if it has not.
i2c_master_bus_handle_t T5Bus() noexcept;

// The addresses at which the touch controller may answer, in the order in
// which the input and the startup report try them (parts/gt911.h).
inline constexpr std::array<std::uint8_t, 2> kT5TouchAddresses = {0x5D, 0x14};

// Reads the expander's input port 1 now: the user key is bit 2, low while it
// is down. Returns false if the port could not be read.
bool ReadT5Keys(std::uint8_t& port1) noexcept;

// The expander's port 1 outputs, which are the panel's: its OE and MODE,
// and the TPS65185's PWRUP, VCOM_CTRL and WAKEUP.
inline constexpr unsigned kT5OutputEnable = 0x01U;  // IO1_0, OE.
inline constexpr unsigned kT5Mode = 0x02U;          // IO1_1, MODE.
inline constexpr unsigned kT5PowerUp = 0x08U;       // IO1_3, PWRUP.
inline constexpr unsigned kT5VcomControl = 0x10U;   // IO1_4, VCOM_CTRL.
inline constexpr unsigned kT5Wakeup = 0x20U;        // IO1_5, WAKEUP.
inline constexpr unsigned kT5PanelOutputs = kT5OutputEnable | kT5Mode | kT5PowerUp | kT5VcomControl | kT5Wakeup;

// Sets the panel's outputs on the expander: the bits of kT5PanelOutputs that
// are set in `outputs` high, the rest low. Returns false if this is not a
// T5, or if the expander did not accept the write.
bool SetT5PanelOutputs(unsigned outputs) noexcept;

// Logs to the console what the board has, by reading only and changing
// nothing: which addresses answer on I2C, the expander's ports, the gauge's
// charge, voltage and temperature, the capacity its settings give the
// battery, the charges it counts and its status, the charger's part and
// state, the clock's registers, the touch controller's product, and how
// much PSRAM there is and whether it can be written and read back.
void SayT5Board() noexcept;

}  // namespace bn::hw
