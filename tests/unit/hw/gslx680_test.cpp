#include "eegoreada4/gslx680.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "core/input.h"

namespace {

using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::hw::Gslx680;

constexpr std::uint32_t kCenter = 0x11C00140;
constexpr std::uint32_t kSecond = 0x21A00260;
constexpr std::uint32_t kHome = 0x03A01020;
using Words = std::array<std::uint32_t, 6>;

Words Frame(std::uint32_t scan, std::uint32_t a = 0, std::uint32_t b = 0, std::uint32_t c = 0, bool cancel = false) {
  const unsigned count = c != 0 ? 3U : b != 0 ? 2U : a != 0 ? 1U : 0U;
  const auto header = (scan << 16U) | 0x8000U | (cancel ? 0x100U : 0U) | count;
  return {header, a, b, c, scan, header};
}

using Program = std::array<std::uint8_t, Gslx680::kProgramBytes>;

Program Pages() {
  Program pages{};
  for (std::size_t i = 0; i < pages.size(); ++i) {
    pages[i] = static_cast<std::uint8_t>(i % Gslx680::kPageBytes == 0 ? i / Gslx680::kPageBytes : i);
  }
  return pages;
}

class Controller final : public Gslx680::Port {
 public:
  bool Reset() noexcept override {
    primed = false;
    scan = 64;
    received.clear();
    return online;
  }
  bool Write(std::uint8_t reg, std::span<const std::uint8_t> data) noexcept override {
    if (++writes == failAt) {
      return false;
    }
    if (reg == 0xF0) {
      if (primed) {
        received.push_back(data.front());
      } else {
        EXPECT_EQ(data.front(), 0x12);
        primed = true;
      }
    } else if (reg == 0 || reg == 0x40) {
      EXPECT_EQ(reg, received.size() % Gslx680::kPageBytes - 1);
      EXPECT_EQ(data.size(), 64U);
      received.insert(received.end(), data.begin(), data.end());
    }
    return true;
  }
  void Wait(unsigned) noexcept override {}
  bool Read(std::uint8_t reg, std::span<std::uint8_t> data) noexcept override {
    if (!online) {
      return false;
    }
    if (reg == 0xF0) {
      data.front() = 0x12;
      return true;
    }
    if (reg == 0xB0) {
      if (scan == 64 || (scan == 65 && !stalled)) {
        ++scan;
      }
      const std::array state{signature, scan};
      Put(data, state);
    } else {
      EXPECT_EQ(reg, 0x80);
      ++reads;
      auto burst = words;
      if (reads <= torn) {
        burst.back() = 0;
      }
      Put(data, burst);
    }
    return true;
  }

  bool online = true;
  bool stalled = false;
  bool primed = false;
  unsigned torn = 0;
  unsigned writes = 0;
  unsigned failAt = 0;
  unsigned reads = 0;
  std::uint32_t scan = 64;
  Words words{};
  std::uint32_t signature = 0x47534C47;
  std::vector<std::uint8_t> received;

 private:
  static void Put(std::span<std::uint8_t> data, std::span<const std::uint32_t> values) {
    ASSERT_EQ(data.size(), 4 * values.size());
    for (std::size_t i = 0; i < data.size(); ++i) {
      data[i] = static_cast<std::uint8_t>(values[i / 4] >> (8U * (i % 4)));
    }
  }
};

TEST(Gslx680, UploadsExactlyTwentyTwoOrderedPagesAndRequiresProgress) {
  static_assert(Gslx680::kProgramBytes == 2838);
  Controller port;
  Gslx680 driver;
  auto program = Pages();
  EXPECT_FALSE(driver.Start(port, {}));
  EXPECT_EQ(port.writes, 0U);
  ASSERT_TRUE(driver.Start(port, program));
  EXPECT_TRUE(std::ranges::equal(program, port.received));
  EXPECT_FALSE(driver.Active());
  EXPECT_FALSE(driver.Failed());

  port.stalled = true;
  EXPECT_FALSE(driver.Start(port, program));
  port = Controller{};
  port.signature = 0x47534C3D;
  EXPECT_FALSE(driver.Start(port, program));
  port = Controller{};
  port.failAt = 30;
  EXPECT_FALSE(driver.Start(port, program));
  EXPECT_EQ(port.writes, 30U);
  port = Controller{};
  program[Gslx680::kPageBytes] = 2;
  EXPECT_FALSE(driver.Start(port, program));
  EXPECT_EQ(port.received.size(), Gslx680::kPageBytes);
  EXPECT_TRUE(driver.Failed());
}

class A4Touch : public testing::Test {
 protected:
  void SetUp() override { ASSERT_TRUE(driver_.Start(port_, Pages())); }

