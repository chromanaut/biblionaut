#pragma once

#include <driver/i2c_master.h>

#include <cstdint>

// Metalio's E-Ink 4 Plus: the parts of the board that the rest of its code
// shares. Its pins and parts are those of the maker's firmware for the board
// (CloudZao/Metalio-E-INK4-Plus, main/boards/metalio-e-ink4-plus/config.h),
// for the board's hardware version 1.4.
//
// Its parts on I2C (data on GPIO0, clock on GPIO1): a TCA9555 expander
// (0x20), a TPS65185 that makes the panel's voltages (0x68, which answers
// only while it is awake), an FT6336U touch controller (0x38), a BQ27220
// battery gauge (0x55), a CX25601N charger (0x6B), a PCF8563 clock (0x51)
// and an SC7A20H motion sensor (0x19).
//
// The expander's port 0 controls the TPS65185: VCOM_CTRL on P00, PWRUP on
// P01 and WAKEUP on P02, and the TPS65185's PWR_GOOD comes back on P07.
// While WAKEUP is low, the TPS65185 sleeps and its rails are off, so the
// panel has no voltages to drive its pixels. The port's other lines drive
// the vibration motor (P03), the amplifier (P04), the camera's and screen's
// power (P05) and the audio's route (P06). Port 1 reads the volume keys
// (P10, P11) and the power key (P17), resets the touch controller and the
// modem together (P12, low to reset), switches the power of the modem,
// Bluetooth and the amplifier (P14), and carries the pulses that switch the
// board off (P13).
//
// The expander keeps its registers while the processor restarts, so the
// TPS65185 may still be awake when this firmware starts, as the maker's
// firmware or a crash left it.

namespace bn::hw {

// Whether this processor is in a Metalio E-Ink 4 Plus. It detects the board
// on the first call and returns the same result on every later call. It
// looks for the expander and the clock on the board's I2C pins, and the
// board is an E-Ink 4 Plus if both answer plausibly, twice, 2 ms apart.
//
// When it detects the board, it puts the TPS65185 to sleep, so that the
// panel stays without power: it lowers VCOM_CTRL and PWRUP and, if WAKEUP
// was high, waits 50 ms and lowers WAKEUP, as the maker's firmware does
// (the TPS65185's datasheet, section 8.4). It changes no other line of the
// expander. Call it first from one task, before other tasks can call it.
bool IsMetalio4Plus() noexcept;

// The I2C bus, once IsMetalio4Plus() has detected the board; null if it has
// not.
i2c_master_bus_handle_t Metalio4PlusBus() noexcept;

// The TPS65185's lines on the expander's port 0, as bits of the port.
inline constexpr unsigned kTpsVcomControl = 0x01U;  // P00.
inline constexpr unsigned kTpsPowerUp = 0x02U;      // P01.
inline constexpr unsigned kTpsWakeUp = 0x04U;       // P02.

// Sets the TPS65185's three lines to `lines`, a combination of the bits
// above, and leaves the port's other lines as they are. Returns false if the
// board was not detected or the expander did not take the change. Only the
// panel's power (metalio4plus/panel.h) calls it, from one task.
[[nodiscard]] bool SetMetalio4PlusPanelLines(unsigned lines) noexcept;

// The keys on the expander's port 1, as bits of the port: each reads low
// while it is pressed.
inline constexpr unsigned kKeyVolumeUp = 0x01U;    // P10.
inline constexpr unsigned kKeyVolumeDown = 0x02U;  // P11.
inline constexpr unsigned kKeyPower = 0x80U;       // P17.

// Reads the expander's port 1 into `inputs`. Returns false if the board was
// not detected or the expander did not answer. The input's timer
// (metalio4plus/input.cpp) calls it; the driver takes the bus for each
// transfer, so it may run while the panel's task changes port 0.
[[nodiscard]] bool ReadMetalio4PlusKeys(std::uint8_t& inputs) noexcept;

// Connects the USB socket to the USB-Serial-JTAG unit, through which the
// console and flashing pass, or disconnects it: GPIO36, which switches the
// socket, goes high or low, and the unit's pad goes on or off. While no USB
// power is present the socket must be disconnected, or a computer's USB-C
// port does not attach the board when the cable is plugged in again
// (board.cpp, kPinUsbSwitch, explains why). IsMetalio4Plus() connects it
// when it detects the board; after that, only the power port's timer
// (metalio4plus/power.cpp) calls it. Does nothing if the board was not
// detected.
void ConnectMetalio4PlusUsb(bool connect) noexcept;

// For the device's sleep (metalio4plus/power.cpp).
//
// ParkMetalio4PlusForSleep() switches off what the maker's firmware switches
// off for standby: the camera's and the screen's power (P05) and the power
// of the modem, Bluetooth and the amplifier (P14), where the expander drives
// them high, and holds the card's six lines low (HoldMetalio4PlusCardLow()),
// so that nothing reaches the card through them. It may be called again
// while parked. It remembers the expander's outputs as the first call found
// them, which UnparkMetalio4PlusAfterSleep() restores; the
// card's lines stay held until the card bus starts again, as it does after a
// restart. Each returns false if the expander did not take the change.
[[nodiscard]] bool ParkMetalio4PlusForSleep() noexcept;
[[nodiscard]] bool UnparkMetalio4PlusAfterSleep() noexcept;
// Holds the card's lines low, through any sleep and restart, until the card
// bus starts (metalio4plus/card_bus.cpp).
void HoldMetalio4PlusCardLow() noexcept;

// Puts the chip into light sleep until the expander's interrupt line (GPIO2)
// goes low, as it does when any of the expander's inputs changes, such as a
// key pressed or released. First it reads the expander's inputs, which
// releases the line, and waits up to kWakeLineWaitMs for the line to read
// high. Then it reads the keys at once, while the key that woke the chip is
// still down. It does not sleep if the line stays low or ESP-IDF refuses
// the wake source; the result says what happened.
inline constexpr int kWakeLineWaitMs = 600;
struct LightSleepTry {
  bool lineHigh = false;     // The interrupt line read high before the chip slept.
  bool slept = false;        // esp_light_sleep_start() returned ESP_OK.
  int error = -1;            // What it returned (an esp_err_t); -1 where it was not called.
  std::uint32_t causes = 0;  // esp_sleep_get_wakeup_causes() afterward: a bit for each cause.
  bool keysRead = false;
  std::uint8_t keys = 0xFF;  // As ReadMetalio4PlusKeys() returns them.
  // The expander's inputs that read otherwise as the chip woke than just
  // before it slept: bit n for P0n, and bit 8 + n for P1n.
  std::uint16_t changed = 0;
};
[[nodiscard]] LightSleepTry LightSleepUntilExpanderChanges() noexcept;

// Logs to the console what the board has, by reading only and changing
// nothing: which addresses answer on I2C, the expander's registers as the
// firmware found them and as they are now, the TPS65185's control lines,
// the clock's registers, the motion sensor's and the touch controller's
// IDs, the battery as the gauge measures it, the charger's state, the BOOT
// key, and how much PSRAM there is and whether it can be written and read
// back.
void SayMetalio4PlusBoard() noexcept;

}  // namespace bn::hw
