#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>

#include "t5/detection.h"

namespace {

namespace t5 = bn::hw::t5;

struct Reply {
  unsigned address;
  unsigned reg;
  unsigned value;
  int status = 0;
};

constexpr int kTimeout = 0x107;
constexpr Reply kExpander{0x20, 6, 0xC4FF};
constexpr Reply kGauge{0x55, 8, 4107};
constexpr Reply kNoExpander{0x20, 6, 0, kTimeout};

t5::Detection Check(std::initializer_list<Reply> replies) {
  auto next = replies.begin();
  unsigned waits = 0;
  const auto result = t5::Detect(
      [&](std::uint8_t address, std::uint8_t reg, std::uint8_t* bytes, unsigned count) {
        if (next == replies.end()) {
          ADD_FAILURE() << "unexpected read";
          return kTimeout;
        }
        EXPECT_EQ(next->address, address);
        EXPECT_EQ(next->reg, reg);
        EXPECT_EQ(count, address == 0x6B ? 1U : 2U);
        if (count == 2) {
          bytes[1] = static_cast<std::uint8_t>(next->value >> 8U);
        }
        bytes[0] = static_cast<std::uint8_t>(next->value);
        return (next++)->status;
      },
      [&] { ++waits; });
  EXPECT_EQ(waits, 1U);
  EXPECT_EQ(next, replies.end());
  return result;
}

TEST(T5Detection, RequiresTwoExpanderReadsAndStopsOnTheFirstFailure) {
  const auto first = Check({kNoExpander});
  EXPECT_EQ(first.failedPass, 1U);
  EXPECT_EQ(first.expander.status, kTimeout);
  const auto second = Check({kExpander, kGauge, kNoExpander});
  EXPECT_EQ(second.failedPass, 2U);
  EXPECT_EQ(second.expander.status, kTimeout);
}

TEST(T5Detection, AcceptsEitherBatteryDeviceOnEachPass) {
  EXPECT_EQ(Check({kExpander, {0x55, 8, 2500}, kExpander, {0x55, 8, 4500}}).failedPass, 0U);
  const auto result = Check({kExpander,
                             {0x55, 8, 2499},
                             {0x55, 0x2C, 100},
                             kExpander,
                             {0x55, 8, 4501},
                             {0x55, 0x2C, 0, kTimeout},
                             {0x6B, 0x14, 0xC2}});
  EXPECT_EQ(result.failedPass, 0U);
}

TEST(T5Detection, ReportsTheFailingPassWithoutRereadingTheBus) {
  const auto result =
      Check({kExpander, kGauge, kExpander, {0x55, 8, 4107, kTimeout}, {0x55, 0x2C, 101}, {0x6B, 0x14, 8}});
  EXPECT_EQ(result.failedPass, 2U);
  EXPECT_EQ(result.millivolts.status, kTimeout);
  EXPECT_EQ(result.percent.status, 0);
  EXPECT_EQ(result.percent.value, 101U);
  EXPECT_EQ(result.charger.value, 8U);
}

TEST(T5Detection, RejectsFailedReadsEvenWhenTheReturnedBytesLookPlausible) {
  const auto result =
      Check({kExpander, {0x55, 8, 4107, kTimeout}, {0x55, 0x2C, 0, kTimeout}, {0x6B, 0x14, 0, kTimeout}});
  EXPECT_EQ(result.failedPass, 1U);
  EXPECT_EQ(result.charger.status, kTimeout);
}

}  // namespace
