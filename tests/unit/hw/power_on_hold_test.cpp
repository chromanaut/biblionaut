#include "hw/power_on_hold.h"

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <thread>

#include "core/input.h"

namespace {

using bn::core::kHoldUs;
using bn::hw::PowerOnHold;
using Press = PowerOnHold::Press;

// The board begins to check the button when the chip has run for kChipRanUs.
// The firmware's own clock, which starts later than the chip, then reads
// kBeganUs.
constexpr std::uint64_t kChipRanUs = 230'000;
constexpr std::uint64_t kBeganUs = 15'000;
constexpr std::uint64_t kUntilUs = kBeganUs + kHoldUs - kChipRanUs;

TEST(PowerOnHold, WaitsForNothingWhereNoPressStartedTheDevice) {
  PowerOnHold hold;
  EXPECT_EQ(hold.Look(false, 0), Press::kNone);
  EXPECT_EQ(hold.Look(true, kHoldUs), Press::kNone);
  EXPECT_EQ(hold.Look(false, 2 * kHoldUs), Press::kNone);
}

TEST(PowerOnHold, CountsThePressFromTheStartOfTheChip) {
  PowerOnHold hold;
  hold.Begin(kBeganUs, kChipRanUs);
  EXPECT_EQ(hold.Look(true, kBeganUs), Press::kWaiting);
  EXPECT_EQ(hold.Look(true, kUntilUs - 1), Press::kWaiting);
  EXPECT_EQ(hold.Look(true, kUntilUs), Press::kHeld);
}

TEST(PowerOnHold, StaysHeldOnceTheButtonComesUp) {
  PowerOnHold hold;
  hold.Begin(kBeganUs, kChipRanUs);
  EXPECT_EQ(hold.Look(true, kUntilUs), Press::kHeld);
  EXPECT_EQ(hold.Look(false, kUntilUs + 1), Press::kHeld);
}

TEST(PowerOnHold, StaysReleasedThroughASecondPress) {
  PowerOnHold hold;
  hold.Begin(kBeganUs, kChipRanUs);
  EXPECT_EQ(hold.Look(false, kUntilUs - 1), Press::kReleased);
  EXPECT_EQ(hold.Look(true, kUntilUs - 1), Press::kReleased);
  EXPECT_EQ(hold.Look(true, kUntilUs + kHoldUs), Press::kReleased);
}

// The bootloader can take longer than the hold.
TEST(PowerOnHold, StillLooksAtTheButtonOnceWhereTheChipStartedSlowly) {
  for (const std::uint64_t ran : {kHoldUs, kHoldUs + 1, 100 * kHoldUs}) {
    PowerOnHold held;
    held.Begin(kBeganUs, ran);
    EXPECT_EQ(held.Look(true, kBeganUs), Press::kHeld) << ran;
    PowerOnHold released;
    released.Begin(kBeganUs, ran);
    EXPECT_EQ(released.Look(false, kBeganUs), Press::kReleased) << ran;
  }
}

TEST(PowerOnHold, TakesAButtonThatIsUpAtALateFirstLookAsReleased) {
  PowerOnHold hold;
  hold.Begin(kBeganUs, kChipRanUs);
  EXPECT_EQ(hold.Look(false, kUntilUs + kHoldUs), Press::kReleased);
}

// The buttons' task and the application's task check at the same moment, on two
// cores, and one of them sees the button up. Both must get the same answer.
TEST(PowerOnHold, GivesTwoThreadsThatLookTogetherTheSameAnswer) {
  for (int run = 0; run < 2'000; ++run) {
    PowerOnHold hold;
    hold.Begin(kBeganUs, kChipRanUs);
    std::atomic<int> ready{0};
    std::array<Press, 2> seen{};
    const auto look = [&](std::size_t task) {
      ready.fetch_add(1, std::memory_order_relaxed);
      while (ready.load(std::memory_order_relaxed) < 2) {
        std::this_thread::yield();
      }
      seen.at(task) = hold.Look(task == 0, kUntilUs);
    };
    std::thread buttons(look, 0);
    std::thread application(look, 1);
    buttons.join();
    application.join();
    ASSERT_NE(seen[0], Press::kWaiting) << "run " << run;
    ASSERT_EQ(seen[0], seen[1]) << "run " << run;
    ASSERT_EQ(hold.Look(true, kUntilUs), seen[0]) << "run " << run;
  }
}

}  // namespace
