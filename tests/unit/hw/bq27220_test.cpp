#include "parts/bq27220.h"

#include <driver/i2c_master.h>
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <utility>

#include "core/power.h"
#include "idf_model.h"
#include "xteink/board.h"
#include "xteink/power.h"

// Tests the driver of the BQ27220 battery gauge over a model of the gauge, both
// directly and through the X3's power port. idf_model.h replaces ESP-IDF. The
// tests of the other ports that read this gauge are in separate files.

namespace bn::hw {
namespace {

namespace idf = test::idf;

int busStorage = 0;
i2c_master_bus_handle_t Bus() { return reinterpret_cast<i2c_master_bus_handle_t>(&busStorage); }

constexpr std::uint8_t kGauge = 0x55;
constexpr std::uint8_t kVoltage = 0x08;

// Each value that the driver reads, with its command (SLUUBD4A, table 2-1). All
// the values differ, and the current and the counted charge are negative.
constexpr std::array<std::pair<std::uint8_t, std::uint16_t>, 6> kValues = {{
    {kVoltage, 3987},
    {0x0C, 65513},  // -23 mA.
    {0x10, 412},    // The remaining charge.
    {0x12, 645},    // The charge of a full battery.
    {0x22, 63812},  // -1,724 mAh, the counted charge.
    {0x2C, 64},
}};

class Bq27220Test : public ::testing::Test {
 protected:
  void SetUp() override {
    idf::Hw().i2cRead = [this](std::uint8_t reg, std::uint8_t& value) {
      ++bytesRead;
      if (idf::I2cAddress() != kGauge || !answers) {
        return false;
      }
      for (const auto& [command, word] : kValues) {
        if ((reg == command || reg == command + 1) && command != silent) {
          value = static_cast<std::uint8_t>(reg == command ? word : word >> 8U);
          return true;
        }
      }
      return false;
    };
  }
  void TearDown() override { idf::Hw() = {}; }

 public:
  Bq27220 gauge;
  bool answers = true;
  std::optional<std::uint8_t> silent;  // The command that the gauge does not answer.
  unsigned bytesRead = 0;
};

void ExpectTheGaugesValues(const core::BatteryReading& voltage, const core::BatteryCurrent& current) {
  EXPECT_TRUE(voltage.ok);
  EXPECT_TRUE(voltage.calibrated);
  EXPECT_EQ(voltage.millivolts, 3987);
  EXPECT_EQ(voltage.least, 3987);
  EXPECT_EQ(voltage.most, 3987);
  EXPECT_TRUE(current.ok);
  EXPECT_EQ(current.milliamps, -23);
  EXPECT_EQ(current.remainingMah, 412);
  EXPECT_EQ(current.fullMah, 645);
  EXPECT_EQ(current.percent, 64);
  EXPECT_EQ(current.countedOutMah, -1724);
}

void ExpectNothing(const core::BatteryCurrent& current) {
  EXPECT_FALSE(current.ok);
  EXPECT_EQ(current.milliamps, 0);
  EXPECT_EQ(current.remainingMah, 0);
  EXPECT_EQ(current.fullMah, 0);
  EXPECT_EQ(current.percent, 0);
  EXPECT_EQ(current.countedOutMah, 0);
}

TEST_F(Bq27220Test, ReportsEachValueThatTheGaugeMeasures) {
  ASSERT_TRUE(gauge.Start(Bus()));
  ExpectTheGaugesValues(gauge.Battery(), gauge.Current());
}

TEST_F(Bq27220Test, ReportsNoCurrentOrChargeWhenOneOfTheValuesIsMissing) {
  ASSERT_TRUE(gauge.Start(Bus()));
  for (const auto& [command, word] : kValues) {
    if (command == kVoltage) {
      continue;
    }
    SCOPED_TRACE(unsigned{command});
    silent = command;
    ExpectNothing(gauge.Current());
    EXPECT_TRUE(gauge.Battery().ok);
  }
}

TEST_F(Bq27220Test, ReportsNoVoltageWhenTheGaugeDoesNotAnswer) {
  ASSERT_TRUE(gauge.Start(Bus()));
  answers = false;
  const core::BatteryReading voltage = gauge.Battery();
  EXPECT_FALSE(voltage.ok);
  EXPECT_FALSE(voltage.calibrated);
  EXPECT_EQ(voltage.millivolts, 0);
}

TEST_F(Bq27220Test, ReportsNothingUntilAStartHasSucceeded) {
  EXPECT_FALSE(gauge.Start(nullptr));
  answers = false;
  EXPECT_FALSE(gauge.Start(Bus()));
  EXPECT_FALSE(gauge.Started());

  answers = true;
  bytesRead = 0;
  EXPECT_FALSE(gauge.Battery().ok);
  ExpectNothing(gauge.Current());
  EXPECT_EQ(bytesRead, 0U);

  EXPECT_TRUE(gauge.Start(Bus()));
  EXPECT_TRUE(gauge.Started());
  ExpectTheGaugesValues(gauge.Battery(), gauge.Current());
}

TEST_F(Bq27220Test, StaysStartedWithoutAskingTheGaugeAgain) {
  ASSERT_TRUE(gauge.Start(Bus()));
  answers = false;
  bytesRead = 0;
  EXPECT_TRUE(gauge.Start(Bus()));
  EXPECT_EQ(bytesRead, 0U);
}

TEST_F(Bq27220Test, GivesTheX3sPowerPortItsReadings) {
  core::Power& power = X3Power();
  ASSERT_TRUE(power.Start());
  ExpectTheGaugesValues(power.Battery(), power.Current());
}

}  // namespace

// Replaces the X3's function, the only one of the board's code that the port
// uses.
i2c_master_bus_handle_t X3Bus() noexcept { return Bus(); }

}  // namespace bn::hw
