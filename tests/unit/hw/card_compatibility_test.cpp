#include "esp32/card_compatibility.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace {

using bn::hw::CardCheck;
using bn::hw::CardGuard;

struct Probe {
  int reads = 0;
  int sends = 0;
  int failRead = 0;
  int changeRead = 0;
  bool transmit = true;

  CardCheck Run() {
    std::array<std::uint8_t, bn::hw::kCardCheckBytes> buffer{};
    const auto read = [this](std::span<std::uint8_t> sector) {
      EXPECT_EQ(sector.size(), 512U);
      ++reads;
      std::ranges::fill(sector, 0x55);
      if (reads == changeRead) {
        sector.back() = 0;
      }
      return reads != failRead;
    };
    const auto send = [this](std::span<const std::uint8_t> strip) {
      ++sends;
      EXPECT_EQ(reads, 2);
      std::array<std::uint8_t, 960> expected{};
      expected.fill(0xFF);
      constexpr std::array<std::uint8_t, 8> kTrigger = {0xFD, 0xFF, 0xF9, 0xF0, 0x01, 0xE0, 0x01, 0xE3};
      std::ranges::copy(kTrigger, expected.begin() + 151);
      EXPECT_TRUE(std::ranges::equal(strip, expected));
      return transmit;
    };
    return bn::hw::CheckSharedCard(buffer, read, send);
  }
};

TEST(CardCompatibility, SendsOnlyTheKnownStripBetweenStableReads) {
  Probe probe;
  EXPECT_EQ(probe.Run(), CardCheck::kPassed);
  EXPECT_EQ(probe.reads, 3);
  EXPECT_EQ(probe.sends, 1);
}

TEST(CardCompatibility, RequiresARepeatableSectorBeforeSendingAnything) {
  Probe absent{.failRead = 1};
  EXPECT_EQ(absent.Run(), CardCheck::kBaselineFailed);
  EXPECT_EQ(absent.sends, 0);
  Probe failed{.failRead = 2};
  EXPECT_EQ(failed.Run(), CardCheck::kBaselineFailed);
  EXPECT_EQ(failed.sends, 0);
  Probe changed{.changeRead = 2};
  EXPECT_EQ(changed.Run(), CardCheck::kUnstable);
  EXPECT_EQ(changed.sends, 0);
}

TEST(CardCompatibility, SeparatesLocalTransferErrorsFromCardFailure) {
  Probe local{.transmit = false};
  EXPECT_EQ(local.Run(), CardCheck::kTransferFailed);
  EXPECT_EQ(local.reads, 2);
  EXPECT_EQ(Probe{.failRead = 3}.Run(), CardCheck::kReadFailed);
  EXPECT_EQ(Probe{.changeRead = 3}.Run(), CardCheck::kChanged);
}

TEST(CardGuard, AReadFailureWithAResponsiveCardBlocksUntilRestart) {
  CardGuard guard;
  guard.ReadResult(true);
  EXPECT_FALSE(guard.Blocked());
  guard.StatusResult(true);
  EXPECT_TRUE(guard.Blocked());
  guard.ReadResult(false);
  guard.StatusResult(false);
  EXPECT_TRUE(guard.Blocked());
}

TEST(CardGuard, RemovalAndNormalReadsDoNotBlockTheNextCard) {
  CardGuard guard;
  guard.ReadResult(true);
  guard.StatusResult(false);
  guard.StatusResult(true);
  guard.ReadResult(false);
  guard.StatusResult(true);
  EXPECT_FALSE(guard.Blocked());
}

}  // namespace
