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

// Tests how the Metalio E-Ink 4's code finds its board and sets the expander,
// over a model of a board whose bus can lose transfers. The other boards with
// their parts on one I2C bus use the same I2cBoard::DetectOnce(). The firmware
// looks for its board only once in each run, so each search here runs in the
// separate process of a death test.

namespace bn::hw {
namespace {

using test::port::Board;

constexpr unsigned kExpander = 0x20;
constexpr unsigned kClock = 0x51;
// The expander's registers for port 0.
constexpr unsigned kOutputs = 0x02;
constexpr unsigned kConfiguration = 0x06;
// The outputs of port 0 as an earlier firmware may leave them: the amplifier
// (P04) and the main rail (P06) are on, and the power of the panel and the card
// (P05) is off. P00 is high, which connects the USB socket to the chip.
constexpr std::uint8_t kFoundOutputs = 0x51;
// The expected state after the start: P05 is high, and P04 and P06 are low.
constexpr const char* kSet = "found, outputs 21, configuration 8F, 1 bus open, drove nothing early";

// Whether the firmware had driven a pin outside the bus when the test lost its
// last transfer.
bool droveEarly = false;

void SetUpBoard() {
  Board().parts[kExpander].registers = {{kOutputs, kFoundOutputs}, {kConfiguration, std::uint8_t{0xFF}}};
  Board().parts[kClock].registers = {{0x02, std::uint8_t{0x59}}};
}

// Loses `count` transfers, beginning with number `first`. Counts only the
// transfers for which `counts` returns true.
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

// Looks for the board, prints the result, and ends the program.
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
  // A search reads the expander and then the clock, and does this twice.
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

// The linker needs these functions of the board's code, but the tests never use
// them.
void StartBoardClock(const char* /*board*/, i2c_master_bus_handle_t /*bus*/) noexcept {}
core::Power& Metalio4PowerPort() noexcept { std::abort(); }

}  // namespace bn::hw
