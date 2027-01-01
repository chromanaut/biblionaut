#include "parts/pcf8563.h"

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
using bn::hw::Pcf8563;
using bn::test::ClockChip;
using Time = std::expected<DateTime, WallClockStatus>;

constexpr std::size_t kRegisters = 16;
constexpr DateTime kEarliest = {.year = 2026, .month = 12, .day = 1};
// A Thursday.
constexpr DateTime kTime = {.year = 2026, .month = 12, .day = 24, .hour = 13, .minute = 45, .second = 9};

void Load(ClockChip& chip, const std::array<std::uint8_t, kRegisters>& regs) {
  std::ranges::copy(regs, chip.regs.begin());
}

// Returns a chip that holds kTime, with its other functions off.
ClockChip SetChip() {
  ClockChip chip(kRegisters);
  Load(chip, {0x00, 0x00, 0x09, 0x45, 0x13, 0x24, 0x04, 0x12, 0x26, 0x80, 0x80, 0x80, 0x80, 0x00, 0x03, 0x00});
  return chip;
}

TEST(Pcf8563, ReadsTheTimeInOneTransfer) {
  ClockChip chip = SetChip();
  Pcf8563 clock(chip, kEarliest);
  EXPECT_EQ(clock.Read(), Time(kTime));
  EXPECT_EQ(chip.reads, 1);
  EXPECT_TRUE(chip.writes.empty());
}

TEST(Pcf8563, IgnoresTheBitsThatAreNotPartOfANumber) {
  ClockChip chip = SetChip();
  // Set every unused bit of the time's registers, and the century bit.
  chip.regs[3] |= 0x80U;
  chip.regs[4] |= 0xC0U;
  chip.regs[5] |= 0xC0U;
  chip.regs[6] = 0xFF;
  chip.regs[7] |= 0xE0U;
  Pcf8563 clock(chip, kEarliest);
  EXPECT_EQ(clock.Read(), Time(kTime));
}

TEST(Pcf8563, SaysThatAClockThatLostItsPowerIsNotSet) {
  ClockChip chip = SetChip();
  chip.regs[2] |= 0x80U;
  Pcf8563 clock(chip, kEarliest);
  EXPECT_EQ(clock.Read(), Time(std::unexpect, WallClockStatus::kNotSet));
}

TEST(Pcf8563, SaysThatAClockThatDoesNotCountIsNotSet) {
  for (const std::uint8_t control : std::array<std::uint8_t, 2>{0x20, 0x80}) {
    ClockChip chip = SetChip();
    chip.regs[0] = control;
    Pcf8563 clock(chip, kEarliest);
    EXPECT_EQ(clock.Read(), Time(std::unexpect, WallClockStatus::kNotSet)) << int{control};
  }
}

TEST(Pcf8563, BelievesNoTimeFromBeforeTheEarliestEvenWithTheFlagClear) {
  // A T5's clock returned these registers: its flag is clear, but its time is
  // wrong.
  ClockChip chip(kRegisters);
  Load(chip, {0x00, 0x00, 0x14, 0x32, 0x02, 0x23, 0x04, 0x01, 0x25, 0x80, 0x80, 0x80, 0x80, 0x80, 0x03, 0x00});
  Pcf8563 clock(chip, kEarliest);
  EXPECT_EQ(clock.Read(), Time(std::unexpect, WallClockStatus::kNotSet));

  Pcf8563 lenient(chip, {.year = 2025, .month = 1, .day = 1});
  EXPECT_EQ(lenient.Read(), Time(DateTime{.year = 2025, .month = 1, .day = 23, .hour = 2, .minute = 32, .second = 14}));

  ClockChip atEarliest = SetChip();
  Pcf8563 exact(atEarliest, kTime);
  EXPECT_EQ(exact.Read(), Time(kTime));
}

TEST(Pcf8563, RejectsRegistersThatHoldNoTime) {
  struct Case {
    std::size_t reg;
    std::uint8_t value;
  };
  for (const Case& wrong : {Case{2, 0x0A}, Case{2, 0x60}, Case{3, 0x4F}, Case{4, 0x24}, Case{5, 0x00}, Case{5, 0x32},
                            Case{7, 0x00}, Case{7, 0x13}, Case{8, 0xA0}, Case{8, 0x0B}}) {
    ClockChip chip = SetChip();
    chip.regs[wrong.reg] = wrong.value;
    Pcf8563 clock(chip, kEarliest);
    EXPECT_EQ(clock.Read(), Time(std::unexpect, WallClockStatus::kNotSet))
        << "register " << wrong.reg << " at " << int{wrong.value};
  }
}

