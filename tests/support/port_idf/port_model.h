#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "stream_fakes.h"

// A board as its power port and its input see it: the parts on its I2C bus,
// its pins, its timers and its clock. The headers beside this one stand in for
// the parts of ESP-IDF that those ports call, and port_model.cpp implements
// them over this model. Every board is found.
//
// Time is a number that only Pass() and vTaskDelay() move. The timers run as
// it moves, in the caller, so the model has one thread and shows nothing
// about two cores.

namespace bn::test::port {

// A part on the bus. A register that nothing has set reads 0, and a write
// sets the registers from its first byte on, one after another.
struct Part {
  bool answers = true;
  std::map<unsigned, std::uint8_t> registers;

  void SetWord(unsigned reg, int value);  // Two bytes, low byte first.
};

struct Model {
  std::int64_t nowUs = 1'000'000;
  std::map<unsigned, Part> parts;            // By address. Any other address does not answer.
  std::map<unsigned, int> transfers;         // How many each address has been sent, answered or not.
  std::map<int, int> pins;                   // The level of each pin, high where it is not named.
  std::array<std::uint8_t, 6> factoryMac{};  // The address in the chip.
  int awakeHolds = 0;                        // How many parts of the code keep the chip awake.
  bool computerConnected = false;            // A computer is at the other end of the USB cable.
  std::string console;                       // What the ROM's printf has written.
  FakeSink serial;                           // What the USB port has been given.
  int timersRunning = 0;                     // Not 0 while a timer's callback runs.
  std::function<void()> onBusFromTimer;      // Runs at each transfer that a timer's callback makes.
  std::vector<std::string> events;           // What a test notes. A restart prints it.
};

Model& Board();

// Lets `us` pass: runs each timer and each At() when it is due.
void Pass(std::int64_t us);
// Runs `what` once, `us` from now.
void At(std::int64_t us, std::function<void()> what);

void Note(const std::string& event);

// Reports a transfer that a board's own code makes, as the stand-ins do for
// those of ESP-IDF's driver.
void OnBus();

}  // namespace bn::test::port
