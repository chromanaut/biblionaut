#include "hw/light_level.h"

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

#include "core/light.h"

namespace {

using bn::hw::LightLevel;

// The lock that guards the light, as the T5's mutex does.
class TestLock {
 public:
  void Lock() noexcept { mutex_.lock(); }
  void Unlock() noexcept { mutex_.unlock(); }

 private:
  std::mutex mutex_;
};

// A light's driver: it records every level it is given, and fails while
// `fails` is set. Only a call that holds the lock touches it.
struct Driver {
  std::vector<std::uint16_t> driven;
  bool fails = false;

  bool Drive(std::uint16_t thousandths) {
    if (fails) {
      return false;
    }
    driven.push_back(thousandths);
    return true;
  }
};

TEST(LightLevel, SetsTheLightWithinItsWholeCurrentAndKeepsTheLevelSet) {
  LightLevel level(20);
  TestLock lock;
  Driver driver;
  const auto drive = [&driver](std::uint16_t thousandths) { return driver.Drive(thousandths); };
  EXPECT_EQ(level.Level(), 0);
  EXPECT_TRUE(level.Set(300, lock, drive));
  EXPECT_EQ(level.Level(), 300);
  EXPECT_TRUE(level.Set(5000, lock, drive));
  EXPECT_EQ(level.Level(), bn::core::kLightWhole);
  EXPECT_EQ(driver.driven, (std::vector<std::uint16_t>{300, bn::core::kLightWhole}));
  // A driver that fails leaves the level as it was.
  driver.fails = true;
  EXPECT_FALSE(level.Set(10, lock, drive));
  EXPECT_EQ(level.Level(), bn::core::kLightWhole);
}

TEST(LightLevel, TogglesTheLightOffAndOnAgainAtTheLastLevelAboveZero) {
  LightLevel level(20);
  TestLock lock;
  Driver driver;
  const auto drive = [&driver](std::uint16_t thousandths) { return driver.Drive(thousandths); };
  // Before the light is set above zero, the toggle turns it on at the first
  // level it was given.
  EXPECT_EQ(level.Toggle(lock, drive), 20);
  EXPECT_EQ(level.Toggle(lock, drive), 0);
  EXPECT_TRUE(level.Set(400, lock, drive));
  EXPECT_TRUE(level.Set(0, lock, drive));
  EXPECT_EQ(level.Toggle(lock, drive), 400);
  EXPECT_EQ(level.Toggle(lock, drive), 0);
  EXPECT_EQ(driver.driven, (std::vector<std::uint16_t>{20, 0, 400, 0, 400, 0}));
  // A toggle whose driver fails leaves the light as it was.
  driver.fails = true;
  EXPECT_EQ(level.Toggle(lock, drive), 0);
}

TEST(LightLevel, TurnsTheLightOnAtALevelItIsGivenWithoutDrivingIt) {
  LightLevel level(20);
  TestLock lock;
  Driver driver;
  const auto drive = [&driver](std::uint16_t thousandths) { return driver.Drive(thousandths); };
  // As at a start where the reader left the light switched off.
  level.SetToggleLevel(400, lock);
  EXPECT_EQ(level.Level(), 0);
  EXPECT_TRUE(driver.driven.empty());
  EXPECT_EQ(level.Toggle(lock, drive), 400);
  EXPECT_EQ(level.Toggle(lock, drive), 0);
  // It ignores 0 and holds a level past the whole to the whole.
  level.SetToggleLevel(0, lock);
  EXPECT_EQ(level.Toggle(lock, drive), 400);
  level.SetToggleLevel(5000, lock);
  EXPECT_EQ(level.Level(), 400);
  EXPECT_EQ(level.Toggle(lock, drive), 0);
  EXPECT_EQ(level.Toggle(lock, drive), bn::core::kLightWhole);
  EXPECT_EQ(driver.driven, (std::vector<std::uint16_t>{400, 0, 400, 0, bn::core::kLightWhole}));
}

// One thread sets the light again and again, as a finger slides along the
// light's slider, while another toggles it, as the T5's key does. The light
// must end at the level that the last change recorded, which is the last
// level its driver was given, and each toggle must turn the light on at a
// level that the first thread set. Under ThreadSanitizer (the threads
// preset), a change that reaches the driver or the level without the lock
// fails the test as well.
TEST(LightLevel, EndsAtTheLevelLastDrivenWhenOneThreadSetsItWhileAnotherTogglesIt) {
  constexpr int kRounds = 200;
  constexpr int kSets = 200;
  constexpr int kToggles = 50;
  for (int round = 0; round < kRounds; ++round) {
    LightLevel level(20);
    TestLock lock;
    Driver driver;
    const auto drive = [&driver](std::uint16_t thousandths) { return driver.Drive(thousandths); };
    std::atomic<bool> go{false};
    std::thread setter([&] {
      while (!go.load(std::memory_order_acquire)) {
      }
      for (int set = 1; set <= kSets; ++set) {
        static_cast<void>(level.Set(static_cast<std::uint16_t>(set), lock, drive));
      }
    });
    std::vector<std::uint16_t> toggled;
    std::thread toggler([&] {
      while (!go.load(std::memory_order_acquire)) {
      }
      for (int toggle = 0; toggle < kToggles; ++toggle) {
        toggled.push_back(level.Toggle(lock, drive));
      }
    });
    go.store(true, std::memory_order_release);
    setter.join();
    toggler.join();

    ASSERT_FALSE(driver.driven.empty());
    EXPECT_EQ(level.Level(), driver.driven.back()) << "round " << round;
    for (const std::uint16_t light : toggled) {
      // A toggle turns the light off, or on at the first level or one that
      // the setter set.
      EXPECT_LE(light, kSets) << "round " << round;
    }
  }
}

}  // namespace