TEST(Pcf8563, ReportsAChipThatDoesNotAnswer) {
  ClockChip chip = SetChip();
  chip.silent = true;
  Pcf8563 clock(chip, kEarliest);
  EXPECT_FALSE(clock.Start());
  EXPECT_EQ(clock.Read(), Time(std::unexpect, WallClockStatus::kNoAnswer));
  EXPECT_EQ(clock.Set(kTime), WallClockStatus::kNoAnswer);
}

TEST(Pcf8563, SetsTheTimeInOneTransferAndClearsTheFlag) {
  ClockChip chip(kRegisters);
  // The chip's registers after power-on: the override is on, the flag is set,
  // and there is no date.
  Load(chip, {0x08, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x80, 0x80, 0x80, 0x80, 0x03, 0x00});
  Pcf8563 clock(chip, kEarliest);
  EXPECT_EQ(clock.Read(), Time(std::unexpect, WallClockStatus::kNotSet));
  EXPECT_EQ(clock.Set(kTime), WallClockStatus::kOk);
  // The weekday is 4, because Sunday is 0 for this chip.
  EXPECT_EQ(
      chip.writes,
      (std::vector<ClockChip::Written>{{.reg = 0, .bytes = {0x00, 0x00, 0x09, 0x45, 0x13, 0x24, 0x04, 0x12, 0x26}}}));
  EXPECT_EQ(clock.Read(), Time(kTime));
}

TEST(Pcf8563, WritesNothingForATimeThatItWouldNotShow) {
  ClockChip chip = SetChip();
  Pcf8563 clock(chip, kEarliest);
  EXPECT_EQ(clock.Set({.year = 2026, .month = 11, .day = 30, .hour = 23, .minute = 59, .second = 59}),
            WallClockStatus::kBadTime);
  EXPECT_EQ(clock.Set({.year = 2027, .month = 2, .day = 29}), WallClockStatus::kBadTime);
  EXPECT_TRUE(chip.writes.empty());
  EXPECT_EQ(clock.Earliest(), kEarliest);
  EXPECT_EQ(clock.Set(kEarliest), WallClockStatus::kOk);
}

TEST(Pcf8563, NoticesAChipThatDoesNotKeepTheTime) {
  // The chip returns a valid time, but not the one that the driver wrote.
  ClockChip chip = SetChip();
  chip.keeps = false;
  Pcf8563 clock(chip, kEarliest);
  EXPECT_EQ(clock.Set({.year = 2026, .month = 12, .day = 25}), WallClockStatus::kNotSet);
  // The driver accepts a time one second later, because the clock counts, but
  // not one that is two seconds later.
  DateTime before = kTime;
  before.second = 8;
  EXPECT_EQ(clock.Set(before), WallClockStatus::kOk);
  before.second = 7;
  EXPECT_EQ(clock.Set(before), WallClockStatus::kNotSet);
  DateTime after = kTime;
  after.second = 10;
  EXPECT_EQ(clock.Set(after), WallClockStatus::kNotSet);
}

TEST(Pcf8563, SwitchesOffWhatNothingUsesAndLeavesTheTime) {
  ClockChip chip = SetChip();
  chip.regs[1] = 0x1F;  // Both interrupts are on, and both flags are set.
  chip.regs[0x0D] = 0x80;
  chip.regs[0x0E] = 0x82;
  const auto before = chip.regs;
  Pcf8563 clock(chip, kEarliest);
  EXPECT_TRUE(clock.Start());
  EXPECT_EQ(chip.regs[1], 0x00);
  EXPECT_EQ(chip.regs[0x0D], 0x00);
  EXPECT_EQ(chip.regs[0x0E], 0x03);
  EXPECT_TRUE(std::equal(chip.regs.begin() + 2, chip.regs.begin() + 0x0D, before.begin() + 2));
  EXPECT_EQ(chip.regs[0], before[0]);

  // At the next start, the driver has nothing to write.
  chip.writes.clear();
  EXPECT_TRUE(clock.Start());
  EXPECT_TRUE(chip.writes.empty());
}

TEST(Pcf8563, SwitchesOffEitherInterruptAlone) {
  for (const std::uint8_t interrupt : std::array<std::uint8_t, 2>{0x01, 0x02}) {
    ClockChip chip = SetChip();
    chip.regs[1] = interrupt;
    Pcf8563 clock(chip, kEarliest);
    EXPECT_TRUE(clock.Start());
    EXPECT_EQ(chip.regs[1], 0x00) << int{interrupt};
  }
}

TEST(Pcf8563, SwitchesOffTheRestWhenOneTransferFails) {
  ClockChip chip = SetChip();
  chip.regs[0x0D] = 0x80;
  chip.regs[0x0E] = 0x82;
  chip.failRead = 1;
  Pcf8563 clock(chip, kEarliest);
  EXPECT_FALSE(clock.Start());
  EXPECT_EQ(chip.regs[0x0D], 0x00);
  EXPECT_EQ(chip.regs[0x0E], 0x03);
}

}  // namespace
