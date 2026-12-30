#include <driver/i2c_master.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "core/power.h"
#include "esp32/board_clock.h"
#include "esp32/i2c_board.h"
#include "metalio4/board.h"
#include "metalio4/power.h"
#include "port_model.h"

// How the Metalio E-Ink 4 finds its board and sets its expander, compiled as
// the firmware compiles it, over a model of the board whose bus can lose
// transfers. The other boards that have their parts on one I2C bus find
// theirs through the same I2cBoard::DetectOnce(). The firmware looks for its
// board once in each run, so each look here runs in a process of its own, a
// death test's.

namespace bn::hw {
namespace {

using test::port::Board;

constexpr unsigned kExpander = 0x20;
constexpr unsigned kClock = 0x51;
// The expander's registers of port 0.
constexpr unsigned kOutputs = 0x02;
constexpr unsigned kConfiguration = 0x06;
// Port 0 as a firmware may leave it: the amplifier (P04) and the main rail
// (P06) on, the power of the panel and the card (P05) off, and P00 high, where
// the USB socket reaches the chip.
constexpr std::uint8_t kFoundOutputs = 0x51;
// Port 0 as the start sets it, with only P05 of the three high.
constexpr const char* kSet = "found, outputs 21, configuration 8F, 1 bus open, drove nothing early";

// Whether the firmware drove another pin than the bus's before it had made its
// last transfer that a test lost.
bool droveEarly = false;

void SetUpBoard() {
  Board().parts[kExpander].registers = {{kOutputs, kFoundOutputs}, {kConfiguration, std::uint8_t{0xFF}}};
  Board().parts[kClock].registers = {{0x02, std::uint8_t{0x59}}};
}

// Loses `count` transfers from number `first` on, of those that `counts`
// chooses.
template <typename Counts>
void Lose(int first, int count, Counts counts) {
  Board().loses = [first, count, counts, seen = 0](unsigned address, bool write) mutable {
    if (!counts(address, write)) {
      return false;
    }
    const int number = seen++;
    const bool lost = number >= first && number < first + count;
    droveEarly = droveEarly || (lost && !write && !Board().drivenPins.empty());
    return lost;
  };
}

// Looks for the board, and prints what came of it.
[[noreturn]] void LookForTheBoard() {
  const bool found = kMetalio4Board.Found();
  test::port::Part& expander = Board().parts[kExpander];
  (void)std::fprintf(
      stderr,
      "%s, outputs %02X, configuration %02X, %d bus open, %s; %d clocks, %d needed; %d transfers; pins %zu; %s\n",
      found ? "found" : "missing", unsigned{expander.registers[kOutputs]}, unsigned{expander.registers[kConfiguration]},
      Board().openBuses, droveEarly ? "drove a pin early" : "drove nothing early", Board().clocksWithDataHigh,
      Board().clocksToFreeData, Board().transfers[kExpander], Board().drivenPins.size(),
      Board().console.empty() ? "logged nothing" : Board().console.c_str());
  std::_Exit(0);
}

constexpr auto kReads = [](unsigned /*address*/, bool write) { return !write; };
constexpr auto kWrites = [](unsigned address, bool write) { return address == kExpander && write; };

TEST(Metalio4StartDeathTest, FindsTheBoardWhicheverTransferOfALookFails) {
  // Each look reads the expander and then the clock, and looks twice.
  for (int lost = 0; lost < 4; ++lost) {
    SCOPED_TRACE(lost);
    EXPECT_EXIT(
        {
          SetUpBoard();
          Lose(lost, 1, kReads);
          LookForTheBoard();
        },
        ::testing::ExitedWithCode(0), kSet);
  }
}

TEST(Metalio4StartDeathTest, FindsTheBoardWhenEveryTransferOfTheFirstLooksFails) {
  EXPECT_EXIT(
      {
        SetUpBoard();
        Lose(0, I2cBoard::kMoreProbes, kReads);
        LookForTheBoard();
      },
      ::testing::ExitedWithCode(0), kSet);
}

TEST(Metalio4StartDeathTest, FreesABusThatAPartHoldsAndSendsNoClockMore) {
  for (int needed = 1; needed <= 9; ++needed) {
    SCOPED_TRACE(needed);
    EXPECT_EXIT(
        {
          SetUpBoard();
          Board().clocksToFreeData = needed;
          LookForTheBoard();
        },
        ::testing::ExitedWithCode(0), std::string(kSet) + "; 0 clocks, 0 needed");
  }
}

TEST(Metalio4StartDeathTest, DrivesNothingAndClosesTheBusOnAnotherBoard) {
  EXPECT_EXIT(
      {
        SetUpBoard();
        Board().parts[kExpander].answers = false;
        LookForTheBoard();
      },
      ::testing::ExitedWithCode(0),
      "missing, outputs 51, configuration FF, 0 bus open, drove nothing early; 0 clocks, 0 needed; 4 transfers; pins "
      "0");
}

TEST(Metalio4StartDeathTest, SwitchesThePanelAndTheCardOnWhenTheExpanderLosesChanges) {
  for (const int lost : {0, 1, 2}) {
    SCOPED_TRACE(lost);
    EXPECT_EXIT(
        {
          SetUpBoard();
          Lose(0, lost, kWrites);
          LookForTheBoard();
        },
        ::testing::ExitedWithCode(0), std::string(kSet) + ".*; logged nothing");
  }
}

TEST(Metalio4StartDeathTest, LogsThatTheExpanderRejectedTheChange) {
  EXPECT_EXIT(
      {
        SetUpBoard();
        Lose(0, 1'000, kWrites);
        LookForTheBoard();
      },
      ::testing::ExitedWithCode(0),
      "found, outputs 51.*Metalio 4: the expander rejected the settings for the power of the panel and the card");
}

}  // namespace

// The parts of the board's startup report that these tests do not run.
void StartBoardClock(const char* /*board*/, i2c_master_bus_handle_t /*bus*/) noexcept {}
core::Power& Metalio4PowerPort() noexcept { std::abort(); }

}  // namespace bn::hw
