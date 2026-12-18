#include <gtest/gtest.h>

#include <cstdint>

#include "eegoreada4/busy.h"
#include "hw/busy_watch.h"

namespace bn::hw::eegoreada4 {
namespace {

TEST(EegoreadBusy, IgnoresTheEarlyInterruptAndWaitsForTheRealEnd) {
  BusyWatch watch;
  BusySpell taken;
  std::int64_t now = 0;
  const auto delay = [&](std::uint32_t us) {
    now += us;
    if (now == 25) {
      EXPECT_FALSE(watch.TakeEnd(taken));
    }
  };
  ASSERT_TRUE(WatchBusy(watch, {.maxUs = 2'000'000}, delay, [&] { return now >= 20; }, [&] { return now; }));
  EXPECT_TRUE(watch.Pending(now));
  ASSERT_TRUE(watch.TakeEnd(taken));
  watch.Reported();
  EXPECT_FALSE(watch.Pending(now));
}

TEST(EegoreadBusy, DoesNotWaitForAnEndThatPassedWhileTheTaskWasPreempted) {
  BusyWatch watch;
  std::int64_t now = 0;
  const auto delay = [&](std::uint32_t us) {
    now += us;
    if (now == 100) {
      now += 600'000;
    }
  };
  ASSERT_TRUE(WatchBusy(watch, {.maxUs = 30'000'000}, delay, [&] { return now < 500'000; }, [&] { return now; }));
  EXPECT_FALSE(watch.Pending(now));
}

TEST(EegoreadBusy, RejectsACommandThatNeverMadeTheControllerBusy) {
  BusyWatch watch;
  std::int64_t now = 0;
  const auto delay = [&](std::uint32_t us) { now += us; };
  EXPECT_FALSE(WatchBusy(watch, {.maxUs = 2'000'000}, delay, [] { return false; }, [&] { return now; }));
  EXPECT_FALSE(watch.Pending(now));
}

}  // namespace
}  // namespace bn::hw::eegoreada4
