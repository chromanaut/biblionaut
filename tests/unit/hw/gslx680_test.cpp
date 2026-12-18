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

constexpr std::uint32_t kCenter = 0x014001C0;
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
  bool Reset() noexcept override { return online; }
  bool Write(std::uint8_t reg, std::span<const std::uint8_t> data) noexcept override {
    if (++writes == failAt) {
      return false;
    }
    if (reg == 0xF0 && data.front() != 0x12) {
      received.push_back(data.front());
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
      if (scan < 66 && !stalled) {
        ++scan;
      }
      Put(data, signature, scan);
    } else {
      EXPECT_EQ(reg, 0x80);
      ++reads;
      Put(data, scan, mismatch && reads % 2 == 0 ? 0 : point);
    }
    return true;
  }

  bool online = true;
  bool stalled = false;
  bool mismatch = false;
  unsigned writes = 0;
  unsigned failAt = 0;
  unsigned reads = 0;
  std::uint32_t scan = 64;
  std::uint32_t point = 0;
  std::uint32_t signature = 0x47534C3D;
  std::vector<std::uint8_t> received;

 private:
  static void Put(std::span<std::uint8_t> data, std::uint32_t first, std::uint32_t second) {
    ASSERT_EQ(data.size(), 8U);
    for (unsigned i = 0; i < 4; ++i) {
      data[i] = static_cast<std::uint8_t>(first >> (8U * i));
      data[i + 4] = static_cast<std::uint8_t>(second >> (8U * i));
    }
  }
};

TEST(Gslx680, UploadsExactlyTwelveOrderedPagesAndRequiresProgress) {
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
  port.signature = 0x47534C3C;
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

  std::optional<InputEvent> Read(std::uint32_t scan, std::uint32_t point, std::uint64_t us = 0) {
    port_.scan = scan;
    port_.point = point;
    return driver_.Read(port_, us);
  }

  Controller port_;
  Gslx680 driver_;
};

TEST_F(A4Touch, ReplaysFingerAndLiftsWhereLastSeen) {
  // Selected reports of the first hold in gslx680-lab/examples/reader-touch.log.gz.
  auto event = Read(0x906, 0x012E01C9);
  if (!event) {
    FAIL() << "Expected a touch event";
  }
  EXPECT_EQ(event->kind, InputEventKind::kTouch);
  EXPECT_EQ(event->across, 471);
  EXPECT_EQ(event->down, 510);
  EXPECT_FALSE(Read(0x906, 0x012E01C9));
  EXPECT_FALSE(Read(0x907, 0x013001CB));
  event = Read(0x908, 0x013301CD);
  if (!event) {
    FAIL() << "Expected a touch event";
  }
  EXPECT_EQ(event->kind, InputEventKind::kTouchMove);
  EXPECT_FALSE(Read(0x96B, 0x013501CE));
  event = Read(0x96C, 0);
  if (!event) {
    FAIL() << "Expected a touch event";
  }
  EXPECT_EQ(event->kind, InputEventKind::kTouchLift);
  EXPECT_EQ(event->across, 482);
  EXPECT_EQ(event->down, 515);
  EXPECT_FALSE(driver_.Active());
  EXPECT_FALSE(Read(0x96D, 0));
}

TEST_F(A4Touch, RechecksAfterAMissedReleaseInterrupt) {
  // The first four pulses and timed read in reader-missing.log.gz.
  ASSERT_TRUE(Read(0x60, kCenter, 3493574));
  EXPECT_FALSE(Read(0x61, kCenter, 3512043));
  EXPECT_FALSE(Read(0x62, kCenter, 3530525));
  EXPECT_FALSE(Read(0x63, kCenter, 3548998));
  ASSERT_TRUE(driver_.Active());
  const auto release = Read(0x64, 0, 3581671);
  if (!release) {
    FAIL() << "Expected a touch event";
  }
  EXPECT_EQ(release->kind, InputEventKind::kTouchLift);
  EXPECT_EQ(release->timeUs - 3548998, 32673U);
  EXPECT_FALSE(driver_.Active());
}

TEST_F(A4Touch, IgnoresBezelUntilClear) {
  EXPECT_FALSE(Read(100, 0xFFFFFFFF));
  EXPECT_FALSE(Read(101, kCenter));
  EXPECT_FALSE(Read(102, 0));
  auto event = Read(103, kCenter);
  if (!event) {
    FAIL() << "Expected a touch event";
  }
  EXPECT_EQ(event->across, 500);
  EXPECT_EQ(event->down, 500);
  event = Read(104, 0xFFFFFFFF);
  if (!event) {
    FAIL() << "Expected a touch event";
  }
  EXPECT_EQ(event->kind, InputEventKind::kTouchLift);
  EXPECT_FALSE(Read(105, kCenter));
  EXPECT_FALSE(Read(106, 0));
}

TEST_F(A4Touch, RejectsTornAndOutOfGridReadings) {
  port_.mismatch = true;
  EXPECT_FALSE(Read(100, kCenter));
  EXPECT_EQ(port_.reads, 8U);
  port_.mismatch = false;
  EXPECT_FALSE(Read(101, 0x026101C0));
  EXPECT_FALSE(driver_.Active());
  EXPECT_TRUE(Read(102, kCenter));
  EXPECT_FALSE(Read(103, 0x01400361));
  EXPECT_FALSE(driver_.Failed());
  EXPECT_TRUE(Read(104, 0));
}

TEST_F(A4Touch, ControllerRestartEndsContactOnce) {
  ASSERT_TRUE(Read(100, kCenter));
  const auto lift = Read(66, 0x00200020);
  if (!lift) {
    FAIL() << "Expected a touch event";
  }
  EXPECT_EQ(lift->kind, InputEventKind::kTouchLift);
  EXPECT_EQ(lift->across, 500);
  EXPECT_TRUE(driver_.Failed());
  EXPECT_FALSE(Read(101, kCenter));
}

TEST_F(A4Touch, UnresponsiveControllerCannotLeaveFingerDown) {
  ASSERT_TRUE(Read(100, kCenter));
  port_.online = false;
  EXPECT_FALSE(Read(101, 0));
  EXPECT_FALSE(Read(102, 0));
  const auto lift = Read(103, 0);
  if (!lift) {
    FAIL() << "Expected a touch event";
  }
  EXPECT_EQ(lift->kind, InputEventKind::kTouchLift);
  EXPECT_FALSE(driver_.Active());
  EXPECT_TRUE(driver_.Failed());
  EXPECT_FALSE(Read(104, 0));
}

}  // namespace
