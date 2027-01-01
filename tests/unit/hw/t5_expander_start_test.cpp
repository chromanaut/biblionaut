#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "parts/tps65185.h"
#include "t5/expander_start.h"

namespace {

using bn::hw::Tps65185;
namespace t5 = bn::hw::t5;

// The panel's outputs on port 1, which are all its lines except the three
// inputs.
constexpr unsigned kPanelLines = 0x3BU;
constexpr std::uint8_t kOutputs1 = 0x03;
constexpr std::uint8_t kConfig1 = 0x07;

// A model of the expander. It records which of the panel's lines it drives
// high, and whether any of them ever rose. After `failFrom` writes, the next
// `fails` writes fail.
struct Expander {
  std::array<std::uint8_t, 8> registers{};
  unsigned writes = 0;
  unsigned failFrom = 0;
  unsigned fails = 0;
  unsigned waits = 0;
  bool rose = false;

  unsigned High() const { return unsigned{registers[kOutputs1]} & ~unsigned{registers[kConfig1]} & kPanelLines; }

  bool Write(std::uint8_t reg, std::uint8_t value) {
    const unsigned index = writes++;
    if (index >= failFrom && index < failFrom + fails) {
      return false;
    }
    const unsigned before = High();
    registers.at(reg) = value;
    rose = rose || (High() & ~before) != 0;
    return true;
  }

  bool HoldPanelOff() {
    return t5::HoldPanelOff([this](std::uint8_t reg, std::uint8_t value) { return Write(reg, value); },
                            [this] { ++waits; });
  }
};

// The registers after power-on: every output is high, and every line is an
// input.
constexpr std::array<std::uint8_t, 8> kJustPowered{0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF};
// The registers after a restart during a refresh: the voltages are up, and the
// panel's drivers are on.
constexpr std::array<std::uint8_t, 8> kMidRefresh{0, 0, 0xFF, 0x3B, 0, 0, 0xFF, 0xC4};

TEST(T5ExpanderStart, LowersThePanelsLinesFirstAndThenDrivesThem) {
  for (const auto& found : {kJustPowered, kMidRefresh}) {
    Expander expander{.registers = found};
    EXPECT_TRUE(expander.HoldPanelOff());
    EXPECT_EQ(expander.registers, (std::array<std::uint8_t, 8>{0, 0, 0xFF, 0x00, 0, 0, 0xFF, 0xC4}));
    EXPECT_FALSE(expander.rose);
    EXPECT_EQ(expander.writes, 6U);
    EXPECT_EQ(expander.waits, 0U);
  }
}

TEST(T5ExpanderStart, TakesTheVoltagesDownWhicheverWritesFail) {
  constexpr unsigned kTries = Tps65185::kLowerTries;
  ASSERT_GE(kTries, 2U) << "one lost write must not leave the voltages up";
  for (const auto& found : {kJustPowered, kMidRefresh}) {
    for (unsigned from = 0; from < 6; ++from) {
      for (unsigned fails = 1; fails < 30; ++fails) {
        Expander expander{.registers = found, .failFrom = from, .fails = fails};
        const bool set = expander.HoldPanelOff();
        EXPECT_EQ(set, fails < kTries) << from << ", " << fails;
        EXPECT_FALSE(expander.rose) << from << ", " << fails;
        // The panel's lines stay high only if the expander rejects every write
        // that the board tries.
        if (from > 0 || fails < kTries) {
          EXPECT_EQ(expander.High(), 0U) << from << ", " << fails;
        }
      }
    }
  }
}

}  // namespace
