#include "parts/ds1307.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <vector>

#include "clock_chip.h"
#include "core/date_time.h"
#include "core/wall_clock.h"

namespace {

using bn::core::DateTime;
using bn::core::WallClockStatus;
using bn::hw::Ds1307;
using bn::test::ClockChip;
using Time = std::expected<DateTime, WallClockStatus>;

constexpr DateTime kEarliest = {.year = 2026, .month = 12, .day = 1};
// A Thursday, which is day 5 for these chips because Sunday is day 1.
constexpr DateTime kTime = {.year = 2026, .month = 12, .day = 24, .hour = 13, .minute = 45, .second = 9};
constexpr std::array<std::uint8_t, 7> kTimeRegs = {0x09, 0x45, 0x13, 0x05, 0x24, 0x12, 0x26};

constexpr std::size_t kDs1307Registers = 64;
constexpr std::size_t kDs3231Registers = 19;
constexpr std::size_t kM41t00sRegisters = 8;
constexpr std::size_t kPcf8523Registers = 20;

ClockChip SetDs1307() {
  ClockChip chip(kDs1307Registers);
  std::ranges::copy(kTimeRegs, chip.regs.begin());
  chip.regs[7] = 0x03;
  return chip;
}

// Returns a DS3231 with the time set and its flag clear, and its other
// registers as they are after power-on.
ClockChip SetDs3231() {
  ClockChip chip(kDs3231Registers);
  std::ranges::copy(kTimeRegs, chip.regs.begin());
  chip.regs[0x0E] = 0x1C;
  chip.regs[0x0F] = 0x08;
  chip.regs[0x11] = 0x17;
  chip.regs[0x12] = 0x40;
  return chip;
}

TEST(Ds1307, TellsTheChipsApartWithoutWritingToThem) {
  struct Case {
    ClockChip chip;
    Ds1307::Chip found;
  };
  ClockChip m41t00s(kM41t00sRegisters);
  std::ranges::copy(kTimeRegs, m41t00s.regs.begin());
  // A PCF8523's time begins at register 3.
  ClockChip pcf8523(kPcf8523Registers);
  std::ranges::copy(kTimeRegs, pcf8523.regs.begin() + 3);
  for (Case& each : std::vector<Case>{{SetDs1307(), Ds1307::Chip::kDs1307},
                                      {SetDs3231(), Ds1307::Chip::kDs3231},
                                      {m41t00s, Ds1307::Chip::kDs1307},
                                      {pcf8523, Ds1307::Chip::kUnknown}}) {
    Ds1307 clock(each.chip, kEarliest);
    EXPECT_EQ(clock.Found(), Ds1307::Chip::kUnknown);
    EXPECT_EQ(clock.Start(), each.found != Ds1307::Chip::kUnknown) << Ds1307::ChipName(each.found);
    EXPECT_STREQ(Ds1307::ChipName(clock.Found()), Ds1307::ChipName(each.found));
    EXPECT_TRUE(each.chip.writes.empty());
  }
}

TEST(Ds1307, TakesAStoppedClockWithEmptyMemoryForADs1307) {
  // The seconds are those that an X3's clock returned. Every other register is
  // zero.
  ClockChip chip(kDs1307Registers);
  chip.regs[0] = 0x80;
  Ds1307 clock(chip, kEarliest);
  EXPECT_TRUE(clock.Start());
  EXPECT_EQ(clock.Found(), Ds1307::Chip::kDs1307);
  EXPECT_EQ(clock.Read(), Time(std::unexpect, WallClockStatus::kNotSet));
}

TEST(Ds1307, KnowsAChipWhoseClockMovesOnDuringEitherLook) {
  for (const int look : {1, 2}) {
    ClockChip ds3231 = SetDs3231();
    ds3231.tickRead = look;
    Ds1307 clock(ds3231, kEarliest);
    EXPECT_TRUE(clock.Start()) << "look " << look;
    EXPECT_EQ(clock.Found(), Ds1307::Chip::kDs3231) << "look " << look;

    // A chip that the driver does not support stays unknown.
    ClockChip pcf8523(kPcf8523Registers);
    std::ranges::copy(kTimeRegs, pcf8523.regs.begin() + 3);
    pcf8523.tickRead = look;
    Ds1307 other(pcf8523, kEarliest);
    EXPECT_FALSE(other.Start()) << "look " << look;
  }
}

TEST(Ds1307, ReadsAndWritesNothingUntilItKnowsTheChip) {
  ClockChip chip = SetDs1307();
  Ds1307 clock(chip, kEarliest);
  EXPECT_EQ(clock.Read(), Time(std::unexpect, WallClockStatus::kNoAnswer));
  EXPECT_EQ(clock.Set(kTime), WallClockStatus::kNoAnswer);
  EXPECT_EQ(chip.reads, 0);
  EXPECT_TRUE(chip.writes.empty());

  chip.silent = true;
  EXPECT_FALSE(clock.Start());
  chip.silent = false;
  EXPECT_TRUE(clock.Start());
  EXPECT_EQ(clock.Read(), Time(kTime));
}

TEST(Ds1307, SaysThatAClockWithAnyOfItsFlagsIsNotSet) {
  struct Case {
    std::size_t reg;
    std::uint8_t bit;
  };
  // A stopped clock, a failed crystal, and a clock with twelve-hour times.
  for (const Case& flag : {Case{0, 0x80}, Case{1, 0x80}, Case{2, 0x40}}) {
    ClockChip chip = SetDs1307();
    Ds1307 clock(chip, kEarliest);
    ASSERT_TRUE(clock.Start());
    EXPECT_EQ(clock.Read(), Time(kTime));
    chip.regs[flag.reg] |= flag.bit;
    EXPECT_EQ(clock.Read(), Time(std::unexpect, WallClockStatus::kNotSet)) << "register " << flag.reg;
  }
}

TEST(Ds1307, ReadsADs3231sFlagAndNotADs1307sMemoryInItsPlace) {
  ClockChip precise = SetDs3231();
  Ds1307 clock(precise, kEarliest);
  ASSERT_TRUE(clock.Start());
  EXPECT_EQ(clock.Read(), Time(kTime));
  precise.regs[0x0F] |= 0x80U;
  EXPECT_EQ(clock.Read(), Time(std::unexpect, WallClockStatus::kNotSet));

  ClockChip simple = SetDs1307();
  simple.regs[0x0F] = 0x80;
  Ds1307 other(simple, kEarliest);
  ASSERT_TRUE(other.Start());
  EXPECT_EQ(other.Read(), Time(kTime));
}

TEST(Ds1307, StartsAStoppedClockWhenItSetsTheTime) {
  ClockChip chip(kDs1307Registers);
  chip.regs[0] = 0x80;
  chip.regs[1] = 0x80;
  Ds1307 clock(chip, kEarliest);
  ASSERT_TRUE(clock.Start());
  EXPECT_EQ(clock.Set(kTime), WallClockStatus::kOk);
  // The driver writes only the time, because it does not use a DS1307's other
  // registers.
  EXPECT_EQ(chip.writes, (std::vector<ClockChip::Written>{{.reg = 0, .bytes = {kTimeRegs.begin(), kTimeRegs.end()}}}));
  EXPECT_EQ(clock.Read(), Time(kTime));
}

TEST(Ds1307, ClearsADs3231sFlagWhenItSetsTheTime) {
  ClockChip chip = SetDs3231();
  chip.regs[0x0E] = 0x9F;
  chip.regs[0x0F] = 0x8B;
  Ds1307 clock(chip, kEarliest);
  ASSERT_TRUE(clock.Start());
  EXPECT_EQ(clock.Set(kTime), WallClockStatus::kOk);
  EXPECT_EQ(chip.writes, (std::vector<ClockChip::Written>{{.reg = 0, .bytes = {kTimeRegs.begin(), kTimeRegs.end()}},
                                                          {.reg = 0x0E, .bytes = {0x04, 0x00}}}));
  EXPECT_EQ(clock.Read(), Time(kTime));
}

TEST(Ds1307, WritesSundayAsTheFirstDayAndSaturdayAsTheSeventh) {
  ClockChip chip = SetDs1307();
  Ds1307 clock(chip, kEarliest);
  ASSERT_TRUE(clock.Start());
  EXPECT_EQ(clock.Set({.year = 2026, .month = 12, .day = 26}), WallClockStatus::kOk);
  EXPECT_EQ(chip.regs[3], 7);
  EXPECT_EQ(clock.Set({.year = 2026, .month = 12, .day = 27}), WallClockStatus::kOk);
  EXPECT_EQ(chip.regs[3], 1);
}

}  // namespace
