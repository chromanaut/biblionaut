#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>

#include "stream_fakes.h"

// The part of ESP-IDF that the panels' drivers, the power ports and front
// lights of the boards that sleep lightly, and the Eegoread A4's input call, for
// the desktop tests that compile them as the firmware does (panel_tests in
// tests/CMakeLists.txt). The headers beside this one stand in for ESP-IDF's,
// and declare only what that code names.
//
// Time is a number that the model counts up. Tasks are threads, but only one
// runs at a time, and it runs until it waits: the model then runs a task that
// is ready, or counts the time up to the next thing due. So a test's result
// does not depend on the computer. It also means that these tests prove
// nothing about two cores (thread_tests does that).
//
// A task that a driver starts never ends, so what it uses must live until the
// program does.

namespace bn::test::idf {

// What the test puts behind the drivers. Each does nothing until it is set.
struct Hardware {
  // A pin that the processor drives has changed.
  std::function<void(int pin, bool high)> pinChanged;
  // A pin that the processor drove is an input again.
  std::function<void(int pin)> pinLetGo;
  // The level of a pin that something else drives.
  std::function<bool(int pin)> pinLevel;
  // The voltage at a channel of the converter, in millivolts, or a negative
  // number for a reading that fails.
  std::function<int(int channel)> converter;
  // Bytes on the SPI bus: those that the processor sends, and those that it
  // reads, for the test to fill in.
  std::function<void(std::span<const std::uint8_t> bytes)> spiSent;
  std::function<void(std::span<std::uint8_t> bytes)> spiRead;
  // Whether the next transfer on the SPI bus works.
  std::function<bool()> spiWorks;
  // Whether DMA can reach the memory at an address.
  std::function<bool(const void* memory)> dmaReaches;
  // Whether ESP-IDF accepts a handler for a pin's interrupt.
  std::function<bool(int pin)> takesHandler;
  // The registers of the parts on the I2C bus. I2cAddress() says which part
  // the transfer is for.
  std::function<bool(std::uint8_t reg, std::uint8_t value)> i2cWrite;
  std::function<bool(std::uint8_t reg, std::uint8_t& value)> i2cRead;
  // A row's codes on the bus of a panel with no controller. Returns how many
  // microseconds the row takes to go out, once the rows before it have, or
  // one of the three values below. The bus holds two rows; given a third, or
  // freed, it waits for as long as they take, as ESP-IDF's does. There is one
  // bus at a time, because these chips have one LCD unit: while a bus exists,
  // making another fails.
  std::function<int(std::span<const std::uint8_t> row)> rowSent;
  // The chip goes into its deepest sleep, from which nothing returns: the
  // function must end the program.
  std::function<void()> deepSleep;
};
inline constexpr int kRowRefused = -1;      // The bus does not accept it.
inline constexpr int kRowNeverOut = -2;     // It never goes out, nor does any after it.
inline constexpr int kRowNotReported = -3;  // It goes out, but its interrupt never comes.
Hardware& Hw();

std::uint64_t NowUs();
// Runs whatever is due while the calling task waits.
void WaitUs(std::uint64_t us);
// Calls `event` in `us` microseconds, as an interrupt handler.
void After(std::uint64_t us, std::function<void()> event);
// `pin` rises, or falls: calls the handler that a driver gave it, if its
// interrupt is for that edge now.
void Interrupt(int pin, bool rises = true);
// Runs the function of the timer that a driver has made and started as `name`,
// as ESP-IDF does each time the timer's period is over.
void RunTimer(std::string_view name);
// Ends every row that is still on the bus, also one that never goes out or is
// never reported. A test whose bus has such a row calls this at its end, so
// that the driver can free the bus for the next test.
void EndRows();
// The level that the processor last drove `pin` to, and whether it drives it.
bool Driven(int pin);
bool IsOutput(int pin);
// Whether the bus of a panel with no controller drives `pin`, whatever level
// the processor gave it.
bool FollowsBus(int pin);

// The address of the part that the I2C transfer in progress is for.
std::uint8_t I2cAddress();

// How many devices the drivers have added to SPI buses, and the clock rate of
// the one that the transfer in progress, or the last one, belongs to.
std::size_t SpiDevices();
int SpiClockHz();

// The duty that a channel of the PWM puts out now. A new one takes effect one
// period of the PWM after the driver gives it, the longest that the next
// period can take to begin, and never if the PWM's timer has stopped by then.
// PwmAccepts() says whether the channel accepts the next changes.
std::uint32_t PwmDuty(int channel = 0);
bool& PwmAccepts(int channel = 0);

// How many AwakeHolds are held, and how often a driver has woken the loop.
int& AwakeHolds();
unsigned& LoopWakes();

// Whether the processor is in each of these boards, for a test of that board's
// code.
bool& InT5();
bool& InPaperS3();
bool& InMetalio4Plus();
bool& InEegoreadA4();
bool& InMetalio4();

// How the chip started, as ESP-IDF reports it: from power-off, since when it has
// run for `ranUs`, or by a restart, as at the start of every test program.
void StartFromPowerOff(std::uint64_t ranUs);
void StartByRestart();

// Whether a computer is at the other end of the USB cable.
bool& ComputerConnected();

// What the firmware last gave ESP-IDF's power management. The model never
// sleeps by itself.
struct PowerManagement {
  bool lightSleep = false;
  int slowestMhz = 0;
  int fastestMhz = 0;
};
const PowerManagement& Power();
// What a light sleep that began now would leave on for the PWM: the crystal,
// and the power domain of the pins that an ESP32-S31 otherwise holds as they
// are; and whether the PWM would go on during it.
bool CrystalStaysOn();
bool LowPowerPinsStayOn();
bool PwmGoesOnInSleep();
// Whether the firmware has exempted `pin` from being switched off in light
// sleep.
bool KeptThroughSleep(int pin);
// Calls what the firmware has registered, as ESP-IDF does around a light sleep
// of `us` microseconds. `risingPin`, if it is one, goes high during the sleep.
// Returns whether that woke the chip, which it does only if the firmware has
// asked for it.
bool SleepLightly(std::int64_t us, int risingPin = -1);
// Whether the firmware's mark says that the chip is in light sleep, and
// whether it said so during the last SleepLightly().
bool MarkedAsleep();
bool WasMarkedAsleep();

// What the drivers have sent on the USB port.
FakeSink& Serial();

}  // namespace bn::test::idf
