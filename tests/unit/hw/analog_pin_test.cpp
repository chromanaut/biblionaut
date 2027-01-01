#include "esp32/analog_pin.h"

#include <esp_adc/adc_oneshot.h>
#include <freertos/FreeRTOS.h>  // IWYU pragma: keep (FreeRTOS requires it before its other headers.)
#include <freertos/task.h>
#include <gtest/gtest.h>

#include <functional>
#include <utility>

#include "core/power.h"
#include "idf_model.h"

// Tests the measurement of a voltage at a pin, over a model of the chip's
// converter. idf_model.h replaces ESP-IDF.

namespace bn::hw {
namespace {

namespace idf = test::idf;

// A divider that halves the battery's voltage.
constexpr int kHalf = 2000;
// No board has this range, so a test fails if the class assumes the range of a
// board.
constexpr int kFullScaleMv = 3000;

class AnalogPinTest : public ::testing::Test {
 protected:
  void TearDown() override { idf::Hw() = {}; }

 public:
  // Makes the converter return `reading(n)` for the n-th reading from now on, or
  // fail if that is negative.
  void Read(std::function<int(int n)> reading) {
    idf::Hw().converter = [n = 0, reading = std::move(reading)](int channel) mutable {
      EXPECT_EQ(channel, ADC_CHANNEL_9);
      return reading(n++);
    };
  }

  VoltagePin pin{ADC_CHANNEL_9, kFullScaleMv};
};

TEST_F(AnalogPinTest, MeasuresABatteryAsTheMeanOfItsReadings) {
  ASSERT_TRUE(pin.Start());
  Read([](int n) { return n % 2 == 0 ? 1900 : 1910; });
  const core::BatteryReading battery = pin.MeasureBattery(kHalf);
  EXPECT_TRUE(battery.ok);
  EXPECT_TRUE(battery.calibrated);
  EXPECT_EQ(battery.millivolts, 3810);
  EXPECT_EQ(battery.least, 3800);
  EXPECT_EQ(battery.most, 3820);
}

TEST_F(AnalogPinTest, LeavesOutTheReadingsThatFail) {
  ASSERT_TRUE(pin.Start());
  Read([](int n) { return n % 3 == 0 ? -1 : 2000; });
  const core::BatteryReading battery = pin.MeasureBattery(kHalf);
  EXPECT_TRUE(battery.ok);
  EXPECT_EQ(battery.millivolts, 4000);
  EXPECT_EQ(battery.least, 4000);
}

TEST_F(AnalogPinTest, ReportsNoBatteryIfEveryReadingFails) {
  ASSERT_TRUE(pin.Start());
  Read([](int) { return -1; });
  const core::BatteryReading battery = pin.MeasureBattery(kHalf);
  EXPECT_FALSE(battery.ok);
  EXPECT_FALSE(battery.calibrated);
  EXPECT_EQ(battery.millivolts, 0);
  EXPECT_EQ(battery.least, 0);
  EXPECT_EQ(battery.most, 0);
  EXPECT_FALSE(pin.Millivolts().has_value());
}

TEST_F(AnalogPinTest, MultipliesTheVoltageAtThePinForTheDivider) {
  ASSERT_TRUE(pin.Start());
  Read([](int) { return 2600; });
  EXPECT_EQ(pin.Millivolts(), 2600);
  EXPECT_EQ(pin.MeasureBattery(1559).millivolts, 4053);
}

TEST_F(AnalogPinTest, UsesTheNominalRangeOnAChipWithoutCalibration) {
  idf::Hw().calibrated = false;
  ASSERT_TRUE(pin.Start());
  Read([](int) { return 4095; });
  EXPECT_EQ(pin.Millivolts(), kFullScaleMv);
  const core::BatteryReading battery = pin.MeasureBattery(1000);
  EXPECT_TRUE(battery.ok);
  EXPECT_FALSE(battery.calibrated);
  EXPECT_EQ(battery.millivolts, kFullScaleMv);
}

TEST_F(AnalogPinTest, MakesOneReadingAtATimeForTwoTasks) {
  ASSERT_TRUE(pin.Start());
  bool reading = false;
  int readings = 0;
  idf::Hw().converter = [&reading, &readings](int) {
    EXPECT_FALSE(reading);
    reading = true;
    idf::WaitUs(50);  // The other task can run during this reading.
    reading = false;
    ++readings;
    return 2000;
  };
  const auto readOnce = [](void*) { EXPECT_EQ(ReadAnalogPin(ADC_CHANNEL_9), 2000); };
  ASSERT_EQ(xTaskCreate(readOnce, "reader", 4096, nullptr, 1, nullptr), pdPASS);
  EXPECT_EQ(ReadAnalogPin(ADC_CHANNEL_9), 2000);
  idf::WaitUs(1'000);
  EXPECT_EQ(readings, 2);
}

TEST_F(AnalogPinTest, TriesTwiceToSetUpAPin) {
  int calls = 0;
  idf::Hw().takesChannel = [&calls](int) { return ++calls == 2; };
  EXPECT_TRUE(pin.Start());
  idf::Hw().takesChannel = [](int) { return false; };
  EXPECT_FALSE(pin.Start());
  idf::Hw().takesChannel = {};
  EXPECT_TRUE(pin.Start());
}

}  // namespace
}  // namespace bn::hw