  std::optional<InputEvent> Read(Words words, std::uint64_t us = 0) {
    port_.words = words;
    return driver_.Read(port_, us);
  }

  Controller port_;
  Gslx680 driver_;
};

TEST_F(A4Touch, ReplaysFingerAndLiftsWhereLastSeen) {
  // The first tap in gslx680-lab's examples/delivery-touch-a4.log.gz, which
  // records an A4.
  auto event = Read(Frame(0x158, 0x11CF015A)).value_or(InputEvent{});
  EXPECT_EQ(event.kind, InputEventKind::kTouch);
  EXPECT_EQ(event.across, 540);
  EXPECT_EQ(event.down, 483);
  EXPECT_EQ(port_.reads, 1U);
  EXPECT_FALSE(Read(Frame(0x159, 0x11CE0157)));
  EXPECT_FALSE(Read(Frame(0x15A, 0x11CC0159)));
  EXPECT_FALSE(Read(Frame(0x15B, 0x11CC015A)));
  EXPECT_FALSE(Read(Frame(0x15C, 0x11CC015D)));
  event = Read(Frame(0x15D, 0x11CE0160)).value_or(InputEvent{});
  EXPECT_EQ(event.kind, InputEventKind::kTouchMove);
  event = Read(Frame(0x15E)).value_or(InputEvent{});
  EXPECT_EQ(event.kind, InputEventKind::kTouchLift);
  EXPECT_EQ(event.across, 550);
  EXPECT_EQ(event.down, 484);
  EXPECT_FALSE(driver_.Active());
}

TEST_F(A4Touch, RechecksAfterAMissedReleaseInterrupt) {
  ASSERT_TRUE(Read(Frame(100, kSecond), 10000));
  ASSERT_TRUE(driver_.Active());
  const auto release = Read(Frame(102), 41000).value_or(InputEvent{});
  EXPECT_EQ(release.kind, InputEventKind::kTouchLift);
  EXPECT_EQ(release.timeUs, 41000U);
  EXPECT_FALSE(driver_.Active());
}

TEST_F(A4Touch, BezelActsOnceOnCleanRelease) {
  EXPECT_FALSE(Read(Frame(100, kHome)));
  EXPECT_TRUE(driver_.Active());
  EXPECT_FALSE(Read(Frame(101, kHome)));
  const auto tap = Read(Frame(102), 42000).value_or(InputEvent{});
  EXPECT_EQ(tap.kind, InputEventKind::kBezelTap);
  EXPECT_EQ(tap.timeUs, 42000U);
  EXPECT_FALSE(driver_.Active());
  EXPECT_FALSE(Read(Frame(103)));
}

TEST_F(A4Touch, HomeHoldTogglesOnceAndLeavesTheNextTapAvailable) {
  ASSERT_TRUE(driver_.Start(port_, Pages(), true));
  constexpr auto kHeld = 12000 + bn::core::kHoldUs;
  EXPECT_FALSE(Read(Frame(100, kHome), 12000));
  EXPECT_FALSE(Read(Frame(101, kHome), kHeld - 1));
  const auto hold = Read(Frame(102, kHome), kHeld).value_or(InputEvent{});
  EXPECT_EQ(hold.kind, InputEventKind::kBezelHold);
  EXPECT_EQ(hold.timeUs, kHeld);
  EXPECT_TRUE(driver_.Active());
  EXPECT_FALSE(Read(Frame(103, kHome), kHeld * 2));
  EXPECT_FALSE(Read(Frame(104), kHeld * 3));
  EXPECT_FALSE(driver_.Active());
  EXPECT_FALSE(Read(Frame(105, kHome), kHeld * 4));
  EXPECT_EQ(Read(Frame(106), kHeld * 4 + 50000).value_or(InputEvent{}).kind, InputEventKind::kBezelTap);
}

TEST_F(A4Touch, HomeCanCrossTheHoldThresholdOnRelease) {
  ASSERT_TRUE(driver_.Start(port_, Pages(), true));
  EXPECT_FALSE(Read(Frame(100, kHome)));
  EXPECT_EQ(Read(Frame(101), bn::core::kHoldUs).value_or(InputEvent{}).kind, InputEventKind::kBezelHold);
  EXPECT_FALSE(driver_.Active());
}

TEST_F(A4Touch, LiteKeepsMenuOnReleaseEvenAfterALongPress) {
  EXPECT_FALSE(Read(Frame(100, kHome)));
  EXPECT_FALSE(Read(Frame(101, kHome), bn::core::kHoldUs));
  EXPECT_EQ(Read(Frame(102), 2 * bn::core::kHoldUs).value_or(InputEvent{}).kind, InputEventKind::kBezelTap);
  EXPECT_FALSE(driver_.Active());
}

TEST_F(A4Touch, ScreenContactCancelsAPendingHomeHoldUntilAllClear) {
  ASSERT_TRUE(driver_.Start(port_, Pages(), true));
  EXPECT_FALSE(Read(Frame(100, kHome)));
  EXPECT_FALSE(Read(Frame(101, kCenter, kHome), bn::core::kHoldUs - 1));
  EXPECT_FALSE(Read(Frame(102, kHome), bn::core::kHoldUs));
  EXPECT_FALSE(Read(Frame(103), 2 * bn::core::kHoldUs));
  EXPECT_FALSE(driver_.Active());
}

TEST_F(A4Touch, SuppressesSlidesInBothDirectionsAndOverlappingContacts) {
  EXPECT_FALSE(Read(Frame(100, kHome)));
  EXPECT_FALSE(Read(Frame(101, kCenter)));
  EXPECT_FALSE(Read(Frame(102)));
  ASSERT_TRUE(Read(Frame(103, kCenter)));
  const auto cancel = Read(Frame(104, kHome)).value_or(InputEvent{});
  EXPECT_EQ(cancel.kind, InputEventKind::kTouchCancel);
  EXPECT_FALSE(Read(Frame(105)));
  EXPECT_FALSE(Read(Frame(106, kHome)));
  EXPECT_FALSE(Read(Frame(107, kCenter, kHome)));
  EXPECT_FALSE(Read(Frame(108, kHome)));
  EXPECT_FALSE(Read(Frame(109)));
  EXPECT_FALSE(driver_.Failed());
  EXPECT_FALSE(driver_.Active());
}

TEST_F(A4Touch, NeverInheritsASurvivingFingerOrCompletesACancelledTap) {
  for (const auto conflict : {Frame(101, kCenter, kSecond), Frame(101, kSecond), Frame(101, kCenter, kSecond, kHome),
                              Frame(101, 0, 0, 0, true), Frame(101, kHome, 0, 0, true)}) {
    ASSERT_TRUE(driver_.Start(port_, Pages()));
    ASSERT_TRUE(Read(Frame(100, kCenter)));
    const auto cancel = Read(conflict).value_or(InputEvent{});
    EXPECT_EQ(cancel.kind, InputEventKind::kTouchCancel);
    EXPECT_TRUE(driver_.Active());
    EXPECT_FALSE(Read(Frame(102, kSecond)));
    EXPECT_FALSE(Read(Frame(103)));
    EXPECT_FALSE(driver_.Active());
    EXPECT_TRUE(Read(Frame(104, kCenter)));
  }
}

TEST_F(A4Touch, SuppressesTwoFingersFromTheFirstScanThroughTheTimedClear) {
  // From gslx680-lab's delivery-missing-a4.log.gz, which records an A4: the
  // first release that was missed on purpose.
  EXPECT_FALSE(Read(Frame(71, 0x11A00020, kSecond)));
  EXPECT_FALSE(Read(Frame(72, kSecond)));
  ASSERT_TRUE(driver_.Active());
  EXPECT_FALSE(Read(Frame(73)));
  EXPECT_FALSE(driver_.Active());
}

TEST_F(A4Touch, RetriesOnlyIncompleteBurstsAndBoundsTheWork) {
  port_.torn = 2;
  ASSERT_TRUE(Read(Frame(100, kCenter)));
  EXPECT_EQ(port_.reads, 3U);
  auto stale = Frame(101);
  stale[4] = 102;
  EXPECT_FALSE(Read(stale));
  EXPECT_EQ(port_.reads, 7U);
  EXPECT_FALSE(Read({}));
  EXPECT_EQ(port_.reads, 11U);
  EXPECT_TRUE(driver_.Active());
  EXPECT_TRUE(Read(Frame(103)));
}

TEST_F(A4Touch, MalformedReportsNeverReleaseOrMoveAFinger) {
  auto reserved = Frame(101);
  reserved[5] = reserved[0] |= 0x200U;
  auto padding = Frame(101);
  padding[3] = kHome;
  auto excess = Frame(101);
  excess[5] = excess[0] |= 4U;
  for (const auto bad : {reserved, padding, excess, Frame(101, 0x11C00261), Frame(101, 0x13610140),
                         Frame(101, 0x31C00140), Frame(101, kHome, kCenter), Frame(101, kSecond, kCenter),
                         Frame(101, kCenter, kCenter), Frame(101, kCenter, 0, 0, true)}) {
    ASSERT_TRUE(driver_.Start(port_, Pages()));
    ASSERT_TRUE(Read(Frame(100, kCenter)));
    EXPECT_FALSE(Read(bad));
    EXPECT_TRUE(driver_.Active());
    ASSERT_TRUE(Read(Frame(101)));
  }
}

TEST_F(A4Touch, AcceptsCounterWrapButCancelsOnRestart) {
  EXPECT_FALSE(Read(Frame(0x80000000)));
  ASSERT_TRUE(Read(Frame(0xFFFFFFFF, kCenter)));
  EXPECT_FALSE(Read(Frame(0, kCenter)));
  ASSERT_TRUE(driver_.Active());
  EXPECT_FALSE(Read(Frame(100, kCenter)));
  const auto cancel = Read(Frame(66)).value_or(InputEvent{});
  EXPECT_EQ(cancel.kind, InputEventKind::kTouchCancel);
  EXPECT_TRUE(driver_.Failed());
  EXPECT_FALSE(driver_.Active());
  EXPECT_FALSE(Read(Frame(101, kCenter)));
}

TEST_F(A4Touch, UnresponsiveControllerCannotLeaveFingerDown) {
  ASSERT_TRUE(Read(Frame(100, kCenter)));
  EXPECT_FALSE(Read(Frame(100)));
  port_.online = false;
  EXPECT_FALSE(Read(Frame(102)));
  const auto cancel = Read(Frame(103)).value_or(InputEvent{});
  EXPECT_EQ(cancel.kind, InputEventKind::kTouchCancel);
  EXPECT_FALSE(driver_.Active());
  EXPECT_TRUE(driver_.Failed());
  EXPECT_FALSE(Read(Frame(104)));
}

}  // namespace
