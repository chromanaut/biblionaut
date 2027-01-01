#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "stream_fakes.h"

// A model of a board for the tests of the power ports, of the input, and of the
// Metalio E-Ink 4's start: the parts on the board's I2C bus, its pins, its
// timers, and its clock. The headers in this folder replace ESP-IDF's headers,
// and port_model.cpp implements them with this model. The code under test
// always finds its board, except that the E-Ink 4's code looks for the board's
// parts in the model.
//
// Only Pass() and the delays advance the time. They run the timers that are
// due, in the caller's thread. The model has one thread, so these tests cannot
// show errors between two cores.

namespace bn::test::port {

// A part on the bus. A register that nobody has set reads as 0. A write begins
// with the address of a register, and the other bytes go to that register and
// the ones after it.
struct Part {
  bool answers = true;
  std::map<unsigned, std::uint8_t> registers;

  void SetWord(unsigned reg, int value);  // Two bytes, low byte first.
};

struct Model {
  std::int64_t nowUs = 1'000'000;
  std::map<unsigned, Part> parts;     // By address. Any other address does not answer.
  std::map<unsigned, int> transfers;  // The number of transfers to each address, with or without an answer.
  // Returns whether the bus loses a transfer. The part then neither acts nor
  // answers.
  std::function<bool(unsigned address, bool write)> loses;
  // The number of clocks after which a part releases the data line. Every
  // transfer fails until then.
  int clocksToFreeData = 0;
  int clocksWithDataHigh = 0;                // The number of clocks that code sent by hand with the data line high.
  int openBuses = 0;                         // The number of I2C buses that the driver has made and not freed.
  std::map<int, int> pins;                   // The level of each pin. A pin that is not in the map is high.
  std::set<int> drivenPins;                  // The pins that code has driven, except those of the I2C bus.
  std::array<std::uint8_t, 6> factoryMac{};  // The MAC address in the chip's eFuses.
  int awakeHolds = 0;                        // The number of AwakeHolds that are held.
  bool computerConnected = false;            // Whether a computer is connected to the USB port.
  std::string console;                       // The output of the ROM's printf.
  FakeSink serial;                           // The output of the USB port.
  int timersRunning = 0;                     // Not 0 while a timer's callback runs.
  std::function<void()> onBusFromTimer;      // Runs at each transfer that a timer's callback makes.
  std::vector<std::string> events;           // The events that a test has noted. esp_restart() prints them.
};

Model& Board();

// Advances the time by `us`, and runs each timer and each At() when it is due.
void Pass(std::int64_t us);
// Runs `what` once, `us` from now.
void At(std::int64_t us, std::function<void()> what);

void Note(const std::string& event);

// Runs onBusFromTimer if a timer's callback is running. A test calls this for a
// transfer that does not go through ESP-IDF's driver.
void OnBus();

}  // namespace bn::test::port
