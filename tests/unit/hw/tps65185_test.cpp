#include "parts/tps65185.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "tps65185_model.h"

namespace {

using bn::hw::Tps65185;
using Report = Tps65185::Report;
using Checks = Tps65185::Checks;
using Steps = std::vector<std::string>;

constexpr unsigned kWakeUp = Tps65185::kWakeUp;
constexpr unsigned kPowerUp = Tps65185::kPowerUp;
constexpr unsigned kVcomControl = Tps65185::kVcomControl;
constexpr unsigned kEveryLine = kWakeUp | kPowerUp | kVcomControl;

// The optional readings of the T5 and of the Metalio E-Ink 4 Plus.
constexpr Checks kT5Checks{.readVcomBack = true, .readTemperature = true};
constexpr Checks kMetalioChecks{.readVcomBack = false, .readTemperature = false};

// The model of the chip, with its own clock.
class Chip final : public Tps65185::Port, public bn::test::Tps65185Model {
 public:
  bool SetLines(unsigned lines) noexcept override { return Tps65185Model::SetLines(lines); }
  bool Read(std::uint8_t reg, std::uint8_t& value) noexcept override { return Tps65185Model::Read(reg, value); }
  bool Write(std::uint8_t reg, std::uint8_t value) noexcept override { return Tps65185Model::Write(reg, value); }
  std::uint64_t NowUs() noexcept override { return nowUs; }
  void WaitUs(std::uint32_t us) noexcept override { nowUs += us; }
};

TEST(Tps65185, BringsTheT5sVoltagesUpAndDownInTheDatasheetsOrder) {
  Chip chip;
  Tps65185 power(chip, 1380, kT5Checks);
  Report report;
  ASSERT_TRUE(power.Up(report));
  EXPECT_TRUE(power.IsUp());
  EXPECT_EQ(chip.steps, (Steps{"lines WAKEUP", "read 10", "write 03 8A", "read 04", "write 04 04", "read 03", "read 04",
                               "read 08", "write 0D 80", "read 08", "read 00", "lines WAKEUP PWRUP", "write 01 3F",
                               "read 0F", "lines WAKEUP PWRUP VCOM_CTRL"}));
  EXPECT_EQ(report.revision, 0x65);
  EXPECT_EQ(report.vcomMv, 1380);
  EXPECT_TRUE(report.temperatureRead);
  EXPECT_EQ(report.temperatureC, 25);
  EXPECT_EQ(report.failed, nullptr);
  EXPECT_FALSE(chip.vcomDrivenWithoutRails);

  chip.steps.clear();
  EXPECT_TRUE(power.Down(report));
  EXPECT_FALSE(power.IsUp());
  EXPECT_TRUE(report.railsSeenDown);
  EXPECT_EQ(chip.steps, (Steps{"lines WAKEUP PWRUP", "lines WAKEUP", "read 0F", "lines low"}));
}

TEST(Tps65185, BringsTheMetaliosVoltagesUpWithNothingReadBack) {
  Chip chip;
  Tps65185 power(chip, 1380, kMetalioChecks);
  Report report;
  ASSERT_TRUE(power.Up(report));
  EXPECT_EQ(chip.steps, (Steps{"lines WAKEUP", "read 10", "write 03 8A", "read 04", "write 04 04", "lines WAKEUP PWRUP",
                               "write 01 3F", "read 0F", "lines WAKEUP PWRUP VCOM_CTRL"}));
  chip.steps.clear();
  EXPECT_TRUE(power.Down(report));
  EXPECT_EQ(chip.steps, (Steps{"lines WAKEUP PWRUP", "lines WAKEUP", "read 0F", "lines low"}));
}

TEST(Tps65185, SetsVcomsNinthBitAndRejectsAVcomThatDoesNotFit) {
  Chip chip;
  Tps65185 power(chip, 2600, kT5Checks);
  Report report;
  ASSERT_TRUE(power.Up(report));
  EXPECT_EQ(report.vcomMv, 2600);
  EXPECT_EQ(chip.registers[3], 0x04);
  EXPECT_EQ(chip.registers[4], 0x05);
  ASSERT_TRUE(power.Down(report));

  power.SetVcom(5120);
  EXPECT_FALSE(power.Up(report));
  EXPECT_STREQ(report.failed, "setting VCOM");
  EXPECT_EQ(chip.rises, 1U);
  EXPECT_EQ(chip.held, 0U);
}

TEST(Tps65185, ReadsTheRevisionAgainUntilTheChipHasWoken) {
  Chip chip;
  chip.oddRevisions = 3;
  Tps65185 power(chip, 1380, kMetalioChecks);
  Report report;
  EXPECT_TRUE(power.Up(report));
  EXPECT_EQ(report.revision, 0x65);
  EXPECT_TRUE(power.Down(report));

  chip.oddRevisions = 1000;
  EXPECT_FALSE(power.Up(report));
  EXPECT_STREQ(report.failed, "waking: not a TPS65185");
  EXPECT_EQ(report.revision, 0xA0);

  chip.oddRevisions = 0;
  chip.silent = true;
  EXPECT_FALSE(power.Up(report));
  EXPECT_STREQ(report.failed, "waking: no answer at 0x68");
  // The rails came up only the first time.
  EXPECT_EQ(chip.rises, 1U);
  EXPECT_EQ(chip.held, 0U);
}

TEST(Tps65185, PutsTheChipToSleepWhenTheRailsDoNotComeUpOrDown) {
  Chip chip;
  chip.railsFail = true;
  Tps65185 power(chip, 1380, kT5Checks);
  Report report;
  EXPECT_FALSE(power.Up(report));
  EXPECT_STREQ(report.failed, "the rails did not come up");
  EXPECT_EQ(chip.held, 0U);

  chip.railsFail = false;
  ASSERT_TRUE(power.Up(report));
  chip.railsStay = true;
  // The chip switches the rails off itself when it goes to sleep.
  EXPECT_TRUE(power.Down(report));
  EXPECT_FALSE(report.railsSeenDown);
  EXPECT_STREQ(report.failed, "the rails were not seen to go down");
  EXPECT_EQ(chip.held, 0U);
}

TEST(Tps65185, LeavesNoLineHighWhicheverTransferFails) {
  for (const Checks& checks : {kT5Checks, kMetalioChecks}) {
    for (const bool afterTheEffect : {false, true}) {
      unsigned failures = 0;
      for (unsigned failAt = 1;; ++failAt) {
        Chip chip;
        chip.failAt = failAt;
        chip.failsAfterTheEffect = afterTheEffect;
        Tps65185 power(chip, 1380, checks);
        Report report;
        const bool up = power.Up(report);
        ASSERT_EQ(up, report.failed == nullptr) << failAt;
        ASSERT_TRUE(chip.vcomSetBeforeTheRails) << failAt;
        ASSERT_FALSE(chip.vcomDrivenWithoutRails) << failAt;
        if (!up) {
          ++failures;
          ASSERT_EQ(chip.held, 0U) << failAt << ": " << report.failed;
        }
        ASSERT_TRUE(power.Down(report)) << failAt;
        ASSERT_EQ(chip.held, 0U) << failAt;
        // A power-down raises no line, so the rails came up at most once.
        ASSERT_LE(chip.rises, 1U) << failAt;
        ASSERT_FALSE(chip.storedVcom) << failAt;
        if (chip.transfers < failAt) {
          break;
        }
      }
      // At least the transfers that a refresh needs must each cause a failure.
      EXPECT_GE(failures, 7U);
    }
  }
}

TEST(Tps65185, TriesAgainToLowerALineThatTheExpanderRefused) {
  Chip chip;
  Tps65185 power(chip, 1380, kT5Checks);
  Report report;
  ASSERT_TRUE(power.Up(report));
  chip.steps.clear();
  static_assert(Tps65185::kLowerTries >= 2, "one lost change must not leave the voltages up");
  chip.refusals = Tps65185::kLowerTries - 1;
  EXPECT_TRUE(power.Down(report));
  Steps expected(Tps65185::kLowerTries, "lines WAKEUP PWRUP");
  expected.insert(expected.end(), {"lines WAKEUP", "read 0F", "lines low"});
  EXPECT_EQ(chip.steps, expected);
  EXPECT_EQ(chip.held, 0U);
}

TEST(Tps65185, ReportsAPowerDownThatFailedAndFinishesItWhenCalledAgain) {
  Chip chip;
  Tps65185 power(chip, 1380, kT5Checks);
  Report report;
  ASSERT_TRUE(power.Up(report));
  // The expander rejects every change for as long as the driver tries.
  chip.refusals = 1000;
  const std::uint64_t began = chip.nowUs;
  EXPECT_FALSE(power.Down(report));
  EXPECT_STREQ(report.failed, "putting the chip to sleep");
  EXPECT_EQ(chip.held, kEveryLine);
  EXPECT_TRUE(chip.RailsUp());
  // The driver does not wait for the rails, because the chip did not receive
  // the command to switch them off.
  EXPECT_LT(chip.nowUs - began, 20'000U);
  EXPECT_FALSE(power.Down(report));

  chip.refusals = 0;
  chip.steps.clear();
  EXPECT_TRUE(power.Down(report));
  // The driver lowers all three lines in one change, and raises none.
  EXPECT_EQ(chip.steps, (Steps{"lines low"}));
  EXPECT_EQ(chip.held, 0U);

  // Once the chip sleeps, Down() has nothing to do.
  chip.steps.clear();
  EXPECT_TRUE(power.Down(report));
  EXPECT_TRUE(chip.steps.empty());
}

TEST(Tps65185, ReportsAFailedStartWhoseVoltagesMayStillBeUp) {
  Chip chip;
  chip.railsFail = true;
  // The expander accepts WAKEUP and PWRUP, and then rejects every change.
  class Stopping final : public Tps65185::Port {
   public:
    explicit Stopping(Chip& chip) : chip_(chip) {}
    bool SetLines(unsigned lines) noexcept override { return ++changes <= 2 && chip_.SetLines(lines); }
    bool Read(std::uint8_t reg, std::uint8_t& value) noexcept override { return chip_.Read(reg, value); }
    bool Write(std::uint8_t reg, std::uint8_t value) noexcept override { return chip_.Write(reg, value); }
    std::uint64_t NowUs() noexcept override { return chip_.NowUs(); }
    void WaitUs(std::uint32_t us) noexcept override { chip_.WaitUs(us); }
    unsigned changes = 0;

   private:
    Chip& chip_;
  } stopping(chip);
  Tps65185 stuck(stopping, 1380, kMetalioChecks);
  Report report;
  EXPECT_FALSE(stuck.Up(report));
  EXPECT_STREQ(report.failed, "the rails did not come up");
  EXPECT_EQ(chip.held, kWakeUp | kPowerUp);
  EXPECT_FALSE(stuck.Down(report));
}

TEST(Tps65185, MeasuresAFloatingVcomAndStopsItFloating) {
  Chip chip;
  Tps65185 power(chip, 1380, kT5Checks);
  Report report;
  bool done = false;
  std::uint16_t mv = 0;
  EXPECT_FALSE(power.StartVcomMeasurement());
  EXPECT_FALSE(power.VcomMeasured(done, mv));

  ASSERT_TRUE(power.UpToMeasureVcom(report));
  // The driver never drives VCOM during the measurement.
  EXPECT_EQ(chip.held, kWakeUp | kPowerUp);
  EXPECT_EQ(chip.registers[4], 0x3C);
  ASSERT_TRUE(power.VcomMeasured(done, mv));
  EXPECT_FALSE(done);
  ASSERT_TRUE(power.StartVcomMeasurement());
  EXPECT_EQ(chip.registers[4], 0xBC);
  ASSERT_TRUE(power.VcomMeasured(done, mv));
  EXPECT_TRUE(done);
  EXPECT_EQ(mv, 1390);

  chip.steps.clear();
  EXPECT_TRUE(power.Down(report));
  EXPECT_EQ(chip.steps,
            (Steps{"lines WAKEUP PWRUP", "lines WAKEUP", "read 0F", "read 04", "write 04 1C", "lines low"}));
  EXPECT_FALSE(chip.storedVcom);
}

}  // namespace
