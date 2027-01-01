#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>

#include "stream_fakes.h"

// A model of ESP-IDF and FreeRTOS for panel_tests, which run the panels'
// drivers, the power ports, the front lights, and the Eegoread A4's input on
// the desktop. The headers in this folder replace ESP-IDF's headers, and
// declare only what that code uses.
//
// The model simulates the time. Each task is a thread, but only one runs at a
// time. When it waits, the model runs another task that is ready, or advances
// the time to the next event. So a test's result does not depend on the
// computer's speed. These tests cannot show errors between two cores, which is
// the purpose of thread_tests.
//
// A task that a driver starts never ends, so the objects that it uses must last
// until the program ends.

namespace bn::test::idf {

// The hardware that the drivers control. A test sets the functions that it
// needs, and the model calls them. Without a function, the model uses a
// default: an input is high, a transfer on the SPI bus or the panel's bus
// succeeds, and a transfer on the I2C bus fails.
struct Hardware {
  // The processor changed the level of an output.
  std::function<void(int pin, bool high)> pinChanged;
  // The processor made an output an input again.
  std::function<void(int pin)> pinLetGo;
  // Returns the level of a pin that the processor does not drive.
  std::function<bool(int pin)> pinLevel;
  // Returns the voltage at a channel of the converter, in millivolts, or a
  // negative number to make the reading fail.
  std::function<int(int channel)> converter;
  // Returns whether the converter accepts a channel.
  std::function<bool(int channel)> takesChannel;
  // Whether the chip has a calibration for its converter.
  bool calibrated = true;
  // The processor sent `bytes` on the SPI bus.
  std::function<void(std::span<const std::uint8_t> bytes)> spiSent;
  // The processor reads from the SPI bus. The function fills in `bytes`.
  std::function<void(std::span<std::uint8_t> bytes)> spiRead;
  // Returns whether the next transfer on the SPI bus succeeds.
  std::function<bool()> spiWorks;
  // Returns whether DMA can reach the memory at an address.
  std::function<bool(const void* memory)> dmaReaches;
  // Returns whether ESP-IDF accepts a handler for a pin's interrupt.
  std::function<bool(int pin)> takesHandler;
  // Write and read a register of the part at I2cAddress(). Return false to make
  // the transfer fail.
  std::function<bool(std::uint8_t reg, std::uint8_t value)> i2cWrite;
  std::function<bool(std::uint8_t reg, std::uint8_t& value)> i2cRead;
  // The processor puts a row's codes on the bus of a panel without a
  // controller. Returns the microseconds that the bus needs for the row, or one
  // of the three values below.
  //
  // The bus holds two rows. Like ESP-IDF's driver, it waits for a row to finish
  // if the processor sends a third one, and for every row before it is freed.
  // Only one bus can exist at a time, because these chips have one LCD unit.
  std::function<int(std::span<const std::uint8_t> row)> rowSent;
  // The chip enters deep sleep. The function must end the program.
  std::function<void()> deepSleep;
};
inline constexpr int kRowRefused = -1;      // The bus rejects the row.
inline constexpr int kRowNeverOut = -2;     // The bus never finishes the row, or any row after it.
inline constexpr int kRowNotReported = -3;  // The bus finishes the row, but its interrupt never comes.
Hardware& Hw();

std::uint64_t NowUs();
// Makes the calling task wait, while the model runs everything that is due.
void WaitUs(std::uint64_t us);
// Calls `event` in `us` microseconds, as an interrupt handler.
void After(std::uint64_t us, std::function<void()> event);
// Makes `pin` rise or fall. Calls the handler that a driver has set for it, if
// the pin's interrupt is for that edge.
void Interrupt(int pin, bool rises = true);
// Runs the function of a timer that a driver has started under `name`, as
// ESP-IDF does after each period.
void RunTimer(std::string_view name);
// Ends every row that is still on the bus. Call it at the end of a test that
// used kRowNeverOut or kRowNotReported, so that the driver can free the bus for
// the next test.
void EndRows();
// Returns the level to which the processor last drove `pin`.
bool Driven(int pin);
// Returns whether the processor drives `pin`.
bool IsOutput(int pin);
// Returns whether the bus of a panel without a controller drives `pin`. The
// level that the processor set then has no effect.
bool FollowsBus(int pin);

// Returns the address of the part in the current I2C transfer.
std::uint8_t I2cAddress();

// Returns how many devices the drivers have added to SPI buses.
std::size_t SpiDevices();
// Returns the clock rate of the device in the current or the last transfer.
int SpiClockHz();

// Returns the duty that a channel of the PWM has now. A new duty takes effect
// one period of the PWM after the driver sets it, the longest that it can take.
// It never takes effect if the PWM's timer has stopped by then.
std::uint32_t PwmDuty(int channel = 0);
// Whether the channel accepts changes. A test can set it.
bool& PwmAccepts(int channel = 0);

// The number of AwakeHolds that are held.
int& AwakeHolds();
// The number of times that a driver has woken the loop.
unsigned& LoopWakes();

// Whether the code finds itself on each of these boards. A test sets the one
// for the code that it runs.
bool& InT5();
bool& InPaperS3();
bool& InMetalio4Plus();
bool& InEegoreadA4();
bool& InMetalio4();

// Makes ESP-IDF report a start from power-off, `ranUs` ago.
void StartFromPowerOff(std::uint64_t ranUs);
// Makes ESP-IDF report a restart, as it does at the start of every test
// program.
void StartByRestart();

// Whether a computer is connected to the USB port.
bool& ComputerConnected();

// The firmware's last settings of ESP-IDF's power management. The model never
// sleeps by itself.
struct PowerManagement {
  bool lightSleep = false;
  int slowestMhz = 0;
  int fastestMhz = 0;
};
const PowerManagement& Power();
// Return whether a light sleep that began now would leave these on for the PWM:
// the crystal, and the power domain of an ESP32-S31's low-power pins, whose
// level is otherwise frozen during the sleep.
bool CrystalStaysOn();
bool LowPowerPinsStayOn();
// Returns whether the PWM would continue during a light sleep.
bool PwmGoesOnInSleep();
// Returns whether `pin` stays on in light sleep, because the firmware called
// KeepPinThroughSleep() for it or keeps the pin's PWM on.
bool KeptThroughSleep(int pin);
// Runs the firmware's callbacks for a light sleep of `us` microseconds. If
// `risingPin` is not negative, that pin goes high during the sleep. Returns
// whether the pin woke the chip, which requires that the firmware has enabled
// it.
bool SleepLightly(std::int64_t us, int risingPin = -1);
// Returns whether the firmware's mark says that the chip is in light sleep
// (MarkLightSleep()).
bool MarkedAsleep();
// Returns what the mark said during the last SleepLightly().
bool WasMarkedAsleep();

// The output of the drivers on the USB port.
FakeSink& Serial();

}  // namespace bn::test::idf
